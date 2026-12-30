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

// ============================================================================
// 有界内存共享字符串表：超过内存上限时自动溢写至 RAII 临时文件并提供分页缓存查询
// ============================================================================

class SharedStringTable {
public:
    static constexpr size_t kPageSize = 64 * 1024;
    static constexpr size_t kMaxCachedPages = 32;

    explicit SharedStringTable(size_t mem_cap_bytes = XlsxReader::kDefaultSharedStringMemoryCapBytes)
        : mem_cap_bytes_(mem_cap_bytes) {}

    ~SharedStringTable() { cleanup(); }

    SharedStringTable(const SharedStringTable&) = delete;
    SharedStringTable& operator=(const SharedStringTable&) = delete;

    Result<void> push(std::string&& s) {
        if (!spilled_) {
            const size_t entry_bytes = s.size() + sizeof(std::string);
            if (in_mem_bytes_ + entry_bytes > mem_cap_bytes_) {
                AURRY_TRY_VOID(spill_to_disk());
            } else {
                in_mem_bytes_ += entry_bytes;
                in_mem_.push_back(std::move(s));
                return Result<void>::ok();
            }
        }
        return append_spilled(s);
    }

    Result<void> finish_building() {
        if (spilled_ && spill_out_.is_open()) {
            spill_out_.flush();
            if (!spill_out_) {
                return Error::make(ErrorCode::IoError, "刷新 Excel 共享字符串溢写文件失败",
                                   spill_path_.string());
            }
            spill_out_.close();
        }
        return Result<void>::ok();
    }

    [[nodiscard]] size_t size() const noexcept {
        return spilled_ ? (offsets_.empty() ? 0 : offsets_.size() - 1) : in_mem_.size();
    }

    [[nodiscard]] bool is_spilled() const noexcept { return spilled_; }
    [[nodiscard]] const std::filesystem::path& spill_path() const noexcept { return spill_path_; }

    [[nodiscard]] std::string get(size_t idx) const {
        if (!spilled_) {
            return (idx < in_mem_.size()) ? in_mem_[idx] : std::string{};
        }
        if (idx + 1 >= offsets_.size()) {
            return {};
        }
        const uint64_t start = offsets_[idx];
        const uint64_t end = offsets_[idx + 1];
        if (end <= start) {
            return {};
        }
        const size_t len = static_cast<size_t>(end - start);
        if (!ensure_reader_open()) {
            return {};
        }
        if (len > kPageSize) {
            std::string out(len, '\0');
            spill_in_.clear();
            spill_in_.seekg(static_cast<std::streamoff>(start), std::ios::beg);
            spill_in_.read(out.data(), static_cast<std::streamsize>(len));
            const auto got = static_cast<size_t>(spill_in_.gcount());
            out.resize(got);
            return out;
        }

        std::string out;
        out.reserve(len);
        uint64_t cur = start;
        size_t rem = len;
        while (rem > 0) {
            const uint64_t page_id = cur / kPageSize;
            const size_t page_off = static_cast<size_t>(cur % kPageSize);
            const std::string& page = load_page(page_id);
            if (page_off >= page.size()) {
                break;
            }
            const size_t take = std::min(rem, page.size() - page_off);
            out.append(page.data() + page_off, take);
            cur += take;
            rem -= take;
        }
        return out;
    }

private:
    Result<void> spill_to_disk() {
        namespace fs = std::filesystem;
        std::error_code ec;
        fs::path tmp_dir = fs::temp_directory_path(ec);
        if (ec || tmp_dir.empty()) {
            return Error::make(ErrorCode::IoError, "无法获取共享字符串溢写临时目录", ec.message());
        }
        spill_path_ = tmp_dir / (generate_id("aurry_xlsx_sst") + ".bin");
        spill_out_.open(spill_path_, std::ios::binary | std::ios::trunc);
        if (!spill_out_) {
            spill_path_.clear();
            return Error::make(ErrorCode::IoError, "无法创建 Excel 共享字符串溢写文件");
        }
        offsets_.clear();
        offsets_.reserve(in_mem_.size() + 64);
        offsets_.push_back(0);
        spill_write_offset_ = 0;

        for (const auto& existing : in_mem_) {
            AURRY_TRY_VOID(append_spilled(existing));
        }
        in_mem_.clear();
        in_mem_.shrink_to_fit();
        in_mem_bytes_ = 0;
        spilled_ = true;
        return Result<void>::ok();
    }

