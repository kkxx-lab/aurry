#include "ingest/xlsx_writer.hpp"
#include "ingest/csv_sniffer.hpp"
#include "ingest/xml_zip_utils.hpp"

#include "core/sql_utils.hpp"

#include <zlib.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <unordered_set>

namespace aurry {
namespace {

using namespace ingest_detail;

struct DeflateGuard {
    z_stream zs{};
    bool active = false;
    ~DeflateGuard() {
        if (active) deflateEnd(&zs);
    }
};

struct ZipWrittenEntry {
    std::string name;
    uint16_t compression_method = 8;
    uint32_t crc32_val = 0;
    uint64_t compressed_size = 0;
    uint64_t uncompressed_size = 0;
    uint64_t local_header_offset = 0;
    bool lfh_has_zip64_extra = false;
    bool used_data_descriptor = false;
};

// 清洗 Excel 工作表名称：禁止 \ / ? * [ ] :，最长 31 个 Unicode 字符
[[nodiscard]] std::string sanitize_sheet_name(std::string_view raw,
                                              std::unordered_set<std::string>& used) {
    std::string clean;
    clean.reserve(raw.size());
    size_t cp_count = 0;
    for (size_t i = 0; i < raw.size() && cp_count < 31;) {
        unsigned char c = static_cast<unsigned char>(raw[i]);
        size_t clen = 1;
        if ((c & 0x80u) == 0) clen = 1;
        else if ((c & 0xE0u) == 0xC0u) clen = 2;
        else if ((c & 0xF0u) == 0xE0u) clen = 3;
        else if ((c & 0xF8u) == 0xF0u) clen = 4;
        if (i + clen > raw.size()) break;

        if (clen == 1 && (c == '\\' || c == '/' || c == '?' || c == '*' ||
                          c == '[' || c == ']' || c == ':')) {
            clean.push_back('_');
        } else if (clen == 1 && c < 0x20u) {
            clean.push_back(' ');
        } else {
            clean.append(raw.data() + i, clen);
        }
        i += clen;
        ++cp_count;
    }

    // 去除首尾单引号与空白
    while (!clean.empty() && (clean.front() == '\'' || clean.front() == ' ')) {
        clean.erase(clean.begin());
    }
    while (!clean.empty() && (clean.back() == '\'' || clean.back() == ' ')) {
        clean.pop_back();
    }
    if (clean.empty()) {
        clean = "Sheet1";
    }

    std::string unique = clean;
    int suffix = 2;
    while (used.contains(unique)) {
        std::string sfx = "_" + std::to_string(suffix++);
        // 避免超长（按字节安全回退 UTF-8 字符边界）
        std::string base = clean;
        while (base.size() + sfx.size() > 31 && !base.empty()) {
            base.pop_back();
            while (!base.empty() && (static_cast<unsigned char>(base.back()) & 0xC0u) == 0x80u) {
                base.pop_back();
            }
        }
        unique = base + sfx;
    }
    used.insert(unique);
    return unique;
}

// 统计十进制数字的有效位数（Excel 数值单元格底层是 IEEE-754 double，超过 15 位会精度丢失）
[[nodiscard]] size_t count_numeric_digits(std::string_view sv) noexcept {
    size_t digits = 0;
    for (char c : sv) {
        if (c >= '0' && c <= '9') ++digits;
    }
    return digits;
}

[[nodiscard]] bool needs_space_preserve(std::string_view sv) noexcept {
    if (sv.empty()) return false;
    return sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\n' || sv.front() == '\r' ||
           sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\n' || sv.back() == '\r';
}

void append_inline_str_cell(std::string& buf, std::string_view ref, std::string_view text,
                            int style_idx) {
    buf += "<c r=\"";
    buf += ref;
    buf += "\" t=\"inlineStr\" s=\"";
    buf += std::to_string(style_idx);
    buf += "\"><is><t";
    if (needs_space_preserve(text)) {
        buf += " xml:space=\"preserve\"";
    }
    buf += ">";
    buf += xml_escape(text);
    buf += "</t></is></c>";
}

} // namespace

struct XlsxWriter::Impl {
    std::string output_path;
    std::ofstream out;
    bool opened = false;
    bool finished = false;
    bool aborted = false;
    bool force_zip64 = false;

    // 当前活动 ZIP 条目流式压缩状态
    bool entry_open = false;
    ZipWrittenEntry cur_entry;
    DeflateGuard deflater;
    std::string raw_chunk_buf;
    std::vector<uint8_t> comp_buf;

