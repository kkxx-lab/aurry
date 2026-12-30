#include "ingest/encoding_detector.hpp"

#include <iconv.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

namespace aurry {
namespace {

struct IconvGuard {
    iconv_t cd = reinterpret_cast<iconv_t>(-1);
    explicit IconvGuard(iconv_t handle) : cd(handle) {}
    ~IconvGuard() {
        if (cd != reinterpret_cast<iconv_t>(-1)) {
            iconv_close(cd);
        }
    }
    IconvGuard(const IconvGuard&) = delete;
    IconvGuard& operator=(const IconvGuard&) = delete;
    [[nodiscard]] bool valid() const noexcept { return cd != reinterpret_cast<iconv_t>(-1); }
};

[[nodiscard]] const char* iconv_charset_name(FileEncoding enc) noexcept {
    switch (enc) {
        case FileEncoding::Auto:
        case FileEncoding::Utf8:
        case FileEncoding::Utf8Bom:
            return "UTF-8";
        case FileEncoding::Gbk:
            // GB18030 是 GBK 的严格超集（所有 2 字节 GBK 码位编码完全一致，且兼容扩展汉字及 €）
            return "GB18030";
        case FileEncoding::Gb18030:
            return "GB18030";
        case FileEncoding::Utf16Le:
            return "UTF-16LE";
        case FileEncoding::Utf16Be:
            return "UTF-16BE";
    }
    return "UTF-8";
}

[[nodiscard]] size_t detect_bom_length(std::span<const uint8_t> data, FileEncoding enc) noexcept {
    if ((enc == FileEncoding::Utf8Bom || enc == FileEncoding::Utf8 || enc == FileEncoding::Auto) &&
        data.size() >= 3 && data[0] == 0xEF && data[1] == 0xBB && data[2] == 0xBF) {
        return 3;
    }
    if (enc == FileEncoding::Utf16Le && data.size() >= 2 && data[0] == 0xFF && data[1] == 0xFE) {
        return 2;
    }
    if (enc == FileEncoding::Utf16Be && data.size() >= 2 && data[0] == 0xFE && data[1] == 0xFF) {
        return 2;
    }
    return 0;
}

// 跳过一个 UTF-8 字符（用于 EILSEQ 容错步进）
[[nodiscard]] size_t utf8_char_width(uint8_t lead) noexcept {
    if (lead < 0x80u) return 1;
    if ((lead & 0xE0u) == 0xC0u) return 2;
    if ((lead & 0xF0u) == 0xE0u) return 3;
    if ((lead & 0xF8u) == 0xF0u) return 4;
    return 1;
}

} // namespace

bool EncodingDetector::is_valid_utf8(std::span<const uint8_t> data, bool is_truncated) noexcept {
    const size_t n = data.size();
    size_t i = 0;
    while (i < n) {
        const uint8_t b0 = data[i];
        if (b0 <= 0x7Fu) {
            ++i;
            continue;
        }
        if (b0 >= 0xC2u && b0 <= 0xDFu) {
            if (i + 1 >= n) return is_truncated;
            const uint8_t b1 = data[i + 1];
            if (b1 < 0x80u || b1 > 0xBFu) return false;
            i += 2;
        } else if (b0 == 0xE0u) {
            if (i + 2 >= n) return is_truncated && (i + 1 >= n || (data[i + 1] >= 0xA0u && data[i + 1] <= 0xBFu));
            const uint8_t b1 = data[i + 1];
            const uint8_t b2 = data[i + 2];
            if (b1 < 0xA0u || b1 > 0xBFu || b2 < 0x80u || b2 > 0xBFu) return false;
            i += 3;
        } else if ((b0 >= 0xE1u && b0 <= 0xECu) || (b0 >= 0xEEu && b0 <= 0xEFu)) {
            if (i + 2 >= n) return is_truncated && (i + 1 >= n || (data[i + 1] >= 0x80u && data[i + 1] <= 0xBFu));
            const uint8_t b1 = data[i + 1];
            const uint8_t b2 = data[i + 2];
            if (b1 < 0x80u || b1 > 0xBFu || b2 < 0x80u || b2 > 0xBFu) return false;
            i += 3;
        } else if (b0 == 0xEDu) {
            if (i + 2 >= n) return is_truncated && (i + 1 >= n || (data[i + 1] >= 0x80u && data[i + 1] <= 0x9Fu));
            const uint8_t b1 = data[i + 1];
            const uint8_t b2 = data[i + 2];
            if (b1 < 0x80u || b1 > 0x9Fu || b2 < 0x80u || b2 > 0xBFu) return false;
            i += 3;
        } else if (b0 == 0xF0u) {
            if (i + 3 >= n) return is_truncated;
            const uint8_t b1 = data[i + 1];
            const uint8_t b2 = data[i + 2];
            const uint8_t b3 = data[i + 3];
            if (b1 < 0x90u || b1 > 0xBFu || b2 < 0x80u || b2 > 0xBFu || b3 < 0x80u || b3 > 0xBFu) return false;
            i += 4;
        } else if (b0 >= 0xF1u && b0 <= 0xF3u) {
            if (i + 3 >= n) return is_truncated;
            const uint8_t b1 = data[i + 1];
            const uint8_t b2 = data[i + 2];
            const uint8_t b3 = data[i + 3];
            if (b1 < 0x80u || b1 > 0xBFu || b2 < 0x80u || b2 > 0xBFu || b3 < 0x80u || b3 > 0xBFu) return false;
            i += 4;
        } else if (b0 == 0xF4u) {
            if (i + 3 >= n) return is_truncated;
            const uint8_t b1 = data[i + 1];
            const uint8_t b2 = data[i + 2];
            const uint8_t b3 = data[i + 3];
            if (b1 < 0x80u || b1 > 0x8Fu || b2 < 0x80u || b2 > 0xBFu || b3 < 0x80u || b3 > 0xBFu) return false;
            i += 4;
        } else {
            return false;
        }
    }
    return true;
}

EncodingDetectionResult EncodingDetector::detect_from_bytes(
    std::span<const uint8_t> data, bool is_truncated) noexcept {
    EncodingDetectionResult res;
    if (data.empty()) {
        return res;
    }

    // 1. 优先检测 BOM
    if (data.size() >= 3 && data[0] == 0xEF && data[1] == 0xBB && data[2] == 0xBF) {
        res.encoding = FileEncoding::Utf8Bom;
        res.bom_bytes = 3;
        auto body = data.subspan(3);
        for (uint8_t b : body) {
            if (b >= 0x80u) {
                res.has_non_ascii = true;
                break;
            }
        }
        res.valid_utf8 = is_valid_utf8(body, is_truncated);
        return res;
    }
    if (data.size() >= 2 && data[0] == 0xFF && data[1] == 0xFE) {
        res.encoding = FileEncoding::Utf16Le;
        res.bom_bytes = 2;
        res.has_non_ascii = true;
        res.valid_utf8 = false;
        return res;
    }
    if (data.size() >= 2 && data[0] == 0xFE && data[1] == 0xFF) {
        res.encoding = FileEncoding::Utf16Be;
        res.bom_bytes = 2;
        res.has_non_ascii = true;
        res.valid_utf8 = false;
        return res;
    }

    // 2. 无 BOM UTF-16 启发式检测（统计偶/奇位 NUL 字节分布）
    if (data.size() >= 4) {
        size_t even_nuls = 0;
        size_t odd_nuls = 0;
        const size_t pairs = std::min<size_t>(data.size() / 2, 4096);
        for (size_t i = 0; i < pairs; ++i) {
            if (data[2 * i] == 0x00u) ++even_nuls;
            if (data[2 * i + 1] == 0x00u) ++odd_nuls;
        }
        if (odd_nuls * 4 >= pairs && even_nuls * 20 < pairs) {
            res.encoding = FileEncoding::Utf16Le;
            res.has_non_ascii = true;
            res.valid_utf8 = false;
            return res;
        }
        if (even_nuls * 4 >= pairs && odd_nuls * 20 < pairs) {
            res.encoding = FileEncoding::Utf16Be;
            res.has_non_ascii = true;
            res.valid_utf8 = false;
            return res;
        }
    }

    // 检查是否包含非 ASCII 字节
    for (uint8_t b : data) {
        if (b >= 0x80u) {
            res.has_non_ascii = true;
            break;
        }
    }
    if (!res.has_non_ascii) {
        res.encoding = FileEncoding::Utf8;
        res.valid_utf8 = true;
        return res;
    }

    // 3. 严格 UTF-8 合法性验证
    if (is_valid_utf8(data, is_truncated)) {
        res.encoding = FileEncoding::Utf8;
        res.valid_utf8 = true;
        return res;
    }
    res.valid_utf8 = false;

    // 4. GB18030 / GBK 结构化字节序列评分
    size_t gb_2byte_valid = 0;
    size_t gb_4byte_valid = 0;
    size_t gb_invalid = 0;
    const size_t n = data.size();
    for (size_t i = 0; i < n;) {
        const uint8_t b0 = data[i];
        if (b0 <= 0x7Fu) {
            ++i;
            continue;
        }
        if (b0 >= 0x81u && b0 <= 0xFEu) {
            if (i + 1 >= n) {
                if (!is_truncated) ++gb_invalid;
                break;
            }
            const uint8_t b1 = data[i + 1];
            // GBK / GB18030 双字节序列：第二字节 0x40..0x7E 或 0x80..0xFE
            if ((b1 >= 0x40u && b1 <= 0x7Eu) || (b1 >= 0x80u && b1 <= 0xFEu)) {
                ++gb_2byte_valid;
                i += 2;
                continue;
            }
            // GB18030 四字节序列：[0x81..0xFE][0x30..0x39][0x81..0xFE][0x30..0x39]
            if (b1 >= 0x30u && b1 <= 0x39u) {
                if (i + 3 >= n) {
                    if (!is_truncated) ++gb_invalid;
                    break;
                }
                const uint8_t b2 = data[i + 2];
                const uint8_t b3 = data[i + 3];
                if (b2 >= 0x81u && b2 <= 0xFEu && b3 >= 0x30u && b3 <= 0x39u) {
                    ++gb_4byte_valid;
                    i += 4;
                    continue;
                }
            }
            ++gb_invalid;
            ++i;
        } else {
            ++gb_invalid;
            ++i;
        }
    }

    if (gb_4byte_valid > 0) {
        res.encoding = FileEncoding::Gb18030;
    } else if (gb_2byte_valid > 0 && gb_invalid * 10 <= gb_2byte_valid) {
        // 标准中文 GBK/GB18030 文件（含纯 2 字节简体中文）
        res.encoding = FileEncoding::Gb18030;
    } else if (gb_2byte_valid > gb_invalid) {
        res.encoding = FileEncoding::Gbk;
    } else {
        // 兜底为 GB18030（兼容中文 Windows 导出文件）
        res.encoding = FileEncoding::Gb18030;
    }
    return res;
}

Result<EncodingDetectionResult> EncodingDetector::detect_from_file(
    std::string_view path, size_t max_probe_bytes) {
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path fpath(path);
    if (!fs::exists(fpath, ec) || ec) {
        return Error::make(ErrorCode::NotFound, "文件不存在，无法检测编码", std::string(path));
    }
    const auto file_size = fs::file_size(fpath, ec);
    if (ec) {
        return Error::make(ErrorCode::IoError, "无法读取文件大小", ec.message());
    }
    std::ifstream in(fpath, std::ios::binary);
    if (!in) {
        return Error::make(ErrorCode::IoError, "无法以只读方式打开文件", std::string(path));
    }
    const size_t to_read = static_cast<size_t>(std::min<uintmax_t>(file_size, max_probe_bytes));
    std::vector<uint8_t> buf(to_read);
    if (to_read > 0) {
        in.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(to_read));
        const auto got = static_cast<size_t>(in.gcount());
        buf.resize(got);
    }
    const bool truncated = file_size > buf.size();
    return detect_from_bytes(buf, truncated);
}

