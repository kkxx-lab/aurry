#include "ingest/xlsx_reader.hpp"
#include "ingest/csv_sniffer.hpp"
#include "ingest/xml_zip_utils.hpp"

#include "core/sql_utils.hpp"

#include <zlib.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <unordered_map>

namespace aurry {
namespace {

using namespace ingest_detail;

[[nodiscard]] std::string to_lower_ascii(std::string_view sv) {
    std::string out(sv.size(), '\0');
    for (size_t i = 0; i < sv.size(); ++i) {
        out[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(sv[i])));
    }
    return out;
}

[[nodiscard]] std::string normalize_zip_path(std::string_view raw) {
    std::string s(raw);
    for (char& c : s) {
        if (c == '\\') c = '/';
    }
    while (!s.empty() && s.front() == '/') {
        s.erase(s.begin());
    }
    // 消除简单相对路径 "./" 与 "a/../b"
    std::vector<std::string> parts;
    size_t pos = 0;
    while (pos < s.size()) {
        size_t slash = s.find('/', pos);
        std::string_view seg = (slash == std::string::npos)
                                   ? std::string_view(s).substr(pos)
                                   : std::string_view(s).substr(pos, slash - pos);
        if (seg == "..") {
            if (!parts.empty()) parts.pop_back();
        } else if (!seg.empty() && seg != ".") {
            parts.emplace_back(seg);
        }
        if (slash == std::string::npos) break;
        pos = slash + 1;
    }
    std::string joined;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) joined.push_back('/');
        joined += parts[i];
    }
    return joined;
}

// ============================================================================
// 纯 C++26 + ZLIB ZIP 容器读取器（支持 EOCD / Central Directory / ZIP64 / Store / Deflate）
// ============================================================================

struct ZipEntry {
    std::string name;
    uint16_t compression_method = 0;
    uint32_t crc32_val = 0;
    uint64_t compressed_size = 0;
    uint64_t uncompressed_size = 0;
    uint64_t local_header_offset = 0;
};

struct InflateGuard {
    z_stream zs{};
    bool active = false;
    ~InflateGuard() {
        if (active) inflateEnd(&zs);
    }
};

class ZipArchive {
public:
    Result<void> open(std::string_view path) {
        namespace fs = std::filesystem;
        path_ = std::string(path);
        std::error_code ec;
        if (!fs::exists(fs::path(path_), ec) || ec) {
            return Error::make(ErrorCode::NotFound, "Excel (.xlsx) 文件不存在", path_);
        }
        file_size_ = fs::file_size(fs::path(path_), ec);
        if (ec) {
            return Error::make(ErrorCode::IoError, "无法读取 Excel 文件大小", ec.message());
        }
        if (file_size_ < 22) {
            return Error::make(ErrorCode::FormatError, "无效的 .xlsx 文件（文件过小，不是合法 ZIP 容器）");
        }

        std::ifstream in(fs::path(path_), std::ios::binary);
        if (!in) {
            return Error::make(ErrorCode::IoError, "无法以只读方式打开 Excel 文件", path_);
        }

        // 1. 搜索 End of Central Directory (0x06054b50)
        const uint64_t tail_len = std::min<uint64_t>(file_size_, 65557ULL);
        const uint64_t tail_start = file_size_ - tail_len;
        std::vector<uint8_t> tail(static_cast<size_t>(tail_len));
        in.seekg(static_cast<std::streamoff>(tail_start), std::ios::beg);
        in.read(reinterpret_cast<char*>(tail.data()), static_cast<std::streamsize>(tail_len));
        if (static_cast<uint64_t>(in.gcount()) != tail_len) {
            return Error::make(ErrorCode::IoError, "读取 ZIP 尾记录失败");
        }

        int64_t eocd_pos_in_tail = -1;
        for (int64_t i = static_cast<int64_t>(tail_len) - 22; i >= 0; --i) {
            const uint8_t* p = tail.data() + i;
            if (read_u32_le(p) == 0x06054b50u) {
                uint16_t comment_len = read_u16_le(p + 20);
                if (static_cast<uint64_t>(i) + 22ULL + comment_len == tail_len) {
                    eocd_pos_in_tail = i;
                    break;
                }
            }
        }
        if (eocd_pos_in_tail < 0) {
            return Error::make(ErrorCode::FormatError, "无效的 .xlsx 文件（未找到 ZIP 中央目录结束标记）");
        }

        const uint8_t* eocd = tail.data() + eocd_pos_in_tail;
        const uint64_t eocd_file_offset = tail_start + static_cast<uint64_t>(eocd_pos_in_tail);
        uint64_t cd_entries = read_u16_le(eocd + 10);
        uint64_t cd_size = read_u32_le(eocd + 12);
        uint64_t cd_offset = read_u32_le(eocd + 16);

        // 2. 检查 ZIP64 EOCD Locator (0x07064b50)
        if ((cd_entries == 0xFFFFu || cd_size == 0xFFFFFFFFu || cd_offset == 0xFFFFFFFFu) &&
            eocd_file_offset >= 20) {
            uint8_t loc[20];
            in.seekg(static_cast<std::streamoff>(eocd_file_offset - 20), std::ios::beg);
            in.read(reinterpret_cast<char*>(loc), 20);
            if (in.gcount() == 20 && read_u32_le(loc) == 0x07064b50u) {
                uint64_t z64_offset = read_u64_le(loc + 8);
                if (z64_offset + 56 <= file_size_) {
                    uint8_t z64[56];
                    in.seekg(static_cast<std::streamoff>(z64_offset), std::ios::beg);
                    in.read(reinterpret_cast<char*>(z64), 56);
                    if (in.gcount() == 56 && read_u32_le(z64) == 0x06064b50u) {
                        cd_entries = read_u64_le(z64 + 32);
                        cd_size = read_u64_le(z64 + 40);
                        cd_offset = read_u64_le(z64 + 48);
                    }
                }
            }
        }

        if (cd_offset + cd_size > file_size_) {
            return Error::make(ErrorCode::FormatError, "ZIP 中央目录越界，文件可能已损坏");
        }

        // 3. 解析 Central Directory
        std::vector<uint8_t> cd(static_cast<size_t>(cd_size));
        in.seekg(static_cast<std::streamoff>(cd_offset), std::ios::beg);
        in.read(reinterpret_cast<char*>(cd.data()), static_cast<std::streamsize>(cd_size));
        if (static_cast<uint64_t>(in.gcount()) != cd_size) {
            return Error::make(ErrorCode::IoError, "读取 ZIP 中央目录失败");
        }

        size_t pos = 0;
        entries_.clear();
        for (uint64_t idx = 0; idx < cd_entries && pos + 46 <= cd.size(); ++idx) {
            const uint8_t* p = cd.data() + pos;
            if (read_u32_le(p) != 0x02014b50u) {
                return Error::make(ErrorCode::FormatError, "ZIP 中央目录签名损坏");
            }
            ZipEntry e;
            e.compression_method = read_u16_le(p + 10);
            e.crc32_val = read_u32_le(p + 16);
            e.compressed_size = read_u32_le(p + 20);
            e.uncompressed_size = read_u32_le(p + 24);
            const uint16_t name_len = read_u16_le(p + 28);
            const uint16_t extra_len = read_u16_le(p + 30);
            const uint16_t comment_len = read_u16_le(p + 32);
            e.local_header_offset = read_u32_le(p + 42);

            const size_t total_rec = 46ULL + name_len + extra_len + comment_len;
            if (pos + total_rec > cd.size()) {
                return Error::make(ErrorCode::FormatError, "ZIP 中央目录条目截断");
            }

            std::string_view raw_name(reinterpret_cast<const char*>(p + 46), name_len);
            e.name = normalize_zip_path(raw_name);

            // 解析 ZIP64 扩展字段 (Header ID 0x0001)
            const uint8_t* extra = p + 46 + name_len;
            size_t epos = 0;
            while (epos + 4 <= extra_len) {
                uint16_t hid = read_u16_le(extra + epos);
                uint16_t hlen = read_u16_le(extra + epos + 2);
                epos += 4;
                if (epos + hlen > extra_len) break;
                if (hid == 0x0001u) {
                    size_t zpos = 0;
                    if (e.uncompressed_size == 0xFFFFFFFFu && zpos + 8 <= hlen) {
                        e.uncompressed_size = read_u64_le(extra + epos + zpos);
                        zpos += 8;
                    }
                    if (e.compressed_size == 0xFFFFFFFFu && zpos + 8 <= hlen) {
                        e.compressed_size = read_u64_le(extra + epos + zpos);
                        zpos += 8;
                    }
                    if (e.local_header_offset == 0xFFFFFFFFu && zpos + 8 <= hlen) {
                        e.local_header_offset = read_u64_le(extra + epos + zpos);
                        zpos += 8;
                    }
                }
                epos += hlen;
            }

            entries_[to_lower_ascii(e.name)] = std::move(e);
            pos += total_rec;
        }

        return Result<void>::ok();
    }