    Result<void> append_spilled(std::string_view sv) {
        if (!sv.empty()) {
            spill_out_.write(sv.data(), static_cast<std::streamsize>(sv.size()));
            if (!spill_out_) {
                return Error::make(ErrorCode::IoError, "写入 Excel 共享字符串溢写文件失败",
                                   spill_path_.string());
            }
        }
        spill_write_offset_ += sv.size();
        offsets_.push_back(spill_write_offset_);
        return Result<void>::ok();
    }

    bool ensure_reader_open() const {
        if (spill_in_.is_open()) return true;
        if (spill_path_.empty()) return false;
        spill_in_.open(spill_path_, std::ios::binary);
        return spill_in_.is_open();
    }

    const std::string& load_page(uint64_t page_id) const {
        if (auto it = page_cache_.find(page_id); it != page_cache_.end()) {
            return it->second;
        }
        if (page_cache_.size() >= kMaxCachedPages && !page_order_.empty()) {
            const uint64_t victim = page_order_.front();
            page_order_.erase(page_order_.begin());
            page_cache_.erase(victim);
        }
        const uint64_t offset = page_id * kPageSize;
        const size_t to_read = (offset < spill_write_offset_)
                                   ? static_cast<size_t>(
                                         std::min<uint64_t>(kPageSize, spill_write_offset_ - offset))
                                   : 0;
        std::string buf(to_read, '\0');
        if (to_read > 0) {
            spill_in_.clear();
            spill_in_.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
            spill_in_.read(buf.data(), static_cast<std::streamsize>(to_read));
            buf.resize(static_cast<size_t>(spill_in_.gcount()));
        }
        page_order_.push_back(page_id);
        auto [it, _] = page_cache_.emplace(page_id, std::move(buf));
        return it->second;
    }

    void cleanup() noexcept {
        if (spill_out_.is_open()) {
            spill_out_.close();
        }
        if (spill_in_.is_open()) {
            spill_in_.close();
        }
        if (!spill_path_.empty()) {
            std::error_code ec;
            std::filesystem::remove(spill_path_, ec);
            spill_path_.clear();
        }
    }

    size_t mem_cap_bytes_ = XlsxReader::kDefaultSharedStringMemoryCapBytes;
    bool spilled_ = false;
    std::vector<std::string> in_mem_;
    size_t in_mem_bytes_ = 0;

    std::filesystem::path spill_path_;
    std::ofstream spill_out_;
    mutable std::ifstream spill_in_;
    std::vector<uint64_t> offsets_;
    uint64_t spill_write_offset_ = 0;
    mutable std::unordered_map<uint64_t, std::string> page_cache_;
    mutable std::vector<uint64_t> page_order_;
};

// 从单个 <si>...</si> 内部 XML 提取纯文本（拼接所有 <t>，跳过 <rPh> 注音节点）
[[nodiscard]] std::string parse_si_body(std::string_view body) {
    std::string out;
    size_t pos = 0;
    const size_t n = body.size();
    bool in_rph = false;
    while (pos < n) {
        size_t lt = body.find('<', pos);
        if (lt == std::string_view::npos) break;
        if (lt + 4 <= n && body.substr(lt, 4) == "<!--") {
            size_t ec = body.find("-->", lt + 4);
            if (ec == std::string_view::npos) break;
            pos = ec + 3;
            continue;
        }
        size_t gt = find_tag_close(body, lt + 1);
        if (gt == std::string_view::npos) break;
        std::string_view tag = body.substr(lt + 1, gt - lt - 1);
        if (!tag.empty() && tag[0] == '/') {
            auto ln = strip_xml_ns(tag.substr(1));
            if (ln == "rPh") in_rph = false;
            pos = gt + 1;
            continue;
        }
        bool sc = (!tag.empty() && tag.back() == '/');
        if (sc) tag.remove_suffix(1);
        size_t sp = tag.find_first_of(" \t\r\n");
        auto ln = strip_xml_ns(sp == std::string_view::npos ? tag : tag.substr(0, sp));
        if (ln == "rPh") {
            if (!sc) in_rph = true;
            pos = gt + 1;
        } else if (ln == "t" && !in_rph) {
            if (sc) {
                pos = gt + 1;
            } else {
                size_t close_t = body.find("</", gt + 1);
                if (close_t == std::string_view::npos) break;
                out += xml_unescape(body.substr(gt + 1, close_t - gt - 1));
                size_t close_gt = body.find('>', close_t + 2);
                pos = (close_gt == std::string_view::npos) ? n : close_gt + 1;
            }
        } else {
            pos = gt + 1;
        }
    }
    return out;
}