Result<std::string> EncodingDetector::transcode_to_utf8_string(
    std::span<const uint8_t> data, FileEncoding src_encoding,
    bool strip_bom, bool allow_truncated_tail) {
    if (src_encoding == FileEncoding::Auto) {
        src_encoding = detect_from_bytes(data, allow_truncated_tail).encoding;
    }

    size_t offset = strip_bom ? detect_bom_length(data, src_encoding) : 0;
    auto body = data.subspan(offset);

    if (src_encoding == FileEncoding::Utf8 || src_encoding == FileEncoding::Utf8Bom) {
        return std::string(reinterpret_cast<const char*>(body.data()), body.size());
    }

    const char* from_enc = iconv_charset_name(src_encoding);
    IconvGuard guard(iconv_open("UTF-8", from_enc));
    if (!guard.valid()) {
        return Error::make(ErrorCode::EncodingError, "系统 iconv 不支持该源字符编码", from_enc);
    }

    // 拷贝一份可写指针视图（iconv 仅读取输入缓冲区，POSIX 签名要求 char**）
    // 关键规避：macOS 14 Sonoma Citrus libiconv 在触发 E2BIG 时可能丢失少量字节，
    // 因此每次最多向 iconv 投喂 64KiB 输入到 256KiB+256 输出缓冲区，保证数学上绝不触发 E2BIG！
    constexpr size_t kStepIn = 64 * 1024;
    std::vector<char> in_copy(body.size());
    if (!body.empty()) {
        std::memcpy(in_copy.data(), body.data(), body.size());
    }

    std::string out;
    out.reserve(body.size() * 2 + 16);
    std::vector<char> chunk(kStepIn * 4 + 256);

    size_t pos = 0;
    const size_t total = in_copy.size();
    while (pos < total) {
        const size_t slice_len = std::min<size_t>(kStepIn, total - pos);
        const bool is_last_slice = (pos + slice_len == total);
        char* in_ptr = in_copy.data() + pos;
        size_t in_left = slice_len;

        while (in_left > 0) {
            char* out_ptr = chunk.data();
            size_t out_left = chunk.size();
            errno = 0;
            size_t rc = iconv(guard.cd, &in_ptr, &in_left, &out_ptr, &out_left);
            const int saved_errno = errno;
            const size_t produced = chunk.size() - out_left;
            if (produced > 0) {
                out.append(chunk.data(), produced);
            }
            if (rc == static_cast<size_t>(-1)) {
                if (saved_errno == E2BIG) {
                    continue;
                }
                if (saved_errno == EINVAL) {
                    if (!is_last_slice && in_left <= 16) {
                        // 跨片残缺多字节，留到下一片开头继续转换
                        break;
                    }
                    if (allow_truncated_tail) {
                        pos = total;
                        in_left = 0;
                        break;
                    }
                    out += "\xEF\xBF\xBD";
                    pos = total;
                    in_left = 0;
                    break;
                }
                if (saved_errno == EILSEQ) {
                    // 跳过单字节（UTF-16 跳过 2 字节）并写入替换符 U+FFFD，防止单个脏字节导致整个文件失败
                    out += "\xEF\xBF\xBD";
                    const size_t step = (src_encoding == FileEncoding::Utf16Le ||
                                         src_encoding == FileEncoding::Utf16Be)
                                            ? std::min<size_t>(2, in_left)
                                            : 1;
                    in_ptr += step;
                    in_left -= step;
                    continue;
                }
                return Error::make(ErrorCode::EncodingError, "字符编码转换失败",
                                   std::strerror(saved_errno));
            }
        }
        const size_t consumed = static_cast<size_t>(in_ptr - (in_copy.data() + pos));
        if (consumed == 0) break;
        pos += consumed;
    }

    // 刷出 iconv 内部状态
    {
        char* out_ptr = chunk.data();
        size_t out_left = chunk.size();
        iconv(guard.cd, nullptr, nullptr, &out_ptr, &out_left);
        const size_t produced = chunk.size() - out_left;
        if (produced > 0) {
            out.append(chunk.data(), produced);
        }
    }

    return out;
}