    [[nodiscard]] const ZipEntry* find(std::string_view entry_name) const {
        std::string key = to_lower_ascii(normalize_zip_path(entry_name));
        auto it = entries_.find(key);
        return (it == entries_.end()) ? nullptr : &it->second;
    }

    // 流式解压条目，每产生一块字节回调 on_chunk(data, len, compressed_bytes_read, total_compressed)
    // 回调返回 false 表示主动提前终止（如预览达到行数上限或用户取消）
    Result<bool> extract_stream(
        std::string_view entry_name,
        const std::function<bool(const char*, size_t, uint64_t, uint64_t)>& on_chunk) const {
        const ZipEntry* entry = find(entry_name);
        if (!entry) {
            return Error::make(ErrorCode::NotFound, "Excel 包内缺少目标文件条目",
                               std::string(entry_name));
        }
        if (entry->compression_method != 0 && entry->compression_method != 8) {
            return Error::make(ErrorCode::FormatError,
                               "不支持的 ZIP 压缩方式（请确认 .xlsx 文件未加密）",
                               std::to_string(entry->compression_method));
        }

        std::ifstream in(std::filesystem::path(path_), std::ios::binary);
        if (!in) {
            return Error::make(ErrorCode::IoError, "无法重新打开 Excel 文件读取条目", path_);
        }

        if (entry->local_header_offset + 30 > file_size_) {
            return Error::make(ErrorCode::FormatError, "ZIP 本地文件头偏移越界");
        }
        uint8_t lfh[30];
        in.seekg(static_cast<std::streamoff>(entry->local_header_offset), std::ios::beg);
        in.read(reinterpret_cast<char*>(lfh), 30);
        if (in.gcount() != 30 || read_u32_le(lfh) != 0x04034b50u) {
            return Error::make(ErrorCode::FormatError, "ZIP 本地文件头签名无效");
        }
        const uint16_t l_name_len = read_u16_le(lfh + 26);
        const uint16_t l_extra_len = read_u16_le(lfh + 28);
        const uint64_t data_offset = entry->local_header_offset + 30ULL + l_name_len + l_extra_len;
        if (data_offset + entry->compressed_size > file_size_) {
            return Error::make(ErrorCode::FormatError, "ZIP 条目数据区越界");
        }

        in.seekg(static_cast<std::streamoff>(data_offset), std::ios::beg);

        constexpr size_t kBufSize = 65536;
        std::vector<uint8_t> in_buf(kBufSize);
        uint64_t remaining = entry->compressed_size;
        uint64_t read_total = 0;

        if (entry->compression_method == 0) {
            // Store (无压缩)
            while (remaining > 0) {
                const size_t to_read = static_cast<size_t>(std::min<uint64_t>(remaining, kBufSize));
                in.read(reinterpret_cast<char*>(in_buf.data()), static_cast<std::streamsize>(to_read));
                const auto got = static_cast<size_t>(in.gcount());
                if (got == 0) break;
                remaining -= got;
                read_total += got;
                if (!on_chunk(reinterpret_cast<const char*>(in_buf.data()), got, read_total,
                              entry->compressed_size)) {
                    return false; // 主动提前终止
                }
            }
            return true;
        }

        // Deflate (method == 8): 使用 raw inflate (-MAX_WBITS)
        InflateGuard ig;
        if (inflateInit2(&ig.zs, -MAX_WBITS) != Z_OK) {
            return Error::make(ErrorCode::InternalError, "zlib inflateInit2 初始化失败");
        }
        ig.active = true;

        std::vector<uint8_t> out_buf(kBufSize * 2);
        while (remaining > 0) {
            const size_t to_read = static_cast<size_t>(std::min<uint64_t>(remaining, kBufSize));
            in.read(reinterpret_cast<char*>(in_buf.data()), static_cast<std::streamsize>(to_read));
            const auto got = static_cast<size_t>(in.gcount());
            if (got == 0) {
                return Error::make(ErrorCode::FormatError, "ZIP 压缩流意外截断");
            }
            remaining -= got;
            read_total += got;

            ig.zs.next_in = in_buf.data();
            ig.zs.avail_in = static_cast<uInt>(got);

            while (ig.zs.avail_in > 0) {
                ig.zs.next_out = out_buf.data();
                ig.zs.avail_out = static_cast<uInt>(out_buf.size());
                int ret = inflate(&ig.zs, Z_NO_FLUSH);
                if (ret != Z_OK && ret != Z_STREAM_END && ret != Z_BUF_ERROR) {
                    return Error::make(ErrorCode::FormatError, "ZIP DEFLATE 解压失败（数据损坏）",
                                       std::to_string(ret));
                }
                const size_t produced = out_buf.size() - ig.zs.avail_out;
                if (produced > 0) {
                    if (!on_chunk(reinterpret_cast<const char*>(out_buf.data()), produced,
                                  read_total, entry->compressed_size)) {
                        return false; // 主动提前终止
                    }
                }
                if (ret == Z_STREAM_END) {
                    return true;
                }
                if (ret == Z_BUF_ERROR && produced == 0) {
                    break;
                }
            }
        }

        // 刷出末尾可能残留的 inflate 缓冲区
        while (true) {
            ig.zs.next_out = out_buf.data();
            ig.zs.avail_out = static_cast<uInt>(out_buf.size());
            int ret = inflate(&ig.zs, Z_FINISH);
            const size_t produced = out_buf.size() - ig.zs.avail_out;
            if (produced > 0) {
                if (!on_chunk(reinterpret_cast<const char*>(out_buf.data()), produced,
                              read_total, entry->compressed_size)) {
                    return false;
                }
            }
            if (ret == Z_STREAM_END || produced == 0) break;
            if (ret != Z_OK && ret != Z_BUF_ERROR) {
                return Error::make(ErrorCode::FormatError, "ZIP DEFLATE 结尾解压失败");
            }
        }

        return true;
    }