    // 当前活动工作表状态
    bool sheet_open = false;
    std::vector<ColumnSchema> cur_columns;
    uint64_t cur_row_num = 0; // 1-based Excel 行号
    int64_t total_data_rows = 0;

    std::vector<std::string> sheet_names;
    std::unordered_set<std::string> used_sheet_names;
    std::vector<ZipWrittenEntry> entries;

    Result<void> ensure_open() {
        if (opened) return Result<void>::ok();
        namespace fs = std::filesystem;
        std::error_code ec;
        fs::path p(output_path);
        if (p.has_parent_path() && !fs::exists(p.parent_path(), ec)) {
            fs::create_directories(p.parent_path(), ec);
            if (ec) {
                return Error::make(ErrorCode::IoError, "无法创建导出目标目录", ec.message());
            }
        }
        out.open(p, std::ios::binary | std::ios::trunc);
        if (!out) {
            return Error::make(ErrorCode::IoError, "无法创建 .xlsx 导出文件", output_path);
        }
        comp_buf.resize(65536);
        raw_chunk_buf.reserve(65536 + 4096);
        opened = true;
        return Result<void>::ok();
    }

    Result<void> begin_zip_entry(std::string entry_name, uint16_t method = 8) {
        AURRY_TRY_VOID(ensure_open());
        auto pos = out.tellp();
        if (pos < 0) {
            return Error::make(ErrorCode::IoError, "获取 .xlsx 文件写入偏移失败");
        }
        cur_entry = ZipWrittenEntry{};
        cur_entry.name = std::move(entry_name);
        cur_entry.compression_method = method;
        cur_entry.crc32_val = static_cast<uint32_t>(crc32(0L, Z_NULL, 0));
        cur_entry.compressed_size = 0;
        cur_entry.uncompressed_size = 0;
        cur_entry.local_header_offset = static_cast<uint64_t>(static_cast<std::streamoff>(pos));
        cur_entry.lfh_has_zip64_extra = force_zip64;
        cur_entry.used_data_descriptor = false;

        // 写入 30 字节 Local File Header（CRC 与大小在 end_zip_entry 时回填；强制 ZIP64 时预留 20 字节扩展字段）
        std::string lfh;
        lfh.reserve(30 + cur_entry.name.size() + (cur_entry.lfh_has_zip64_extra ? 20u : 0u));
        append_u32_le(lfh, 0x04034b50u);
        append_u16_le(lfh, cur_entry.lfh_has_zip64_extra ? 45u : 20u); // version needed (4.5 for ZIP64)
        append_u16_le(lfh, 0x0800u); // UTF-8 flag
        append_u16_le(lfh, method);
        append_u16_le(lfh, 0x0000u); // mod time
        append_u16_le(lfh, 0x5A21u); // mod date (2025-01-01)
        append_u32_le(lfh, 0);       // crc32 placeholder
        append_u32_le(lfh, cur_entry.lfh_has_zip64_extra ? 0xFFFFFFFFu : 0u); // compressed size
        append_u32_le(lfh, cur_entry.lfh_has_zip64_extra ? 0xFFFFFFFFu : 0u); // uncompressed size
        append_u16_le(lfh, static_cast<uint16_t>(cur_entry.name.size()));
        append_u16_le(lfh, cur_entry.lfh_has_zip64_extra ? 20u : 0u); // extra len
        lfh += cur_entry.name;
        if (cur_entry.lfh_has_zip64_extra) {
            append_u16_le(lfh, 0x0001u); // ZIP64 Extended Information Extra Field
            append_u16_le(lfh, 16u);     // data size: uncompressed (8) + compressed (8)
            append_u64_le(lfh, 0ULL);    // uncompressed size placeholder
            append_u64_le(lfh, 0ULL);    // compressed size placeholder
        }

        out.write(lfh.data(), static_cast<std::streamsize>(lfh.size()));
        if (!out) {
            return Error::make(ErrorCode::IoError, "写入 ZIP 本地文件头失败");
        }

        if (method == 8) {
            deflater.zs = z_stream{};
            if (deflateInit2(&deflater.zs, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8,
                             Z_DEFAULT_STRATEGY) != Z_OK) {
                return Error::make(ErrorCode::InternalError, "zlib deflateInit2 初始化失败");
            }
            deflater.active = true;
        }
        entry_open = true;
        return Result<void>::ok();
    }