Result<int64_t> EncodingDetector::transcode_file_to_utf8(
    std::string_view src_path, std::string_view dst_path, FileEncoding src_encoding,
    ProgressCallback on_progress) {
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path spath(src_path);
    fs::path dpath(dst_path);

    if (!fs::exists(spath, ec) || ec) {
        return Error::make(ErrorCode::NotFound, "源文件不存在", std::string(src_path));
    }
    const uint64_t total_bytes = fs::file_size(spath, ec);
    if (ec) {
        return Error::make(ErrorCode::IoError, "无法获取源文件大小", ec.message());
    }

    if (src_encoding == FileEncoding::Auto) {
        AURRY_TRY(det, detect_from_file(src_path));
        src_encoding = det.encoding;
    }

    std::ifstream in(spath, std::ios::binary);
    if (!in) {
        return Error::make(ErrorCode::IoError, "无法以只读方式打开源文件", std::string(src_path));
    }
    std::ofstream out(dpath, std::ios::binary | std::ios::trunc);
    if (!out) {
        return Error::make(ErrorCode::IoError, "无法创建临时 UTF-8 转码文件", std::string(dst_path));
    }

    // 源已是 UTF-8 / UTF-8-BOM：流式 256KB 复制并自动剥离 BOM
    if (src_encoding == FileEncoding::Utf8 || src_encoding == FileEncoding::Utf8Bom) {
        std::vector<char> buf(kStreamChunkBytes);
        bool first_chunk = true;
        uint64_t bytes_read = 0;
        int64_t bytes_written = 0;

        while (in) {
            in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
            const auto got = static_cast<size_t>(in.gcount());
            if (got == 0) break;
            bytes_read += got;

            size_t start = 0;
            if (first_chunk) {
                first_chunk = false;
                if (got >= 3 && static_cast<uint8_t>(buf[0]) == 0xEF &&
                    static_cast<uint8_t>(buf[1]) == 0xBB && static_cast<uint8_t>(buf[2]) == 0xBF) {
                    start = 3;
                }
            }
            if (got > start) {
                out.write(buf.data() + start, static_cast<std::streamsize>(got - start));
                if (!out) {
                    out.close();
                    fs::remove(dpath, ec);
                    return Error::make(ErrorCode::IoError, "写入临时转码文件失败", std::string(dst_path));
                }
                bytes_written += static_cast<int64_t>(got - start);
            }
            if (on_progress && total_bytes > 0) {
                double p = std::min(1.0, static_cast<double>(bytes_read) / static_cast<double>(total_bytes));
                if (!on_progress(p, "正在流式准备 UTF-8 数据...")) {
                    out.close();
                    fs::remove(dpath, ec);
                    return Error::make(ErrorCode::Cancelled, "用户已取消文件转码");
                }
            }
        }
        out.flush();
        return bytes_written;
    }

    // 非 UTF-8 源编码：256KB 分块 iconv 流式转码（跨块残留字节无缝拼接）
    const char* from_enc = iconv_charset_name(src_encoding);
    IconvGuard guard(iconv_open("UTF-8", from_enc));
    if (!guard.valid()) {
        out.close();
        fs::remove(dpath, ec);
        return Error::make(ErrorCode::EncodingError, "系统 iconv 不支持该源字符编码", from_enc);
    }

    // 输出缓冲区保证 >= 4 * (256KiB + 16) + 256，规避 macOS 14 Citrus libiconv E2BIG 丢字节缺陷
    std::vector<char> in_buf(kStreamChunkBytes + 16);
    std::vector<char> out_buf(kStreamChunkBytes * 4 + 256);
    size_t carry = 0;
    bool first_chunk = true;
    uint64_t bytes_read = 0;
    int64_t bytes_written = 0;

    while (true) {
        in.read(in_buf.data() + carry, static_cast<std::streamsize>(kStreamChunkBytes));
        const auto got = static_cast<size_t>(in.gcount());
        const bool eof = (got == 0);
        bytes_read += got;

        size_t total_in = carry + got;
        if (total_in == 0) break;

        char* in_ptr = in_buf.data();
        size_t in_left = total_in;

        if (first_chunk) {
            first_chunk = false;
            const auto span_u8 = std::span<const uint8_t>(
                reinterpret_cast<const uint8_t*>(in_ptr), in_left);
            const size_t bom_len = detect_bom_length(span_u8, src_encoding);
            in_ptr += bom_len;
            in_left -= bom_len;
        }

        carry = 0;
        while (in_left > 0) {
            char* out_ptr = out_buf.data();
            size_t out_left = out_buf.size();
            errno = 0;
            size_t rc = iconv(guard.cd, &in_ptr, &in_left, &out_ptr, &out_left);
            const int saved_errno = errno;
            const size_t produced = out_buf.size() - out_left;
            if (produced > 0) {
                out.write(out_buf.data(), static_cast<std::streamsize>(produced));
                if (!out) {
                    out.close();
                    fs::remove(dpath, ec);
                    return Error::make(ErrorCode::IoError, "写入临时转码文件失败", std::string(dst_path));
                }
                bytes_written += static_cast<int64_t>(produced);
            }
            if (rc == static_cast<size_t>(-1)) {
                if (saved_errno == E2BIG) {
                    continue;
                }
                if (saved_errno == EINVAL) {
                    if (!eof && in_left <= 16) {
                        // 跨块多字节残片：移至缓冲区首部，与下一块拼接
                        std::memmove(in_buf.data(), in_ptr, in_left);
                        carry = in_left;
                        break;
                    }
                    // EOF 处仍残缺的尾部字节：写入替换符并结束
                    const char repl[] = "\xEF\xBF\xBD";
                    out.write(repl, 3);
                    bytes_written += 3;
                    break;
                }
                if (saved_errno == EILSEQ) {
                    const char repl[] = "\xEF\xBF\xBD";
                    out.write(repl, 3);
                    bytes_written += 3;
                    const size_t step = (src_encoding == FileEncoding::Utf16Le ||
                                         src_encoding == FileEncoding::Utf16Be)
                                            ? std::min<size_t>(2, in_left)
                                            : 1;
                    in_ptr += step;
                    in_left -= step;
                    continue;
                }
                out.close();
                fs::remove(dpath, ec);
                return Error::make(ErrorCode::EncodingError, "流式字符转码失败",
                                   std::strerror(saved_errno));
            }
        }

        if (on_progress && total_bytes > 0) {
            double p = std::min(1.0, static_cast<double>(bytes_read) / static_cast<double>(total_bytes));
            if (!on_progress(p, "正在流式转码为 UTF-8...")) {
                out.close();
                fs::remove(dpath, ec);
                return Error::make(ErrorCode::Cancelled, "用户已取消文件转码");
            }
        }

        if (eof) break;
    }

    // 刷出 iconv 尾状态
    {
        char* out_ptr = out_buf.data();
        size_t out_left = out_buf.size();
        iconv(guard.cd, nullptr, nullptr, &out_ptr, &out_left);
        const size_t produced = out_buf.size() - out_left;
        if (produced > 0) {
            out.write(out_buf.data(), static_cast<std::streamsize>(produced));
            bytes_written += static_cast<int64_t>(produced);
        }
    }

    out.flush();
    if (!out) {
        out.close();
        fs::remove(dpath, ec);
        return Error::make(ErrorCode::IoError, "刷新临时转码文件失败", std::string(dst_path));
    }
    return bytes_written;
}