    Result<std::string> extract_string(std::string_view entry_name) const {
        std::string out;
        if (const auto* e = find(entry_name)) {
            if (e->uncompressed_size < 128ULL * 1024 * 1024) {
                out.reserve(static_cast<size_t>(e->uncompressed_size));
            }
        }
        AURRY_TRY(completed, extract_stream(
            entry_name, [&](const char* data, size_t len, uint64_t, uint64_t) {
                out.append(data, len);
                return true;
            }));
        (void)completed;
        return out;
    }

private:
    std::string path_;
    uint64_t file_size_ = 0;
    std::unordered_map<std::string, ZipEntry> entries_;
};

// ============================================================================
// 轻量级 OOXML 属性与标签扫描辅助
// ============================================================================

[[nodiscard]] std::string_view strip_xml_ns(std::string_view tag) noexcept {
    size_t colon = tag.find(':');
    return (colon == std::string_view::npos) ? tag : tag.substr(colon + 1);
}

// 从标签头属性串（不含标签名，不含结尾 '>'）中提取指定属性（支持带前缀如 r:id 或纯本地名）
[[nodiscard]] std::string extract_xml_attr(std::string_view attrs, std::string_view target_name) {
    size_t i = 0;
    const size_t n = attrs.size();
    while (i < n) {
        while (i < n && std::isspace(static_cast<unsigned char>(attrs[i]))) ++i;
        if (i >= n || attrs[i] == '/') break;

        size_t name_start = i;
        while (i < n && attrs[i] != '=' && !std::isspace(static_cast<unsigned char>(attrs[i])) &&
               attrs[i] != '/' && attrs[i] != '>') {
            ++i;
        }
        std::string_view attr_name = attrs.substr(name_start, i - name_start);
        while (i < n && std::isspace(static_cast<unsigned char>(attrs[i]))) ++i;
        if (i >= n || attrs[i] != '=') {
            continue;
        }
        ++i; // skip '='
        while (i < n && std::isspace(static_cast<unsigned char>(attrs[i]))) ++i;
        if (i >= n) break;

        char quote = attrs[i];
        std::string_view val;
        if (quote == '"' || quote == '\'') {
            ++i;
            size_t val_start = i;
            while (i < n && attrs[i] != quote) ++i;
            val = attrs.substr(val_start, i - val_start);
            if (i < n) ++i;
        } else {
            size_t val_start = i;
            while (i < n && !std::isspace(static_cast<unsigned char>(attrs[i])) && attrs[i] != '>') ++i;
            val = attrs.substr(val_start, i - val_start);
        }

        if (attr_name == target_name || strip_xml_ns(attr_name) == target_name) {
            return xml_unescape(val);
        }
    }
    return {};
}

// 寻找标签闭括号 '>'（正确跳过引号内的 '>'）
[[nodiscard]] size_t find_tag_close(std::string_view xml, size_t start) noexcept {
    char in_quote = '\0';
    for (size_t i = start; i < xml.size(); ++i) {
        char c = xml[i];
        if (in_quote != '\0') {
            if (c == in_quote) in_quote = '\0';
        } else {
            if (c == '"' || c == '\'') {
                in_quote = c;
            } else if (c == '>') {
                return i;
            }
        }
    }
    return std::string_view::npos;
}

enum class NumFormatKind : uint8_t {
    General = 0,
    Date,
    Time,
    DateTime,
};

[[nodiscard]] NumFormatKind classify_num_format(int32_t fmt_id,
                                                const std::unordered_map<int32_t, std::string>& custom) {
    // 1. 先检查自定义格式码（部分文件会覆写内置 ID）
    if (auto it = custom.find(fmt_id); it != custom.end()) {
        std::string cleaned;
        bool in_quote = false;
        bool in_bracket = false;
        bool escaped = false;
        for (char c : it->second) {
            if (escaped) {
                escaped = false;
                continue;
            }
            if (c == '\\') {
                escaped = true;
                continue;
            }
            if (c == '"') {
                in_quote = !in_quote;
                continue;
            }
            if (in_quote) continue;
            if (c == '[') {
                in_bracket = true;
                continue;
            }
            if (c == ']') {
                in_bracket = false;
                continue;
            }
            if (in_bracket) continue;
            if (c == ';') break; // 仅检查正数/主格式段
            cleaned.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        }

        bool has_date = (cleaned.find('y') != std::string::npos ||
                         cleaned.find('d') != std::string::npos);
        bool has_time = (cleaned.find('h') != std::string::npos ||
                         cleaned.find('s') != std::string::npos);
        if (has_date && has_time) return NumFormatKind::DateTime;
        if (has_date) return NumFormatKind::Date;
        if (has_time) return NumFormatKind::Time;
        return NumFormatKind::General;
    }

    // 2. ECMA-376 内置日期/时间格式 ID（含中文 CJK 内置日期 ID 27..36, 50..58）
    if ((fmt_id >= 14 && fmt_id <= 17) || (fmt_id >= 27 && fmt_id <= 31) ||
        fmt_id == 36 || (fmt_id >= 50 && fmt_id <= 58)) {
        return NumFormatKind::Date;
    }
    if (fmt_id == 22) {
        return NumFormatKind::DateTime;
    }
    if ((fmt_id >= 18 && fmt_id <= 21) || fmt_id == 32 || fmt_id == 33 ||
        (fmt_id >= 45 && fmt_id <= 47)) {
        return NumFormatKind::Time;
    }
    return NumFormatKind::General;
}

struct ParsedRow {
    uint64_t row_num_1based = 0; // 1-based Excel 行号
    std::vector<std::string> cells;
    std::vector<bool> is_null;
    bool has_any_value = false;
};