    Result<void> feed_zip_bytes(const char* data, size_t len) {
        if (len == 0) return Result<void>::ok();
        constexpr size_t kMaxZlibChunk = 1ULL << 30; // 1 GiB safe uInt chunk
        size_t offset = 0;
        while (offset < len) {
            const size_t step = std::min(len - offset, kMaxZlibChunk);
            const char* ptr = data + offset;
            cur_entry.crc32_val = static_cast<uint32_t>(
                crc32(cur_entry.crc32_val, reinterpret_cast<const Bytef*>(ptr),
                      static_cast<uInt>(step)));
            cur_entry.uncompressed_size += static_cast<uint64_t>(step);

            if (cur_entry.compression_method == 0) {
                out.write(ptr, static_cast<std::streamsize>(step));
                if (!out) return Error::make(ErrorCode::IoError, "写入 ZIP 数据块失败");
                cur_entry.compressed_size += static_cast<uint64_t>(step);
            } else {
                deflater.zs.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(ptr));
                deflater.zs.avail_in = static_cast<uInt>(step);
                while (deflater.zs.avail_in > 0) {
                    deflater.zs.next_out = comp_buf.data();
                    deflater.zs.avail_out = static_cast<uInt>(comp_buf.size());
                    int ret = deflate(&deflater.zs, Z_NO_FLUSH);
                    if (ret != Z_OK && ret != Z_BUF_ERROR) {
                        return Error::make(ErrorCode::InternalError, "zlib DEFLATE 压缩失败");
                    }
                    const size_t have = comp_buf.size() - deflater.zs.avail_out;
                    if (have > 0) {
                        out.write(reinterpret_cast<const char*>(comp_buf.data()),
                                  static_cast<std::streamsize>(have));
                        if (!out) return Error::make(ErrorCode::IoError, "写入压缩数据块失败");
                        cur_entry.compressed_size += static_cast<uint64_t>(have);
                    }
                }
            }
            offset += step;
        }
        return Result<void>::ok();
    }

    Result<void> flush_raw_chunk() {
        if (raw_chunk_buf.empty()) return Result<void>::ok();
        auto r = feed_zip_bytes(raw_chunk_buf.data(), raw_chunk_buf.size());
        raw_chunk_buf.clear();
        return r;
    }