[[nodiscard]] bool parse_decimal_literal_dims(std::string_view sv, size_t& int_digits,
                                              size_t& frac_digits) noexcept {
    if (sv.empty()) return false;
    size_t i = 0;
    if (sv[i] == '+' || sv[i] == '-') ++i;
    if (i >= sv.size()) return false;

    size_t total_digits = 0;
    size_t leading_int_start = i;
    bool seen_dot = false;
    size_t frac = 0;
    size_t int_end = sv.size();
    for (; i < sv.size(); ++i) {
        char c = sv[i];
        if (c >= '0' && c <= '9') {
            ++total_digits;
            if (seen_dot) ++frac;
        } else if (c == '.' && !seen_dot) {
            seen_dot = true;
            int_end = i;
        } else {
            return false;
        }
    }
    if (total_digits == 0) return false;
    size_t p = leading_int_start;
    while (p + 1 < int_end && sv[p] == '0') ++p;
    int_digits = (int_end > p) ? (int_end - p) : 1;
    frac_digits = frac;
    return true;
}

[[nodiscard]] bool parse_decimal_type_dims(std::string_view type_str, size_t& width,
                                           size_t& scale) noexcept {
    std::string up;
    up.reserve(type_str.size());
    for (char c : type_str) {
        up.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
    }
    if (up.rfind("DECIMAL(", 0) != 0 || up.back() != ')') return false;
    std::string_view inner(up.data() + 8, up.size() - 9);
    size_t comma = inner.find(',');
    if (comma == std::string_view::npos) return false;
    int64_t w = 0, s = 0;
    if (!parse_int64_strict(inner.substr(0, comma), w) ||
        !parse_int64_strict(inner.substr(comma + 1), s)) {
        return false;
    }
    if (w < 1 || w > 38 || s < 0 || s > w) return false;
    width = static_cast<size_t>(w);
    scale = static_cast<size_t>(s);
    return true;
}

[[nodiscard]] std::string compute_widened_decimal_type(std::string_view current_type,
                                                       std::string_view literal) {
    size_t int_d = 0, frac_d = 0;
    if (!parse_decimal_literal_dims(literal, int_d, frac_d)) {
        return "VARCHAR";
    }
    size_t cur_w = 18, cur_s = 2;
    (void)parse_decimal_type_dims(current_type, cur_w, cur_s);
    const size_t cur_i = (cur_w > cur_s) ? (cur_w - cur_s) : 1;
    const size_t new_s = std::max(cur_s, frac_d);
    const size_t new_i = std::max(cur_i, int_d);
    const size_t new_w = new_i + new_s;
    if (new_w > 38) {
        return "VARCHAR";
    }
    return "DECIMAL(" + std::to_string(std::max<size_t>(new_w, cur_w)) + "," +
           std::to_string(new_s) + ")";
}

void record_xlsx_drift(std::vector<XlsxTypeDrift>& drifts,
                       size_t col_idx,
                       const ColumnSchema& col,
                       std::string target_type,
                       int64_t row_num,
                       std::string_view sample_val) {
    for (auto& d : drifts) {
        if (d.column_index == col_idx) {
            if (d.widened_type == "VARCHAR") return;
            if (target_type == "VARCHAR") {
                d.widened_type = "VARCHAR";
                return;
            }
            size_t w1 = 18, s1 = 2, w2 = 18, s2 = 2;
            if (parse_decimal_type_dims(d.widened_type, w1, s1) &&
                parse_decimal_type_dims(target_type, w2, s2)) {
                const size_t ms = std::max(s1, s2);
                const size_t mi = std::max(w1 - s1, w2 - s2);
                const size_t mw = mi + ms;
                if (mw > 38) {
                    d.widened_type = "VARCHAR";
                } else {
                    d.widened_type =
                        "DECIMAL(" + std::to_string(mw) + "," + std::to_string(ms) + ")";
                }
            } else {
                d.widened_type = "VARCHAR";
            }
            return;
        }
    }
    XlsxTypeDrift drift;
    drift.column_index = col_idx;
    drift.column_name = col.name;
    drift.original_type = col.duckdb_type;
    drift.widened_type = std::move(target_type);
    drift.first_row_number = row_num;
    drift.sample_value = std::string(sample_val.substr(0, 128));
    drifts.push_back(std::move(drift));
}