// 从单个完整的 <row ...>...</row> 切片解析所有单元格（自动处理稀疏坐标与各类型）
ParsedRow parse_worksheet_row(std::string_view row_xml,
                              uint64_t fallback_row_num,
                              const std::vector<std::string>& shared_strings,
                              const std::vector<NumFormatKind>& xf_formats,
                              bool date1904) {
    ParsedRow result;
    result.row_num_1based = fallback_row_num;

    size_t row_gt = find_tag_close(row_xml, 0);
    if (row_gt == std::string_view::npos) return result;

    // 解析 <row r="...">
    {
        size_t sp = row_xml.find_first_of(" \t\r\n", 1);
        if (sp != std::string_view::npos && sp < row_gt) {
            std::string r_attr = extract_xml_attr(row_xml.substr(sp, row_gt - sp), "r");
            if (!r_attr.empty()) {
                int64_t rn = 0;
                if (parse_int64_strict(r_attr, rn) && rn > 0) {
                    result.row_num_1based = static_cast<uint64_t>(rn);
                }
            }
        }
    }

    if (row_gt > 0 && row_xml[row_gt - 1] == '/') {
        return result; // 自闭合空行 <row .../>
    }

    size_t pos = row_gt + 1;
    const size_t n = row_xml.size();
    uint32_t next_col = 0;

    while (pos < n) {
        size_t lt = row_xml.find('<', pos);
        if (lt == std::string_view::npos) break;
        if (lt + 1 >= n) break;

        // 跳过注释
        if (row_xml.substr(lt, 4) == "<!--") {
            size_t end_c = row_xml.find("-->", lt + 4);
            if (end_c == std::string_view::npos) break;
            pos = end_c + 3;
            continue;
        }
        // 遇到 </row> 结束
        if (row_xml[lt + 1] == '/') {
            size_t gt = find_tag_close(row_xml, lt + 2);
            if (gt == std::string_view::npos) break;
            pos = gt + 1;
            continue;
        }

        size_t gt = find_tag_close(row_xml, lt + 1);
        if (gt == std::string_view::npos) break;

        std::string_view tag_content = row_xml.substr(lt + 1, gt - lt - 1);
        bool self_closing = (!tag_content.empty() && tag_content.back() == '/');
        if (self_closing) tag_content.remove_suffix(1);

        size_t name_end = tag_content.find_first_of(" \t\r\n");
        std::string_view raw_name = (name_end == std::string_view::npos)
                                        ? tag_content
                                        : tag_content.substr(0, name_end);
        std::string_view local_name = strip_xml_ns(raw_name);
        std::string_view attrs = (name_end == std::string_view::npos)
                                     ? std::string_view{}
                                     : tag_content.substr(name_end);

        if (local_name != "c") {
            pos = gt + 1;
            continue;
        }

        // 确定列号（支持稀疏坐标，如 A1 -> D1 自动填充中间 NULL）
        std::string r_attr = extract_xml_attr(attrs, "r");
        std::string t_attr = extract_xml_attr(attrs, "t");
        std::string s_attr = extract_xml_attr(attrs, "s");

        uint32_t col_idx = next_col;
        if (!r_attr.empty()) {
            uint32_t parsed_col = 0;
            uint64_t parsed_row = 0;
            if (parse_cell_ref(r_attr, parsed_col, parsed_row)) {
                col_idx = parsed_col;
            }
        }
        next_col = col_idx + 1;

        if (self_closing) {
            pos = gt + 1;
            continue; // 自闭合空单元格（仅样式无值），视作 NULL
        }

        // 提取 </c> 之前的内部 XML
        size_t body_start = gt + 1;
        size_t body_end = std::string_view::npos;
        size_t scan = body_start;
        while (scan < n) {
            size_t clt = row_xml.find("</", scan);
            if (clt == std::string_view::npos) break;
            size_t cgt = row_xml.find('>', clt + 2);
            if (cgt == std::string_view::npos) break;
            std::string_view cname = row_xml.substr(clt + 2, cgt - clt - 2);
            while (!cname.empty() && std::isspace(static_cast<unsigned char>(cname.back()))) {
                cname.remove_suffix(1);
            }
            if (strip_xml_ns(cname) == "c") {
                body_end = clt;
                pos = cgt + 1;
                break;
            }
            scan = cgt + 1;
        }
        if (body_end == std::string_view::npos) {
            break;
        }

        std::string_view cell_body = row_xml.substr(body_start, body_end - body_start);
        bool has_val = false;
        std::string val_str;

        if (t_attr == "inlineStr") {
            // 提取 <is> 内所有 <t> 文本（跳过 <rPh> 注音节点）
            size_t p = 0;
            bool in_rph = false;
            while (p < cell_body.size()) {
                size_t tlt = cell_body.find('<', p);
                if (tlt == std::string_view::npos) break;
                size_t tgt = find_tag_close(cell_body, tlt + 1);
                if (tgt == std::string_view::npos) break;
                std::string_view tc = cell_body.substr(tlt + 1, tgt - tlt - 1);
                if (!tc.empty() && tc[0] == '/') {
                    auto ln = strip_xml_ns(tc.substr(1));
                    if (ln == "rPh") in_rph = false;
                    p = tgt + 1;
                    continue;
                }
                bool sc = (!tc.empty() && tc.back() == '/');
                if (sc) tc.remove_suffix(1);
                size_t sp = tc.find_first_of(" \t\r\n");
                auto ln = strip_xml_ns(sp == std::string_view::npos ? tc : tc.substr(0, sp));
                if (ln == "rPh") {
                    if (!sc) in_rph = true;
                    p = tgt + 1;
                    continue;
                }
                if (ln == "t" && !in_rph) {
                    has_val = true;
                    if (sc) {
                        p = tgt + 1;
                        continue;
                    }
                    // 查找 </t>
                    size_t close_t = cell_body.find("</", tgt + 1);
                    if (close_t == std::string_view::npos) break;
                    val_str += xml_unescape(cell_body.substr(tgt + 1, close_t - tgt - 1));
                    size_t close_gt = cell_body.find('>', close_t + 2);
                    p = (close_gt == std::string_view::npos) ? cell_body.size() : close_gt + 1;
                    continue;
                }
                p = tgt + 1;
            }
        } else {
            // 提取 <v>...</v>
            size_t p = 0;
            while (p < cell_body.size()) {
                size_t vlt = cell_body.find('<', p);
                if (vlt == std::string_view::npos) break;
                size_t vgt = find_tag_close(cell_body, vlt + 1);
                if (vgt == std::string_view::npos) break;
                std::string_view vc = cell_body.substr(vlt + 1, vgt - vlt - 1);
                if (!vc.empty() && vc[0] == '/') {
                    p = vgt + 1;
                    continue;
                }
                bool sc = (!vc.empty() && vc.back() == '/');
                if (sc) vc.remove_suffix(1);
                size_t sp = vc.find_first_of(" \t\r\n");
                auto ln = strip_xml_ns(sp == std::string_view::npos ? vc : vc.substr(0, sp));
                if (ln == "v") {
                    if (!sc) {
                        size_t close_v = cell_body.find("</", vgt + 1);
                        if (close_v != std::string_view::npos) {
                            val_str = xml_unescape(cell_body.substr(vgt + 1, close_v - vgt - 1));
                            has_val = true;
                        }
                    }
                    break;
                }
                p = vgt + 1;
            }
        }

        if (!has_val) continue;

        // 按单元格类型转换
        bool cell_is_null = false;
        if (t_attr == "s") {
            int64_t idx = -1;
            if (parse_int64_strict(val_str, idx) && idx >= 0 &&
                static_cast<size_t>(idx) < shared_strings.size()) {
                val_str = shared_strings[static_cast<size_t>(idx)];
            } else {
                cell_is_null = true;
            }
        } else if (t_attr == "b") {
            val_str = (val_str == "1" || val_str == "true" || val_str == "TRUE") ? "true" : "false";
        } else if (t_attr == "inlineStr" || t_attr == "str" || t_attr == "d") {
            // 原样保真字符串（不经 double 转换，保留前导零与长数字编码）
        } else if (t_attr == "e") {
            if (val_str.empty() || val_str == "#N/A") {
                cell_is_null = true;
            }
        } else {
            // 数值或日期序列号（t="n" 或省略）
            if (val_str.empty()) {
                cell_is_null = true;
            } else {
                NumFormatKind nfk = NumFormatKind::General;
                if (!s_attr.empty()) {
                    int64_t sidx = -1;
                    if (parse_int64_strict(s_attr, sidx) && sidx >= 0 &&
                        static_cast<size_t>(sidx) < xf_formats.size()) {
                        nfk = xf_formats[static_cast<size_t>(sidx)];
                    }
                }
                if (nfk == NumFormatKind::Date || nfk == NumFormatKind::DateTime ||
                    nfk == NumFormatKind::Time) {
                    double serial = 0.0;
                    if (parse_double_c(val_str, serial)) {
                        double frac = serial - std::floor(serial);
                        if (nfk == NumFormatKind::Time) {
                            int64_t total_sec = static_cast<int64_t>(std::llround(frac * 86400.0));
                            if (total_sec < 0) total_sec = 0;
                            total_sec %= 86400;
                            char buf[16];
                            std::snprintf(buf, sizeof(buf), "%02lld:%02lld:%02lld",
                                          static_cast<long long>(total_sec / 3600),
                                          static_cast<long long>((total_sec % 3600) / 60),
                                          static_cast<long long>(total_sec % 60));
                            val_str = buf;
                        } else if (nfk == NumFormatKind::DateTime ||
                                   (nfk == NumFormatKind::Date && std::abs(frac) > 1e-6)) {
                            int64_t us = excel_serial_to_unix_micros(serial, date1904);
                            val_str = format_timestamp_us(us);
                        } else {
                            int32_t days = excel_serial_to_unix_days(serial, date1904);
                            val_str = format_civil_date(days);
                        }
                    }
                }
            }
        }

        if (!cell_is_null) {
            if (col_idx >= result.cells.size()) {
                result.cells.resize(col_idx + 1);
                result.is_null.resize(col_idx + 1, true);
            }
            result.cells[col_idx] = std::move(val_str);
            result.is_null[col_idx] = false;
            result.has_any_value = true;
        }
    }

    return result;
}

} // namespace