    Result<void> end_zip_entry() {
        if (!entry_open) return Result<void>::ok();
        AURRY_TRY_VOID(flush_raw_chunk());

        if (cur_entry.compression_method == 8 && deflater.active) {
            deflater.zs.next_in = nullptr;
            deflater.zs.avail_in = 0;
            while (true) {
                deflater.zs.next_out = comp_buf.data();
                deflater.zs.avail_out = static_cast<uInt>(comp_buf.size());
                int ret = deflate(&deflater.zs, Z_FINISH);
                const size_t have = comp_buf.size() - deflater.zs.avail_out;
                if (have > 0) {
                    out.write(reinterpret_cast<const char*>(comp_buf.data()),
                              static_cast<std::streamsize>(have));
                    if (!out) return Error::make(ErrorCode::IoError, "写入压缩尾块失败");
                    cur_entry.compressed_size += static_cast<uint64_t>(have);
                }
                if (ret == Z_STREAM_END) break;
                if (ret != Z_OK && ret != Z_BUF_ERROR) {
                    return Error::make(ErrorCode::InternalError, "zlib DEFLATE 结束失败");
                }
            }
            deflateEnd(&deflater.zs);
            deflater.active = false;
        }

        // 回填 Local File Header 中的 CRC-32、压缩大小、原始大小（超 4 GiB 自动升级为 ZIP64）
        auto end_pos = out.tellp();
        if (end_pos < 0) {
            return Error::make(ErrorCode::IoError, "获取 .xlsx 条目结束偏移失败");
        }
        const bool size_overflow =
            (cur_entry.compressed_size >= 0xFFFFFFFFULL ||
             cur_entry.uncompressed_size >= 0xFFFFFFFFULL);

        if (cur_entry.lfh_has_zip64_extra) {
            std::string crc_patch;
            crc_patch.reserve(4);
            append_u32_le(crc_patch, cur_entry.crc32_val);
            out.seekp(static_cast<std::streamoff>(cur_entry.local_header_offset + 14ULL),
                      std::ios::beg);
            out.write(crc_patch.data(), 4);

            std::string z64_patch;
            z64_patch.reserve(16);
            append_u64_le(z64_patch, cur_entry.uncompressed_size);
            append_u64_le(z64_patch, cur_entry.compressed_size);
            out.seekp(static_cast<std::streamoff>(cur_entry.local_header_offset + 30ULL +
                                                  cur_entry.name.size() + 4ULL),
                      std::ios::beg);
            out.write(z64_patch.data(), 16);
            out.seekp(end_pos, std::ios::beg);
        } else if (size_overflow) {
            // 流式条目在写入过程中超过 4 GiB：标记 Data Descriptor 位 (0x0808) 并在流尾附加 24 字节 ZIP64 Data Descriptor
            cur_entry.used_data_descriptor = true;
            std::string hdr_patch;
            hdr_patch.reserve(4);
            append_u16_le(hdr_patch, 45u);     // version needed 4.5
            append_u16_le(hdr_patch, 0x0808u); // UTF-8 + Data Descriptor
            out.seekp(static_cast<std::streamoff>(cur_entry.local_header_offset + 4ULL),
                      std::ios::beg);
            out.write(hdr_patch.data(), 4);

            out.seekp(end_pos, std::ios::beg);
            std::string dd;
            dd.reserve(24);
            append_u32_le(dd, 0x08074b50u);
            append_u32_le(dd, cur_entry.crc32_val);
            append_u64_le(dd, cur_entry.compressed_size);
            append_u64_le(dd, cur_entry.uncompressed_size);
            out.write(dd.data(), static_cast<std::streamsize>(dd.size()));
        } else {
            std::string patch;
            patch.reserve(12);
            append_u32_le(patch, cur_entry.crc32_val);
            append_u32_le(patch, static_cast<uint32_t>(cur_entry.compressed_size));
            append_u32_le(patch, static_cast<uint32_t>(cur_entry.uncompressed_size));
            out.seekp(static_cast<std::streamoff>(cur_entry.local_header_offset + 14ULL),
                      std::ios::beg);
            out.write(patch.data(), 12);
            out.seekp(end_pos, std::ios::beg);
        }
        if (!out) {
            return Error::make(ErrorCode::IoError, "回填 ZIP 本地文件头校验信息失败");
        }

        entries.push_back(std::move(cur_entry));
        entry_open = false;
        return Result<void>::ok();
    }

    Result<void> write_small_entry(std::string entry_name, std::string_view content) {
        AURRY_TRY_VOID(begin_zip_entry(std::move(entry_name), 8));
        AURRY_TRY_VOID(feed_zip_bytes(content.data(), content.size()));
        return end_zip_entry();
    }