Result<std::string> EncodingDetector::transcode_from_utf8(
    std::string_view utf8_text, FileEncoding target_encoding, bool include_bom) {
    std::string out;
    if (target_encoding == FileEncoding::Utf8Bom ||
        (target_encoding == FileEncoding::Utf8 && include_bom)) {
        out += "\xEF\xBB\xBF";
        out.append(utf8_text);
        return out;
    }
    if (target_encoding == FileEncoding::Utf8 || target_encoding == FileEncoding::Auto) {
        return std::string(utf8_text);
    }

    if (include_bom) {
        if (target_encoding == FileEncoding::Utf16Le) {
            out.push_back(static_cast<char>(0xFF));
            out.push_back(static_cast<char>(0xFE));
        } else if (target_encoding == FileEncoding::Utf16Be) {
            out.push_back(static_cast<char>(0xFE));
            out.push_back(static_cast<char>(0xFF));
        }
    }

    const char* to_enc = iconv_charset_name(target_encoding);
    IconvGuard guard(iconv_open(to_enc, "UTF-8"));
    if (!guard.valid()) {
        return Error::make(ErrorCode::EncodingError, "系统 iconv 不支持目标字符编码", to_enc);
    }

    // 每次投喂 <=64KiB 到 256KiB+256 输出缓冲区，规避 macOS 14 Citrus libiconv E2BIG 丢字节缺陷
    constexpr size_t kStepIn = 64 * 1024;
    std::vector<char> in_copy(utf8_text.begin(), utf8_text.end());
    std::vector<char> chunk(kStepIn * 4 + 256);

    size_t pos = 0;
    const size_t total = in_copy.size();
    while (pos < total) {
        const size_t slice_len = std::min<size_t>(kStepIn, total - pos);
        const bool is_last_slice = (pos + slice_len == total);
        char* in_ptr = in_copy.data() + pos;
        size_t in_left = slice_len;

        while (in_left > 0) {
            char* out_ptr = chunk.data();
            size_t out_left = chunk.size();
            errno = 0;
            size_t rc = iconv(guard.cd, &in_ptr, &in_left, &out_ptr, &out_left);
            const int saved_errno = errno;
            const size_t produced = chunk.size() - out_left;
            if (produced > 0) {
                out.append(chunk.data(), produced);
            }
            if (rc == static_cast<size_t>(-1)) {
                if (saved_errno == E2BIG) {
                    continue;
                }
                if (saved_errno == EINVAL && !is_last_slice && in_left <= 16) {
                    break;
                }
                if (saved_errno == EILSEQ || saved_errno == EINVAL) {
                    // 目标编码无法表示该字符时，替换为 '?' 并跳过完整 UTF-8 字符
                    if (target_encoding == FileEncoding::Utf16Le) {
                        out.push_back('?');
                        out.push_back('\0');
                    } else if (target_encoding == FileEncoding::Utf16Be) {
                        out.push_back('\0');
                        out.push_back('?');
                    } else {
                        out.push_back('?');
                    }
                    const size_t step = std::min<size_t>(
                        utf8_char_width(static_cast<uint8_t>(*in_ptr)), in_left);
                    in_ptr += step;
                    in_left -= step;
                    continue;
                }
                return Error::make(ErrorCode::EncodingError, "UTF-8 转码目标编码失败",
                                   std::strerror(saved_errno));
            }
        }
        const size_t consumed = static_cast<size_t>(in_ptr - (in_copy.data() + pos));
        if (consumed == 0) break;
        pos += consumed;
    }

    {
        char* out_ptr = chunk.data();
        size_t out_left = chunk.size();
        iconv(guard.cd, nullptr, nullptr, &out_ptr, &out_left);
        const size_t produced = chunk.size() - out_left;
        if (produced > 0) {
            out.append(chunk.data(), produced);
        }
    }

    return out;
}