struct XlsxReader::Impl {
    ZipArchive zip;
    std::vector<XlsxSheetInfo> sheets;
    std::vector<std::string> sheet_paths; // 与 sheets 一一对应的 ZIP 条目路径
    std::vector<std::string> shared_strings;
    std::vector<NumFormatKind> xf_formats;
    bool date1904 = false;

    Result<void> parse_workbook_and_rels() {
        // 1. 解析 xl/_rels/workbook.xml.rels（如存在）
        std::unordered_map<std::string, std::string> rels;
        if (zip.find("xl/_rels/workbook.xml.rels") != nullptr) {
            AURRY_TRY(rels_xml, zip.extract_string("xl/_rels/workbook.xml.rels"));
            size_t pos = 0;
            while (pos < rels_xml.size()) {
                size_t lt = rels_xml.find('<', pos);
                if (lt == std::string::npos) break;
                size_t gt = find_tag_close(rels_xml, lt + 1);
                if (gt == std::string::npos) break;
                std::string_view tag = std::string_view(rels_xml).substr(lt + 1, gt - lt - 1);
                if (!tag.empty() && tag.back() == '/') tag.remove_suffix(1);
                size_t sp = tag.find_first_of(" \t\r\n");
                auto ln = strip_xml_ns(sp == std::string_view::npos ? tag : tag.substr(0, sp));
                if (ln == "Relationship" && sp != std::string_view::npos) {
                    auto attrs = tag.substr(sp);
                    std::string id = extract_xml_attr(attrs, "Id");
                    std::string target = extract_xml_attr(attrs, "Target");
                    if (!id.empty() && !target.empty()) {
                        if (!target.empty() && target[0] == '/') {
                            rels[id] = normalize_zip_path(target);
                        } else {
                            rels[id] = normalize_zip_path("xl/" + target);
                        }
                    }
                }
                pos = gt + 1;
            }
        }

        // 2. 解析 xl/workbook.xml
        AURRY_TRY(wb_xml, zip.extract_string("xl/workbook.xml"));
        size_t pos = 0;
        int32_t sheet_idx = 0;
        while (pos < wb_xml.size()) {
            size_t lt = wb_xml.find('<', pos);
            if (lt == std::string::npos) break;
            size_t gt = find_tag_close(wb_xml, lt + 1);
            if (gt == std::string::npos) break;
            std::string_view tag = std::string_view(wb_xml).substr(lt + 1, gt - lt - 1);
            if (!tag.empty() && tag.back() == '/') tag.remove_suffix(1);
            size_t sp = tag.find_first_of(" \t\r\n");
            auto ln = strip_xml_ns(sp == std::string_view::npos ? tag : tag.substr(0, sp));
            if (ln == "workbookPr" && sp != std::string_view::npos) {
                std::string d1904 = extract_xml_attr(tag.substr(sp), "date1904");
                if (d1904 == "1" || d1904 == "true" || d1904 == "TRUE") {
                    date1904 = true;
                }
            } else if (ln == "sheet" && sp != std::string_view::npos) {
                auto attrs = tag.substr(sp);
                std::string name = extract_xml_attr(attrs, "name");
                std::string rid = extract_xml_attr(attrs, "r:id");
                if (rid.empty()) rid = extract_xml_attr(attrs, "id");
                std::string target_path;
                if (auto it = rels.find(rid); it != rels.end()) {
                    target_path = it->second;
                } else {
                    target_path = "xl/worksheets/sheet" + std::to_string(sheet_idx + 1) + ".xml";
                }
                if (name.empty()) {
                    name = "Sheet" + std::to_string(sheet_idx + 1);
                }
                XlsxSheetInfo info;
                info.name = std::move(name);
                info.index = sheet_idx++;
                info.estimated_rows = -1;
                sheets.push_back(std::move(info));
                sheet_paths.push_back(std::move(target_path));
            }
            pos = gt + 1;
        }

        if (sheets.empty()) {
            return Error::make(ErrorCode::FormatError, "Excel 工作簿中未发现任何工作表");
        }
        return Result<void>::ok();
    }