// 从单个完整的 <row ...>...</row> 切片解析所有单元格（自动处理稀疏坐标与各类型）
ParsedRow parse_worksheet_row(std::string_view row_xml,
                              uint64_t fallback_row_num,
                              const SharedStringTable& shared_strings,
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
                val_str = shared_strings.get(static_cast<size_t>(idx));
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
    SharedStringTable shared_strings;
    std::vector<NumFormatKind> xf_formats;
    bool date1904 = false;

    explicit Impl(size_t shared_strings_mem_cap_bytes)
        : shared_strings(shared_strings_mem_cap_bytes) {}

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

        std::string pending;
        pending.reserve(128 * 1024);
        size_t cursor = 0;
        std::optional<Error> parse_error;

        auto compact = [&]() {
            if (cursor > 0 && (cursor >= 32768 || cursor == pending.size())) {
                pending.erase(0, cursor);
                cursor = 0;
            }
        };

        auto stream_res = zip.extract_stream(
            "xl/sharedStrings.xml",
            [&](const char* data, size_t len, uint64_t, uint64_t) -> bool {
                pending.append(data, len);
                while (cursor < pending.size()) {
                    size_t lt = pending.find('<', cursor);
                    if (lt == std::string::npos) {
                        cursor = pending.size();
                        compact();
                        break;
                    }
                    if (lt + 1 >= pending.size()) {
                        cursor = lt;
                        compact();
                        break;
                    }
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

                    std::string_view tag_body =
                        std::string_view(pending).substr(lt + 1, gt - lt - 1);
                    if (!tag_body.empty() && tag_body[0] == '/') {
                        cursor = gt + 1;
                        continue;
                    }
                    bool sc = (!tag_body.empty() && tag_body.back() == '/');
                    std::string_view trimmed =
                        sc ? tag_body.substr(0, tag_body.size() - 1) : tag_body;
                    size_t sp = trimmed.find_first_of(" \t\r\n");
                    std::string_view raw_name =
                        (sp == std::string_view::npos) ? trimmed : trimmed.substr(0, sp);
                    auto ln = strip_xml_ns(raw_name);

                    if (ln != "si") {
                        cursor = gt + 1;
                        continue;
                    }

                    if (sc) {
                        auto pr = shared_strings.push(std::string{});
                        if (!pr) {
                            parse_error = pr.error();
                            return false;
                        }
                        cursor = gt + 1;
                        compact();
                        continue;
                    }

                    std::string close_pat = "</" + std::string(raw_name) + ">";
                    size_t close_pos = pending.find(close_pat, gt + 1);
                    if (close_pos == std::string::npos) {
                        cursor = lt;
                        compact();
                        break;
                    }

                    std::string text = parse_si_body(
                        std::string_view(pending).substr(gt + 1, close_pos - gt - 1));
                    auto pr = shared_strings.push(std::move(text));
                    if (!pr) {
                        parse_error = pr.error();
                        return false;
                    }
                    cursor = close_pos + close_pat.size();
                    compact();
                }
                return true;
            });

        if (parse_error.has_value()) {
            return *parse_error;
        }
        if (!stream_res.has_value()) {
            return stream_res.error();
        }
        return shared_strings.finish_building();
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

Result<XlsxReader> XlsxReader::open(std::string_view path,
                                    size_t shared_strings_mem_cap_bytes) {
    auto impl = std::make_unique<Impl>(shared_strings_mem_cap_bytes);
    AURRY_TRY_VOID(impl->zip.open(path));
    AURRY_TRY_VOID(impl->parse_workbook_and_rels());
    AURRY_TRY_VOID(impl->parse_shared_strings());
    AURRY_TRY_VOID(impl->parse_styles());
    return XlsxReader(std::move(impl));
}

const std::vector<XlsxSheetInfo>& XlsxReader::sheets() const noexcept {
    return impl_->sheets;
}

bool XlsxReader::shared_strings_spilled() const noexcept {
    return impl_ && impl_->shared_strings.is_spilled();
}

size_t XlsxReader::shared_string_count() const noexcept {
    return impl_ ? impl_->shared_strings.size() : 0;
}

std::string XlsxReader::shared_strings_spill_path() const {
    return impl_ ? impl_->shared_strings.spill_path().string() : std::string{};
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
    ProgressCallback on_progress,
    std::vector<XlsxTypeDrift>* out_drifts) const {
    if (schema.empty()) {
        return Error::make(ErrorCode::InvalidArgument, "目标工作表不包含任何有效列");
    }
    AURRY_TRY(sheet_idx, impl_->resolve_sheet_index(opts.sheet_name));
    if (out_drifts != nullptr) {
        out_drifts->clear();
    }

    const uint64_t skip = static_cast<uint64_t>(std::max<int32_t>(0, opts.skip_rows));
    bool header_skipped = !opts.has_header;
    int64_t written_rows = 0;
    int64_t scanned_rows = 0;
    bool drift_detected = false;
    std::optional<Error> stream_error;

    // 仅校验单个单元格是否与当前 schema 类型兼容（用于漂移后单遍扫描其余列/行）
    auto inspect_cell_drift = [&](size_t c, std::string_view tv, int64_t row_num) {
        if (out_drifts == nullptr || tv.empty()) return;
        const auto cat = schema[c].category;
        switch (cat) {
            case LogicalCategory::Boolean:
                if (!(tv == "true" || tv == "TRUE" || tv == "True" || tv == "1" ||
                      tv == "false" || tv == "FALSE" || tv == "False" || tv == "0")) {
                    record_xlsx_drift(*out_drifts, c, schema[c], "VARCHAR", row_num, tv);
                }
                break;
            case LogicalCategory::Integer: {
                int64_t iv = 0;
                if (!parse_int64_strict(tv, iv)) {
                    double dv = 0.0;
                    if (!(parse_double_c(tv, dv) && std::trunc(dv) == dv &&
                          dv >= -9007199254740992.0 && dv <= 9007199254740992.0)) {
                        record_xlsx_drift(*out_drifts, c, schema[c], "VARCHAR", row_num, tv);
                    }
                }
                break;
            }
            case LogicalCategory::Decimal: {
                size_t int_d = 0, frac_d = 0;
                if (!parse_decimal_literal_dims(tv, int_d, frac_d)) {
                    record_xlsx_drift(*out_drifts, c, schema[c], "VARCHAR", row_num, tv);
                } else {
                    size_t cur_w = 18, cur_s = 2;
                    if (parse_decimal_type_dims(schema[c].duckdb_type, cur_w, cur_s)) {
                        const size_t cur_i = (cur_w > cur_s) ? (cur_w - cur_s) : 1;
                        if (int_d > cur_i || frac_d > cur_s) {
                            record_xlsx_drift(*out_drifts, c, schema[c],
                                              compute_widened_decimal_type(schema[c].duckdb_type, tv),
                                              row_num, tv);
                        }
                    }
                }
                break;
            }
            case LogicalCategory::Float: {
                double dv = 0.0;
                if (!parse_double_c(tv, dv)) {
                    record_xlsx_drift(*out_drifts, c, schema[c], "VARCHAR", row_num, tv);
                }
                break;
            }
            case LogicalCategory::Date: {
                int32_t days = 0;
                int64_t us = 0;
                if (!parse_iso_date(tv, days) && !parse_iso_timestamp(tv, us)) {
                    record_xlsx_drift(*out_drifts, c, schema[c], "VARCHAR", row_num, tv);
                }
                break;
            }
            case LogicalCategory::Timestamp: {
                int64_t us = 0;
                int32_t days = 0;
                if (!parse_iso_timestamp(tv, us) && !parse_iso_date(tv, days)) {
                    record_xlsx_drift(*out_drifts, c, schema[c], "VARCHAR", row_num, tv);
                }
                break;
            }
            default:
                break;
        }
    };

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
            ++scanned_rows;
            const int64_t cur_row_1based = static_cast<int64_t>(row.row_num_1based);

            if (drift_detected) {
                // 已检测到漂移：继续单遍扫描剩余行以一次性收集全部需拓宽列
                for (size_t c = 0; c < schema.size(); ++c) {
                    if (c >= row.cells.size() || row.is_null[c]) continue;
                    const std::string& val = row.cells[c];
                    size_t s = 0, e = val.size();
                    while (s < e && (val[s] == ' ' || val[s] == '\t')) ++s;
                    while (e > s && (val[e - 1] == ' ' || val[e - 1] == '\t')) --e;
                    inspect_cell_drift(c, std::string_view(val.data() + s, e - s), cur_row_1based);
                }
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
                    bool cell_drifted = false;
                    std::string widened_target = "VARCHAR";

                    switch (cat) {
                        case LogicalCategory::Boolean: {
                            if (tv == "true" || tv == "TRUE" || tv == "True" || tv == "1") {
                                r = appender.append_bool(true);
                            } else if (tv == "false" || tv == "FALSE" || tv == "False" || tv == "0") {
                                r = appender.append_bool(false);
                            } else {
                                cell_drifted = true;
                            }
                            break;
                        }
                        case LogicalCategory::Integer: {
                            int64_t iv = 0;
                            if (parse_int64_strict(tv, iv)) {
                                r = appender.append_int64(iv);
                            } else {
                                double dv = 0.0;
                                if (parse_double_c(tv, dv) && std::trunc(dv) == dv &&
                                    dv >= -9007199254740992.0 && dv <= 9007199254740992.0) {
                                    r = appender.append_int64(static_cast<int64_t>(dv));
                                } else {
                                    cell_drifted = true;
                                }
                            }
                            break;
                        }
                        case LogicalCategory::Decimal: {
                            // 严格使用精确十进制字符串写入 DECIMAL，严禁降级为 double 丢失精度或静默置 NULL
                            size_t int_d = 0, frac_d = 0;
                            if (!parse_decimal_literal_dims(tv, int_d, frac_d)) {
                                cell_drifted = true;
                                widened_target = "VARCHAR";
                            } else {
                                r = appender.append_varchar(tv);
                                if (!r) {
                                    cell_drifted = true;
                                    widened_target =
                                        compute_widened_decimal_type(schema[c].duckdb_type, tv);
                                    r = Result<void>::ok();
                                }
                            }
                            break;
                        }
                        case LogicalCategory::Float: {
                            double dv = 0.0;
                            if (parse_double_c(tv, dv)) {
                                r = appender.append_double(dv);
                            } else {
                                cell_drifted = true;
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
                                    constexpr int64_t kUsPerDay = 86400000000LL;
                                    int64_t fl_days = us / kUsPerDay;
                                    if (us % kUsPerDay < 0) {
                                        --fl_days;
                                    }
                                    r = appender.append_date_days(static_cast<int32_t>(fl_days));
                                } else {
                                    cell_drifted = true;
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
                                cell_drifted = true;
                            }
                            break;
                        }
                        default:
                            r = appender.append_varchar(val);
                            break;
                    }

                    if (cell_drifted) {
                        if (out_drifts != nullptr) {
                            record_xlsx_drift(*out_drifts, c, schema[c], std::move(widened_target),
                                              cur_row_1based, tv);
                            drift_detected = true;
                            // 顺便检查本行剩余列
                            for (size_t rc = c + 1; rc < schema.size(); ++rc) {
                                if (rc >= row.cells.size() || row.is_null[rc]) continue;
                                const std::string& rv = row.cells[rc];
                                size_t rs = 0, re = rv.size();
                                while (rs < re && (rv[rs] == ' ' || rv[rs] == '\t')) ++rs;
                                while (re > rs && (rv[re - 1] == ' ' || rv[re - 1] == '\t')) --re;
                                inspect_cell_drift(rc, std::string_view(rv.data() + rs, re - rs),
                                                   cur_row_1based);
                            }
                            return true;
                        }
                        stream_error = Error::make(
                            ErrorCode::FormatError,
                            "Excel 列类型不匹配，无法无损写入目标类型",
                            schema[c].name + " (" + schema[c].duckdb_type + ") row " +
                                std::to_string(cur_row_1based) + ": " + std::string(tv));
                        return false;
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
    if (drift_detected) {
        return int64_t{0};
    }

    return appender.finish();
}

} // namespace aurry