    Result<void> write_ooxml_metadata_and_cd() {
        const size_t n_sheets = sheet_names.size();

        // 1. [Content_Types].xml
        std::string ct =
            "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
            "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
            "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
            "<Default Extension=\"xml\" ContentType=\"application/xml\"/>"
            "<Override PartName=\"/xl/workbook.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml\"/>"
            "<Override PartName=\"/xl/styles.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.styles+xml\"/>";
        for (size_t i = 0; i < n_sheets; ++i) {
            ct += "<Override PartName=\"/xl/worksheets/sheet" + std::to_string(i + 1) +
                  ".xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml\"/>";
        }
        ct += "</Types>";
        AURRY_TRY_VOID(write_small_entry("[Content_Types].xml", ct));

        // 2. _rels/.rels
        constexpr std::string_view kRootRels =
            "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
            "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
            "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"xl/workbook.xml\"/>"
            "</Relationships>";
        AURRY_TRY_VOID(write_small_entry("_rels/.rels", kRootRels));

        // 3. xl/workbook.xml
        std::string wb =
            "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
            "<workbook xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" "
            "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">"
            "<workbookPr date1904=\"0\"/>"
            "<sheets>";
        for (size_t i = 0; i < n_sheets; ++i) {
            wb += "<sheet name=\"" + xml_escape(sheet_names[i]) + "\" sheetId=\"" +
                  std::to_string(i + 1) + "\" r:id=\"rId" + std::to_string(i + 1) + "\"/>";
        }
        wb += "</sheets></workbook>";
        AURRY_TRY_VOID(write_small_entry("xl/workbook.xml", wb));

        // 4. xl/_rels/workbook.xml.rels
        std::string wb_rels =
            "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
            "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">";
        for (size_t i = 0; i < n_sheets; ++i) {
            wb_rels += "<Relationship Id=\"rId" + std::to_string(i + 1) +
                       "\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\" "
                       "Target=\"worksheets/sheet" +
                       std::to_string(i + 1) + ".xml\"/>";
        }
        wb_rels += "<Relationship Id=\"rId" + std::to_string(n_sheets + 1) +
                   "\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles\" "
                   "Target=\"styles.xml\"/>";
        wb_rels += "</Relationships>";
        AURRY_TRY_VOID(write_small_entry("xl/_rels/workbook.xml.rels", wb_rels));

        // 5. xl/styles.xml (s=0 常规, s=1 加粗表头, s=2 文本 @, s=3 日期, s=4 日期时间)
        constexpr std::string_view kStylesXml =
            "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
            "<styleSheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">"
            "<numFmts count=\"2\">"
            "<numFmt numFmtId=\"164\" formatCode=\"yyyy-mm-dd\"/>"
            "<numFmt numFmtId=\"165\" formatCode=\"yyyy-mm-dd hh:mm:ss\"/>"
            "</numFmts>"
            "<fonts count=\"2\">"
            "<font><sz val=\"11\"/><name val=\"Calibri\"/></font>"
            "<font><b/><sz val=\"11\"/><name val=\"Calibri\"/></font>"
            "</fonts>"
            "<fills count=\"3\">"
            "<fill><patternFill patternType=\"none\"/></fill>"
            "<fill><patternFill patternType=\"gray125\"/></fill>"
            "<fill><patternFill patternType=\"solid\"><fgColor rgb=\"FFF1F3F6\"/></patternFill></fill>"
            "</fills>"
            "<borders count=\"1\"><border><left/><right/><top/><bottom/><diagonal/></border></borders>"
            "<cellStyleXfs count=\"1\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\"/></cellStyleXfs>"
            "<cellXfs count=\"5\">"
            "<xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\" xfId=\"0\"/>"
            "<xf numFmtId=\"0\" fontId=\"1\" fillId=\"2\" borderId=\"0\" xfId=\"0\" applyFont=\"1\" applyFill=\"1\"/>"
            "<xf numFmtId=\"49\" fontId=\"0\" fillId=\"0\" borderId=\"0\" xfId=\"0\" applyNumberFormat=\"1\"/>"
            "<xf numFmtId=\"164\" fontId=\"0\" fillId=\"0\" borderId=\"0\" xfId=\"0\" applyNumberFormat=\"1\"/>"
            "<xf numFmtId=\"165\" fontId=\"0\" fillId=\"0\" borderId=\"0\" xfId=\"0\" applyNumberFormat=\"1\"/>"
            "</cellXfs>"
            "</styleSheet>";
        AURRY_TRY_VOID(write_small_entry("xl/styles.xml", kStylesXml));

        // 6. 写入 Central Directory（按需附带 ZIP64 Extra Field 0x0001）
        auto cd_pos = out.tellp();
        if (cd_pos < 0) {
            return Error::make(ErrorCode::IoError, "获取 .xlsx 中央目录偏移失败");
        }
        const uint64_t cd_offset = static_cast<uint64_t>(static_cast<std::streamoff>(cd_pos));
        std::string cd;
        cd.reserve(entries.size() * 112);
        for (const auto& e : entries) {
            const bool need_z64_uncomp = force_zip64 || e.uncompressed_size >= 0xFFFFFFFFULL;
            const bool need_z64_comp = force_zip64 || e.compressed_size >= 0xFFFFFFFFULL;
            const bool need_z64_offset = force_zip64 || e.local_header_offset >= 0xFFFFFFFFULL;
            const bool need_z64_entry = need_z64_uncomp || need_z64_comp || need_z64_offset ||
                                        e.lfh_has_zip64_extra || e.used_data_descriptor;

            std::string extra;
            if (need_z64_uncomp || need_z64_comp || need_z64_offset) {
                const uint16_t z64_payload_len = static_cast<uint16_t>(
                    (need_z64_uncomp ? 8u : 0u) + (need_z64_comp ? 8u : 0u) +
                    (need_z64_offset ? 8u : 0u));
                extra.reserve(4u + z64_payload_len);
                append_u16_le(extra, 0x0001u);
                append_u16_le(extra, z64_payload_len);
                if (need_z64_uncomp) append_u64_le(extra, e.uncompressed_size);
                if (need_z64_comp) append_u64_le(extra, e.compressed_size);
                if (need_z64_offset) append_u64_le(extra, e.local_header_offset);
            }

            const uint16_t ver = need_z64_entry ? 45u : 20u;
            const uint16_t flags = e.used_data_descriptor ? 0x0808u : 0x0800u;
            append_u32_le(cd, 0x02014b50u);
            append_u16_le(cd, ver);   // version made by
            append_u16_le(cd, ver);   // version needed
            append_u16_le(cd, flags); // UTF-8 flag (+ optional Data Descriptor)
            append_u16_le(cd, e.compression_method);
            append_u16_le(cd, 0x0000u);
            append_u16_le(cd, 0x5A21u);
            append_u32_le(cd, e.crc32_val);
            append_u32_le(cd, need_z64_comp ? 0xFFFFFFFFu : static_cast<uint32_t>(e.compressed_size));
            append_u32_le(cd, need_z64_uncomp ? 0xFFFFFFFFu : static_cast<uint32_t>(e.uncompressed_size));
            append_u16_le(cd, static_cast<uint16_t>(e.name.size()));
            append_u16_le(cd, static_cast<uint16_t>(extra.size())); // extra len
            append_u16_le(cd, 0);                                   // comment len
            append_u16_le(cd, 0);                                   // disk number
            append_u16_le(cd, 0);                                   // internal attrs
            append_u32_le(cd, 0);                                   // external attrs
            append_u32_le(cd, need_z64_offset ? 0xFFFFFFFFu
                                              : static_cast<uint32_t>(e.local_header_offset));
            cd += e.name;
            cd += extra;
        }
        out.write(cd.data(), static_cast<std::streamsize>(cd.size()));

        const uint64_t cd_size = static_cast<uint64_t>(cd.size());
        const uint64_t cd_entries = static_cast<uint64_t>(entries.size());
        const bool need_z64_eocd = force_zip64 || cd_entries >= 0xFFFFULL ||
                                   cd_size >= 0xFFFFFFFFULL || cd_offset >= 0xFFFFFFFFULL;

        // 7. 若达到 32 位 / 16 位上限或强制 ZIP64，写入 ZIP64 EOCD (56B) 与 ZIP64 EOCD Locator (20B)
        if (need_z64_eocd) {
            const uint64_t z64_eocd_offset = cd_offset + cd_size;
            std::string z64;
            z64.reserve(56 + 20);
            // ZIP64 End of Central Directory Record (0x06064b50)
            append_u32_le(z64, 0x06064b50u);
            append_u64_le(z64, 44ULL);      // size of remaining ZIP64 EOCD record
            append_u16_le(z64, 45u);        // version made by
            append_u16_le(z64, 45u);        // version needed
            append_u32_le(z64, 0u);         // disk number
            append_u32_le(z64, 0u);         // disk with CD
            append_u64_le(z64, cd_entries); // entries on this disk
            append_u64_le(z64, cd_entries); // total entries
            append_u64_le(z64, cd_size);    // size of CD
            append_u64_le(z64, cd_offset);  // offset of CD
            // ZIP64 End of Central Directory Locator (0x07064b50)
            append_u32_le(z64, 0x07064b50u);
            append_u32_le(z64, 0u);              // disk with ZIP64 EOCD
            append_u64_le(z64, z64_eocd_offset); // relative offset of ZIP64 EOCD
            append_u32_le(z64, 1u);              // total number of disks
            out.write(z64.data(), static_cast<std::streamsize>(z64.size()));
        }

        // 8. 写入 End of Central Directory (EOCD)
        const uint16_t eocd_entries =
            (force_zip64 || cd_entries >= 0xFFFFULL) ? 0xFFFFu : static_cast<uint16_t>(cd_entries);
        const uint32_t eocd_cd_size =
            (force_zip64 || cd_size >= 0xFFFFFFFFULL) ? 0xFFFFFFFFu : static_cast<uint32_t>(cd_size);
        const uint32_t eocd_cd_offset =
            (force_zip64 || cd_offset >= 0xFFFFFFFFULL) ? 0xFFFFFFFFu : static_cast<uint32_t>(cd_offset);

        std::string eocd;
        eocd.reserve(22);
        append_u32_le(eocd, 0x06054b50u);
        append_u16_le(eocd, 0);
        append_u16_le(eocd, 0);
        append_u16_le(eocd, eocd_entries);
        append_u16_le(eocd, eocd_entries);
        append_u32_le(eocd, eocd_cd_size);
        append_u32_le(eocd, eocd_cd_offset);
        append_u16_le(eocd, 0);
        out.write(eocd.data(), static_cast<std::streamsize>(eocd.size()));

        out.flush();
        if (!out) {
            return Error::make(ErrorCode::IoError, "写入 .xlsx 中央目录并刷新文件失败");
        }
        return Result<void>::ok();
    }
};