    Result<void> parse_shared_strings() {
        if (zip.find("xl/sharedStrings.xml") == nullptr) {
            return Result<void>::ok();
        }
        AURRY_TRY(ss_xml, zip.extract_string("xl/sharedStrings.xml"));

        size_t pos = 0;
        const size_t n = ss_xml.size();
        bool in_si = false;
        bool in_rph = false;
        std::string current;

        while (pos < n) {
            size_t lt = ss_xml.find('<', pos);
            if (lt == std::string::npos) break;
            if (ss_xml.compare(lt, 4, "<!--") == 0) {
                size_t ec = ss_xml.find("-->", lt + 4);
                if (ec == std::string::npos) break;
                pos = ec + 3;
                continue;
            }
            size_t gt = find_tag_close(ss_xml, lt + 1);
            if (gt == std::string::npos) break;
            std::string_view tag = std::string_view(ss_xml).substr(lt + 1, gt - lt - 1);

            if (!tag.empty() && tag[0] == '/') {
                auto ln = strip_xml_ns(tag.substr(1));
                if (ln == "si" && in_si) {
                    shared_strings.push_back(std::move(current));
                    current.clear();
                    in_si = false;
                } else if (ln == "rPh") {
                    in_rph = false;
                }
                pos = gt + 1;
                continue;
            }

            bool sc = (!tag.empty() && tag.back() == '/');
            if (sc) tag.remove_suffix(1);
            size_t sp = tag.find_first_of(" \t\r\n");
            auto ln = strip_xml_ns(sp == std::string_view::npos ? tag : tag.substr(0, sp));

            if (ln == "si") {
                if (sc) {
                    shared_strings.emplace_back();
                } else {
                    in_si = true;
                    in_rph = false;
                    current.clear();
                }
                pos = gt + 1;
            } else if (ln == "rPh" && in_si) {
                if (!sc) in_rph = true;
                pos = gt + 1;
            } else if (ln == "t" && in_si && !in_rph) {
                if (sc) {
                    pos = gt + 1;
                } else {
                    size_t close_t = ss_xml.find("</", gt + 1);
                    if (close_t == std::string::npos) break;
                    current += xml_unescape(
                        std::string_view(ss_xml).substr(gt + 1, close_t - gt - 1));
                    size_t close_gt = ss_xml.find('>', close_t + 2);
                    pos = (close_gt == std::string::npos) ? n : close_gt + 1;
                }
            } else {
                pos = gt + 1;
            }
        }
        return Result<void>::ok();
    }

    Result<void> parse_styles() {
        if (zip.find("xl/styles.xml") == nullptr) {
            return Result<void>::ok();
        }
        AURRY_TRY(st_xml, zip.extract_string("xl/styles.xml"));

        std::unordered_map<int32_t, std::string> custom_fmts;
        std::vector<int32_t> cell_xf_num_fmts;
        bool in_cell_xfs = false;

        size_t pos = 0;
        while (pos < st_xml.size()) {
            size_t lt = st_xml.find('<', pos);
            if (lt == std::string::npos) break;
            size_t gt = find_tag_close(st_xml, lt + 1);
            if (gt == std::string::npos) break;
            std::string_view tag = std::string_view(st_xml).substr(lt + 1, gt - lt - 1);

            if (!tag.empty() && tag[0] == '/') {
                auto ln = strip_xml_ns(tag.substr(1));
                if (ln == "cellXfs") in_cell_xfs = false;
                pos = gt + 1;
                continue;
            }
            bool sc = (!tag.empty() && tag.back() == '/');
            if (sc) tag.remove_suffix(1);
            size_t sp = tag.find_first_of(" \t\r\n");
            auto ln = strip_xml_ns(sp == std::string_view::npos ? tag : tag.substr(0, sp));
            auto attrs = (sp == std::string_view::npos) ? std::string_view{} : tag.substr(sp);

            if (ln == "numFmt") {
                std::string id_s = extract_xml_attr(attrs, "numFmtId");
                std::string code = extract_xml_attr(attrs, "formatCode");
                int64_t id = -1;
                if (parse_int64_strict(id_s, id) && id >= 0) {
                    custom_fmts[static_cast<int32_t>(id)] = std::move(code);
                }
            } else if (ln == "cellXfs") {
                if (!sc) in_cell_xfs = true;
            } else if (ln == "xf" && in_cell_xfs) {
                std::string id_s = extract_xml_attr(attrs, "numFmtId");
                int64_t id = 0;
                if (!parse_int64_strict(id_s, id)) id = 0;
                cell_xf_num_fmts.push_back(static_cast<int32_t>(id));
            }
            pos = gt + 1;
        }

        xf_formats.reserve(cell_xf_num_fmts.size());
        for (int32_t fid : cell_xf_num_fmts) {
            xf_formats.push_back(classify_num_format(fid, custom_fmts));
        }
        return Result<void>::ok();
    }

    Result<size_t> resolve_sheet_index(std::string_view sheet_name) const {
        if (sheets.empty()) {
            return Error::make(ErrorCode::FormatError, "Excel 文件中无可用工作表");
        }
        if (sheet_name.empty()) {
            return static_cast<size_t>(0);
        }
        for (size_t i = 0; i < sheets.size(); ++i) {
            if (sheets[i].name == sheet_name) {
                return i;
            }
        }
        return Error::make(ErrorCode::NotFound, "未找到指定名称的 Excel 工作表",
                           std::string(sheet_name));
    }