Result<int64_t> EncodingDetector::transcode_utf8_file_to_encoding(
    std::string_view utf8_src_path, std::string_view dst_path, FileEncoding target_encoding,
    bool prepend_bom, ProgressCallback on_progress, bool count_records) {
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path spath(utf8_src_path);
    fs::path dpath(dst_path);

    if (!fs::exists(spath, ec) || ec) {
        return Error::make(ErrorCode::NotFound, "待转码的中间文件不存在", std::string(utf8_src_path));
    }
    const uint64_t total_bytes = fs::file_size(spath, ec);

    std::ifstream in(spath, std::ios::binary);
    if (!in) {
        return Error::make(ErrorCode::IoError, "无法读取中间 UTF-8 文件", std::string(utf8_src_path));
    }
    std::ofstream out(dpath, std::ios::binary | std::ios::trunc);
    if (!out) {
        return Error::make(ErrorCode::IoError, "无法创建导出目标文件", std::string(dst_path));
    }

    // 写入可选 BOM
    if (prepend_bom || target_encoding == FileEncoding::Utf8Bom) {
        if (target_encoding == FileEncoding::Utf8 || target_encoding == FileEncoding::Utf8Bom ||
            target_encoding == FileEncoding::Auto) {
            const char bom[3] = {'\xEF', '\xBB', '\xBF'};
            out.write(bom, 3);
        } else if (target_encoding == FileEncoding::Utf16Le) {
            const char bom[2] = {'\xFF', '\xFE'};
            out.write(bom, 2);
        } else if (target_encoding == FileEncoding::Utf16Be) {
            const char bom[2] = {'\xFE', '\xFF'};
            out.write(bom, 2);
        }
    }

    // 在流式读取过程中同步统计 CSV 逻辑记录数（识别引号内换行）
    bool in_quotes = false;
    bool line_has_content = false;
    int64_t record_count = 0;
    auto count_csv_records = [&](const char* data, size_t len) {
        for (size_t i = 0; i < len; ++i) {
            const char c = data[i];
            if (c == '"') {
                in_quotes = !in_quotes;
                line_has_content = true;
            } else if (c == '\n' && !in_quotes) {
                if (line_has_content) {
                    ++record_count;
                    line_has_content = false;
                }
            } else if (c != '\r') {
                line_has_content = true;
            }
        }
    };

    if (target_encoding == FileEncoding::Utf8 || target_encoding == FileEncoding::Utf8Bom ||
        target_encoding == FileEncoding::Auto) {
        std::vector<char> buf(kStreamChunkBytes);
        uint64_t bytes_read = 0;
        while (in) {
            in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
            const auto got = static_cast<size_t>(in.gcount());
            if (got == 0) break;
            bytes_read += got;
            if (count_records) {
                count_csv_records(buf.data(), got);
            }
            out.write(buf.data(), static_cast<std::streamsize>(got));
            if (!out) {
                out.close();
                fs::remove(dpath, ec);
                return Error::make(ErrorCode::IoError, "写入导出文件失败", std::string(dst_path));
            }
            if (on_progress && total_bytes > 0) {
                double p = std::min(1.0, static_cast<double>(bytes_read) / static_cast<double>(total_bytes));
                if (!on_progress(p, "正在流式写入 CSV 文件...")) {
                    out.close();
                    fs::remove(dpath, ec);
                    return Error::make(ErrorCode::Cancelled, "用户已取消导出");
                }
            }
        }
        if (count_records && line_has_content) ++record_count;
        out.flush();
        return record_count;
    }

    // 流式 iconv 转码 UTF-8 -> GB18030 / GBK / UTF-16
    const char* to_enc = iconv_charset_name(target_encoding);
    IconvGuard guard(iconv_open(to_enc, "UTF-8"));
    if (!guard.valid()) {
        out.close();
        fs::remove(dpath, ec);
        return Error::make(ErrorCode::EncodingError, "系统 iconv 不支持目标导出编码", to_enc);
    }

    std::vector<char> in_buf(kStreamChunkBytes + 16);
    std::vector<char> out_buf(kStreamChunkBytes * 4 + 256);
    size_t carry = 0;
    uint64_t bytes_read = 0;

    while (true) {
        in.read(in_buf.data() + carry, static_cast<std::streamsize>(kStreamChunkBytes));
        const auto got = static_cast<size_t>(in.gcount());
        const bool eof = (got == 0);
        bytes_read += got;
        if (count_records && got > 0) {
            count_csv_records(in_buf.data() + carry, got);
        }

        size_t total_in = carry + got;
        if (total_in == 0) break;

        char* in_ptr = in_buf.data();
        size_t in_left = total_in;
        carry = 0;

        while (in_left > 0) {
            char* out_ptr = out_buf.data();
            size_t out_left = out_buf.size();
            errno = 0;
            size_t rc = iconv(guard.cd, &in_ptr, &in_left, &out_ptr, &out_left);
            const int saved_errno = errno;
            const size_t produced = out_buf.size() - out_left;
            if (produced > 0) {
                out.write(out_buf.data(), static_cast<std::streamsize>(produced));
                if (!out) {
                    out.close();
                    fs::remove(dpath, ec);
                    return Error::make(ErrorCode::IoError, "写入导出文件失败", std::string(dst_path));
                }
            }
            if (rc == static_cast<size_t>(-1)) {
                if (saved_errno == E2BIG) {
                    continue;
                }
                if (saved_errno == EINVAL && !eof && in_left <= 16) {
                    std::memmove(in_buf.data(), in_ptr, in_left);
                    carry = in_left;
                    break;
                }
                if (saved_errno == EILSEQ || saved_errno == EINVAL) {
                    if (target_encoding == FileEncoding::Utf16Le) {
                        const char q[2] = {'?', '\0'};
                        out.write(q, 2);
                    } else if (target_encoding == FileEncoding::Utf16Be) {
                        const char q[2] = {'\0', '?'};
                        out.write(q, 2);
                    } else {
                        const char q = '?';
                        out.write(&q, 1);
                    }
                    const size_t step = std::min<size_t>(
                        utf8_char_width(static_cast<uint8_t>(*in_ptr)), in_left);
                    in_ptr += step;
                    in_left -= step;
                    continue;
                }
                out.close();
                fs::remove(dpath, ec);
                return Error::make(ErrorCode::EncodingError, "流式导出转码失败",
                                   std::strerror(saved_errno));
            }
        }

        if (on_progress && total_bytes > 0) {
            double p = std::min(1.0, static_cast<double>(bytes_read) / static_cast<double>(total_bytes));
            if (!on_progress(p, "正在流式转码并导出 CSV 文件...")) {
                out.close();
                fs::remove(dpath, ec);
                return Error::make(ErrorCode::Cancelled, "用户已取消导出");
            }
        }
        if (eof) break;
    }

    {
        char* out_ptr = out_buf.data();
        size_t out_left = out_buf.size();
        iconv(guard.cd, nullptr, nullptr, &out_ptr, &out_left);
        const size_t produced = out_buf.size() - out_left;
        if (produced > 0) {
            out.write(out_buf.data(), static_cast<std::streamsize>(produced));
        }
    }

    if (count_records && line_has_content) ++record_count;
    out.flush();
    if (!out) {
        out.close();
        fs::remove(dpath, ec);
        return Error::make(ErrorCode::IoError, "刷新导出文件失败", std::string(dst_path));
    }
    return record_count;
}

} // namespace aurry