XlsxWriter::XlsxWriter(std::string output_path) : impl_(std::make_unique<Impl>()) {
    impl_->output_path = std::move(output_path);
}

XlsxWriter::~XlsxWriter() {
    if (impl_ && impl_->opened && !impl_->finished && !impl_->aborted) {
        abort();
    }
}

XlsxWriter::XlsxWriter(XlsxWriter&&) noexcept = default;
XlsxWriter& XlsxWriter::operator=(XlsxWriter&&) noexcept = default;

Result<void> XlsxWriter::begin_sheet(std::string_view sheet_name,
                                     const std::vector<ColumnSchema>& columns,
                                     bool write_header) {
    if (impl_->finished || impl_->aborted) {
        return Error::make(ErrorCode::InvalidArgument, "XlsxWriter 已关闭，无法开始新工作表");
    }
    if (impl_->sheet_open) {
        AURRY_TRY_VOID(end_sheet());
    }

    std::string clean_name = sanitize_sheet_name(sheet_name, impl_->used_sheet_names);
    impl_->sheet_names.push_back(clean_name);
    const size_t sheet_idx_1based = impl_->sheet_names.size();

    AURRY_TRY_VOID(impl_->begin_zip_entry(
        "xl/worksheets/sheet" + std::to_string(sheet_idx_1based) + ".xml", 8));

    impl_->sheet_open = true;
    impl_->cur_columns = columns;
    impl_->cur_row_num = 0;

    impl_->raw_chunk_buf +=
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
        "<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">"
        "<sheetData>";

    if (write_header && !columns.empty()) {
        ++impl_->cur_row_num;
        impl_->raw_chunk_buf += "<row r=\"1\">";
        for (size_t c = 0; c < columns.size(); ++c) {
            std::string ref = col_index_to_letters(static_cast<uint32_t>(c)) + "1";
            append_inline_str_cell(impl_->raw_chunk_buf, ref, columns[c].name, 1);
        }
        impl_->raw_chunk_buf += "</row>";
    }

    if (impl_->raw_chunk_buf.size() >= 65536) {
        AURRY_TRY_VOID(impl_->flush_raw_chunk());
    }
    return Result<void>::ok();
}