    // 流式扫描指定工作表的每一行，回调返回 false 即立即停止解压
    Result<void> stream_rows(
        size_t sheet_idx,
        const std::function<bool(ParsedRow&&, uint64_t compressed_read, uint64_t compressed_total)>&
            on_row) const {
        const std::string& xml_path = sheet_paths[sheet_idx];
        std::string pending;
        pending.reserve(128 * 1024);
        size_t cursor = 0;
        bool in_sheet_data = false;
        bool sheet_data_done = false;
        uint64_t next_row_num = 1;
        bool aborted_by_callback = false;

        auto compact = [&]() {
            if (cursor > 0 && (cursor >= 32768 || cursor == pending.size())) {
                pending.erase(0, cursor);
                cursor = 0;
            }
        };

        auto res = zip.extract_stream(
            xml_path, [&](const char* data, size_t len, uint64_t comp_read, uint64_t comp_total) {
                if (sheet_data_done) return false;
                pending.append(data, len);

                while (cursor < pending.size()) {
                    if (!in_sheet_data) {
                        size_t sd = pending.find("sheetData", cursor);
                        if (sd == std::string::npos) {
                            // 保留末尾 16 字节防止 "sheetData" 跨块截断
                            if (pending.size() > 16) {
                                cursor = pending.size() - 16;
                                compact();
                            }
                            break;
                        }
                        // 确认前面是 '<' 或 ':'
                        size_t lt = pending.rfind('<', sd);
                        if (lt == std::string::npos || lt < cursor) {
                            cursor = sd + 9;
                            continue;
                        }
                        size_t gt = find_tag_close(pending, lt + 1);
                        if (gt == std::string::npos) {
                            cursor = lt;
                            compact();
                            break;
                        }
                        if (gt > 0 && pending[gt - 1] == '/') {
                            sheet_data_done = true;
                            return false;
                        }
                        in_sheet_data = true;
                        cursor = gt + 1;
                    }

                    // 查找下一个 '<'
                    size_t lt = pending.find('<', cursor);
                    if (lt == std::string::npos) {
                        cursor = pending.size();
                        compact();
                        break;
                    }

                    // 需要足够字节检查标签头
                    if (lt + 1 >= pending.size()) {
                        cursor = lt;
                        compact();
                        break;
                    }

                    // 跳过 XML 注释
                    if (pending.size() - lt >= 4 && pending.compare(lt, 4, "<!--") == 0) {
                        size_t ec = pending.find("-->", lt + 4);
                        if (ec == std::string::npos) {
                            cursor = lt;
                            compact();
                            break;
                        }
                        cursor = ec + 3;
                        continue;
                    }

                    size_t gt = find_tag_close(pending, lt + 1);
                    if (gt == std::string::npos) {
                        cursor = lt;
                        compact();
                        break;
                    }

                    std::string_view tag_body = std::string_view(pending).substr(lt + 1, gt - lt - 1);
                    if (!tag_body.empty() && tag_body[0] == '/') {
                        auto ln = strip_xml_ns(tag_body.substr(1));
                        if (ln == "sheetData") {
                            sheet_data_done = true;
                            return false;
                        }
                        cursor = gt + 1;
                        continue;
                    }

                    bool self_closing = (!tag_body.empty() && tag_body.back() == '/');
                    std::string_view trimmed_tag = self_closing
                                                       ? tag_body.substr(0, tag_body.size() - 1)
                                                       : tag_body;
                    size_t sp = trimmed_tag.find_first_of(" \t\r\n");
                    std::string_view raw_tag_name =
                        (sp == std::string_view::npos) ? trimmed_tag : trimmed_tag.substr(0, sp);
                    auto local_name = strip_xml_ns(raw_tag_name);

                    if (local_name != "row") {
                        cursor = gt + 1;
                        continue;
                    }

                    size_t row_end_after = std::string::npos;
                    if (self_closing) {
                        row_end_after = gt + 1;
                    } else {
                        // 查找对应的 </row> 或 </prefix:row>
                        std::string close_pat = "</" + std::string(raw_tag_name) + ">";
                        size_t close_pos = pending.find(close_pat, gt + 1);
                        if (close_pos == std::string::npos) {
                            // 尚未读完当前行，等待下一解压块
                            cursor = lt;
                            compact();
                            break;
                        }
                        row_end_after = close_pos + close_pat.size();
                    }

                    std::string_view row_slice =
                        std::string_view(pending).substr(lt, row_end_after - lt);
                    ParsedRow parsed = parse_worksheet_row(row_slice, next_row_num, shared_strings,
                                                           xf_formats, date1904);
                    next_row_num = parsed.row_num_1based + 1;
                    cursor = row_end_after;

                    if (!on_row(std::move(parsed), comp_read, comp_total)) {
                        aborted_by_callback = true;
                        return false;
                    }
                    compact();
                }

                return !aborted_by_callback;
            });

        if (!res.has_value()) {
            return res.error();
        }
        return Result<void>::ok();
    }
};

