#pragma once

#include "core/ingest_types.hpp"
#include "core/result.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace aurry {

struct EncodingDetectionResult {
    FileEncoding encoding = FileEncoding::Utf8;
    size_t bom_bytes = 0;
    bool has_non_ascii = false;
    bool valid_utf8 = true;
};

class EncodingDetector {
public:
    static constexpr size_t kDefaultProbeBytes = 65536;
    static constexpr size_t kStreamChunkBytes = 256 * 1024; // 256 KiB O(1) 内存流式块

    // 从内存字节片检测编码（is_truncated=true 表示来自大文件头部采样，忽略尾部残缺多字节）
    [[nodiscard]] static EncodingDetectionResult detect_from_bytes(
        std::span<const uint8_t> data, bool is_truncated = false) noexcept;

    // 严格只读打开文件并检测编码
    [[nodiscard]] static Result<EncodingDetectionResult> detect_from_file(
        std::string_view path, size_t max_probe_bytes = kDefaultProbeBytes);

    // 将内存字节转码为纯净 UTF-8 字符串（自动剥离 BOM；适合头部预览）
    [[nodiscard]] static Result<std::string> transcode_to_utf8_string(
        std::span<const uint8_t> data, FileEncoding src_encoding,
        bool strip_bom = true, bool allow_truncated_tail = false);

    // 流式 256KB 分块转码任意大小文件至目标 UTF-8 文件（源文件严格只读，O(1) 内存，跨块边界无损）
    [[nodiscard]] static Result<int64_t> transcode_file_to_utf8(
        std::string_view src_path, std::string_view dst_path, FileEncoding src_encoding,
        ProgressCallback on_progress = nullptr);

    // 将 UTF-8 字符串转码为目标编码（如 GB18030 / GBK / UTF-16LE / UTF-8-BOM）
    [[nodiscard]] static Result<std::string> transcode_from_utf8(
        std::string_view utf8_text, FileEncoding target_encoding, bool include_bom = false);

    // 流式将 UTF-8 源文件转码为目标编码文件（如 GB18030/GBK 导出，按需启用行计数避免多余字节扫描）
    [[nodiscard]] static Result<int64_t> transcode_utf8_file_to_encoding(
        std::string_view utf8_src_path, std::string_view dst_path, FileEncoding target_encoding,
        bool prepend_bom = false, ProgressCallback on_progress = nullptr,
        bool count_records = false);

    // 严格校验是否为合法 UTF-8（is_truncated 允许末尾 1..3 字节不完整）
    [[nodiscard]] static bool is_valid_utf8(std::span<const uint8_t> data,
                                            bool is_truncated = false) noexcept;
};

} // namespace aurry