Result<void> XlsxWriter::write_row(const std::vector<CellValue>& row) {
    if (!impl_->sheet_open) {
        return Error::make(ErrorCode::InvalidArgument, "尚未调用 begin_sheet，无法写入行");
    }

    ++impl_->cur_row_num;
    ++impl_->total_data_rows;

    const std::string row_num_str = std::to_string(impl_->cur_row_num);
    impl_->raw_chunk_buf += "<row r=\"";
    impl_->raw_chunk_buf += row_num_str;
    impl_->raw_chunk_buf += "\">";

    const size_t n_cols = std::max(impl_->cur_columns.size(), row.size());
    for (size_t c = 0; c < n_cols; ++c) {
        if (c >= row.size() || row[c].is_null) {
            continue; // 稀疏省略 NULL 单元格
        }

        const CellValue& cell = row[c];
        const ColumnSchema* col_schema =
            (c < impl_->cur_columns.size()) ? &impl_->cur_columns[c] : nullptr;
        const LogicalCategory cat = col_schema ? col_schema->category : LogicalCategory::Text;
        const bool force_text = (col_schema && col_schema->is_code_like) ||
                                CsvSniffer::is_protected_code_value(cell.text);

        const std::string ref = col_index_to_letters(static_cast<uint32_t>(c)) + row_num_str;

        if (force_text || cat == LogicalCategory::Text || cat == LogicalCategory::Blob ||
            cat == LogicalCategory::Other) {
            // 强制以文本 inlineStr + @ 格式写入，严防 Excel 将 18 位编码转成科学计数法或丢弃前导零
            append_inline_str_cell(impl_->raw_chunk_buf, ref, cell.text, 2);
            continue;
        }

        if (cat == LogicalCategory::Boolean) {
            const bool is_true = (cell.text == "true" || cell.text == "TRUE" || cell.text == "1");
            const bool is_false = (cell.text == "false" || cell.text == "FALSE" || cell.text == "0");
            if (is_true || is_false) {
                impl_->raw_chunk_buf += "<c r=\"" + ref + "\" t=\"b\"><v>" +
                                        (is_true ? "1" : "0") + "</v></c>";
            } else {
                append_inline_str_cell(impl_->raw_chunk_buf, ref, cell.text, 2);
            }
            continue;
        }

        if (cat == LogicalCategory::Date) {
            int32_t days = 0;
            if (parse_iso_date(cell.text, days)) {
                double serial = unix_days_to_excel_serial_1900(days);
                if (serial <= 0.0) {
                    // 1900-01-01 之前的历史日期不支持 Excel 1900 序列号，改写为文本单元格避免负数序列号损坏
                    append_inline_str_cell(impl_->raw_chunk_buf, ref, cell.text, 2);
                } else {
                    char num_buf[32];
                    std::snprintf(num_buf, sizeof(num_buf), "%.0f", serial);
                    impl_->raw_chunk_buf += "<c r=\"" + ref + "\" s=\"3\"><v>" + num_buf + "</v></c>";
                }
            } else {
                append_inline_str_cell(impl_->raw_chunk_buf, ref, cell.text, 2);
            }
            continue;
        }

        if (cat == LogicalCategory::Timestamp) {
            int64_t us = 0;
            if (parse_iso_timestamp(cell.text, us)) {
                double serial = unix_micros_to_excel_serial_1900(us);
                if (serial < 1.0) {
                    // 1900-01-01 00:00:00 之前的历史时间戳以 ISO 文本单元格保真输出
                    append_inline_str_cell(impl_->raw_chunk_buf, ref, cell.text, 2);
                } else {
                    char num_buf[48];
                    std::snprintf(num_buf, sizeof(num_buf), "%.10f", serial);
                    impl_->raw_chunk_buf += "<c r=\"" + ref + "\" s=\"4\"><v>" + num_buf + "</v></c>";
                }
            } else {
                append_inline_str_cell(impl_->raw_chunk_buf, ref, cell.text, 2);
            }
            continue;
        }

        // 数值类型（Integer / Decimal / Float）：超过 15 位有效数字一律写为文本单元格以防 Excel 双精度截断
        if (is_valid_number_literal(cell.text) && count_numeric_digits(cell.text) < 15) {
            impl_->raw_chunk_buf += "<c r=\"" + ref + "\"><v>" + cell.text + "</v></c>";
        } else {
            append_inline_str_cell(impl_->raw_chunk_buf, ref, cell.text, 2);
        }
    }

    impl_->raw_chunk_buf += "</row>";

    if (impl_->raw_chunk_buf.size() >= 65536) {
        AURRY_TRY_VOID(impl_->flush_raw_chunk());
    }
    return Result<void>::ok();
}