XlsxReader::XlsxReader(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
XlsxReader::~XlsxReader() = default;
XlsxReader::XlsxReader(XlsxReader&&) noexcept = default;
XlsxReader& XlsxReader::operator=(XlsxReader&&) noexcept = default;

Result<XlsxReader> XlsxReader::open(std::string_view path) {
    auto impl = std::make_unique<Impl>();
    AURRY_TRY_VOID(impl->zip.open(path));
    AURRY_TRY_VOID(impl->parse_workbook_and_rels());
    AURRY_TRY_VOID(impl->parse_shared_strings());
    AURRY_TRY_VOID(impl->parse_styles());
    return XlsxReader(std::move(impl));
}

const std::vector<XlsxSheetInfo>& XlsxReader::sheets() const noexcept {
    return impl_->sheets;
}

Result<XlsxPreviewResult> XlsxReader::preview_sheet(
    const XlsxImportOptions& opts, int32_t max_sample_rows) const {
    AURRY_TRY(sheet_idx, impl_->resolve_sheet_index(opts.sheet_name));

    const uint64_t skip = static_cast<uint64_t>(std::max<int32_t>(0, opts.skip_rows));
    const size_t sniff_limit = std::max<size_t>(500, static_cast<size_t>(std::max<int32_t>(0, max_sample_rows)));

    bool header_captured = !opts.has_header;
    std::vector<std::string> raw_headers;
    std::vector<std::vector<std::string>> sample_strings;
    std::vector<std::vector<bool>> sample_nulls;

    AURRY_TRY_VOID(impl_->stream_rows(
        sheet_idx, [&](ParsedRow&& row, uint64_t, uint64_t) -> bool {
            if (row.row_num_1based <= skip) {
                return true;
            }
            if (!row.has_any_value) {
                return true;
            }
            if (!header_captured) {
                raw_headers = std::move(row.cells);
                header_captured = true;
                return true;
            }
            sample_strings.push_back(std::move(row.cells));
            sample_nulls.push_back(std::move(row.is_null));
            return sample_strings.size() < sniff_limit;
        }));

    if (!opts.has_header && raw_headers.empty() && !sample_strings.empty()) {
        size_t max_c = 0;
        for (const auto& r : sample_strings) max_c = std::max(max_c, r.size());
        raw_headers.reserve(max_c);
        for (size_t i = 0; i < max_c; ++i) {
            raw_headers.push_back("column_" + std::to_string(i + 1));
        }
    }

    XlsxPreviewResult res;
    res.sheets = impl_->sheets;
    res.selected_sheet = impl_->sheets[sheet_idx].name;

    CsvSniffer::infer_schema_from_rows(raw_headers, sample_strings, opts.protect_long_ids,
                                       opts.force_varchar_columns, res.columns,
                                       res.protected_id_columns);

    const size_t out_rows = std::min<size_t>(
        sample_strings.size(), static_cast<size_t>(std::max<int32_t>(0, max_sample_rows)));
    res.sample_rows.reserve(out_rows);
    for (size_t r = 0; r < out_rows; ++r) {
        std::vector<CellValue> row_vals;
        row_vals.reserve(res.columns.size());
        for (size_t c = 0; c < res.columns.size(); ++c) {
            if (c >= sample_strings[r].size() || sample_nulls[r][c]) {
                row_vals.push_back(CellValue::null_val());
            } else {
                const std::string& s = sample_strings[r][c];
                std::optional<double> hint_num;
                if (is_numeric_category(res.columns[c].category)) {
                    double dv = 0.0;
                    if (parse_double_c(s, dv)) hint_num = dv;
                }
                row_vals.push_back(CellValue::from_text(s, hint_num));
            }
        }
        res.sample_rows.push_back(std::move(row_vals));
    }

    return res;
}

Result<XlsxSchemaResult> XlsxReader::infer_sheet_schema(
    const XlsxImportOptions& opts, int32_t max_sniff_rows) const {
    AURRY_TRY(prev, preview_sheet(opts, max_sniff_rows));
    XlsxSchemaResult out;
    out.selected_sheet = std::move(prev.selected_sheet);
    out.columns = std::move(prev.columns);
    out.protected_id_columns = std::move(prev.protected_id_columns);
    return out;
}

Result<int64_t> XlsxReader::stream_sheet_to_appender(
    const XlsxImportOptions& opts,
    const std::vector<ColumnSchema>& schema,
    IRowAppender& appender,
    ProgressCallback on_progress) const {
    if (schema.empty()) {
        return Error::make(ErrorCode::InvalidArgument, "目标工作表不包含任何有效列");
    }
    AURRY_TRY(sheet_idx, impl_->resolve_sheet_index(opts.sheet_name));

    const uint64_t skip = static_cast<uint64_t>(std::max<int32_t>(0, opts.skip_rows));
    bool header_skipped = !opts.has_header;
    int64_t written_rows = 0;
    std::optional<Error> stream_error;

    AURRY_TRY_VOID(impl_->stream_rows(
        sheet_idx, [&](ParsedRow&& row, uint64_t comp_read, uint64_t comp_total) -> bool {
            if (row.row_num_1based <= skip) {
                return true;
            }
            if (!row.has_any_value) {
                return true;
            }
            if (!header_skipped) {
                header_skipped = true;
                return true;
            }

            auto br = appender.begin_row();
            if (!br) {
                stream_error = br.error();
                return false;
            }

            for (size_t c = 0; c < schema.size(); ++c) {
                const bool missing = (c >= row.cells.size() || row.is_null[c]);
                if (missing) {
                    auto r = appender.append_null();
                    if (!r) {
                        stream_error = r.error();
                        return false;
                    }
                    continue;
                }

                const std::string& val = row.cells[c];
                const auto cat = schema[c].category;

                if (cat == LogicalCategory::Text || cat == LogicalCategory::Other ||
                    cat == LogicalCategory::Blob) {
                    auto r = appender.append_varchar(val);
                    if (!r) {
                        stream_error = r.error();
                        return false;
                    }
                } else {
                    // 非文本列：空字符串按 NULL 处理
                    size_t s = 0, e = val.size();
                    while (s < e && (val[s] == ' ' || val[s] == '\t')) ++s;
                    while (e > s && (val[e - 1] == ' ' || val[e - 1] == '\t')) --e;
                    std::string_view tv(val.data() + s, e - s);
                    if (tv.empty()) {
                        auto r = appender.append_null();
                        if (!r) {
                            stream_error = r.error();
                            return false;
                        }
                        continue;
                    }

                    Result<void> r = Result<void>::ok();
                    switch (cat) {
                        case LogicalCategory::Boolean: {
                            if (tv == "true" || tv == "TRUE" || tv == "True" || tv == "1") {
                                r = appender.append_bool(true);
                            } else if (tv == "false" || tv == "FALSE" || tv == "False" || tv == "0") {
                                r = appender.append_bool(false);
                            } else {
                                r = appender.append_null();
                            }
                            break;
                        }
                        case LogicalCategory::Integer: {
                            int64_t iv = 0;
                            if (parse_int64_strict(tv, iv)) {
                                r = appender.append_int64(iv);
                            } else {
                                double dv = 0.0;
                                if (parse_double_c(tv, dv) && std::trunc(dv) == dv) {
                                    r = appender.append_int64(static_cast<int64_t>(dv));
                                } else {
                                    r = appender.append_null();
                                }
                            }
                            break;
                        }
                        case LogicalCategory::Decimal: {
                            // 优先使用精确字符串转入 DECIMAL，保留全部十进制精度；若失败则降级 double
                            r = appender.append_varchar(tv);
                            if (!r) {
                                double dv = 0.0;
                                if (parse_double_c(tv, dv)) {
                                    r = appender.append_double(dv);
                                } else {
                                    r = appender.append_null();
                                }
                            }
                            break;
                        }
                        case LogicalCategory::Float: {
                            double dv = 0.0;
                            if (parse_double_c(tv, dv)) {
                                r = appender.append_double(dv);
                            } else {
                                r = appender.append_null();
                            }
                            break;
                        }
                        case LogicalCategory::Date: {
                            int32_t days = 0;
                            if (parse_iso_date(tv, days)) {
                                r = appender.append_date_days(days);
                            } else {
                                int64_t us = 0;
                                if (parse_iso_timestamp(tv, us)) {
                                    r = appender.append_date_days(static_cast<int32_t>(us / 86400000000LL));
                                } else {
                                    r = appender.append_null();
                                }
                            }
                            break;
                        }
                        case LogicalCategory::Timestamp: {
                            int64_t us = 0;
                            int32_t days = 0;
                            if (parse_iso_timestamp(tv, us)) {
                                r = appender.append_timestamp_us(us);
                            } else if (parse_iso_date(tv, days)) {
                                r = appender.append_timestamp_us(static_cast<int64_t>(days) * 86400000000LL);
                            } else {
                                r = appender.append_null();
                            }
                            break;
                        }
                        default:
                            r = appender.append_varchar(val);
                            break;
                    }
                    if (!r) {
                        stream_error = r.error();
                        return false;
                    }
                }
            }

            auto er = appender.end_row();
            if (!er) {
                stream_error = er.error();
                return false;
            }
            ++written_rows;

            if (on_progress && (written_rows % 2048 == 0)) {
                double p = (comp_total > 0)
                               ? std::min(0.99, static_cast<double>(comp_read) /
                                                    static_cast<double>(comp_total))
                               : -1.0;
                if (!on_progress(p, "正在流式导入 Excel 工作表...")) {
                    stream_error = Error::make(ErrorCode::Cancelled, "用户已取消 Excel 导入");
                    return false;
                }
            }
            return true;
        }));

    if (stream_error.has_value()) {
        return *stream_error;
    }

    return appender.finish();
}

} // namespace aurry