Result<void> XlsxWriter::end_sheet() {
    if (!impl_->sheet_open) return Result<void>::ok();
    impl_->raw_chunk_buf += "</sheetData></worksheet>";
    AURRY_TRY_VOID(impl_->end_zip_entry());
    impl_->sheet_open = false;
    return Result<void>::ok();
}

Result<int64_t> XlsxWriter::finish() {
    if (impl_->aborted) {
        return Error::make(ErrorCode::Cancelled, "XlsxWriter 已中止");
    }
    if (impl_->finished) {
        return impl_->total_data_rows;
    }
    if (impl_->sheet_open) {
        AURRY_TRY_VOID(end_sheet());
    }
    if (impl_->sheet_names.empty()) {
        // 若用户未添加任何工作表，仍写入一个空工作表确保 .xlsx 合规
        AURRY_TRY_VOID(begin_sheet("Sheet1", {}, false));
        AURRY_TRY_VOID(end_sheet());
    }

    AURRY_TRY_VOID(impl_->write_ooxml_metadata_and_cd());
    impl_->out.close();
    impl_->finished = true;
    return impl_->total_data_rows;
}

void XlsxWriter::abort() {
    if (!impl_ || impl_->aborted) return;
    impl_->aborted = true;
    if (impl_->deflater.active) {
        deflateEnd(&impl_->deflater.zs);
        impl_->deflater.active = false;
    }
    if (impl_->out.is_open()) {
        impl_->out.close();
    }
    std::error_code ec;
    std::filesystem::remove(std::filesystem::path(impl_->output_path), ec);
}

void XlsxWriter::set_force_zip64(bool enabled) noexcept {
    if (impl_) {
        impl_->force_zip64 = enabled;
    }
}

} // namespace aurry
