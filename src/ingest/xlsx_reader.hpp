#pragma once

#include "core/ingest_types.hpp"
#include "core/interfaces.hpp"
#include "core/result.hpp"
#include "core/types.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace aurry {

struct XlsxPreviewResult {
    std::vector<XlsxSheetInfo> sheets;
    std::string selected_sheet;
    std::vector<ColumnSchema> columns;
    std::vector<std::string> protected_id_columns;
    std::vector<std::vector<CellValue>> sample_rows;
};

struct XlsxSchemaResult {
    std::string selected_sheet;
    std::vector<ColumnSchema> columns;
    std::vector<std::string> protected_id_columns;
};

struct XlsxTypeDrift {
    size_t column_index = 0;
    std::string column_name;
    std::string original_type;
    std::string widened_type; // "VARCHAR" 或更宽的 "DECIMAL(w,s)"
    int64_t first_row_number = -1;
    std::string sample_value;
};

// 100% 离线纯 C++26 + ZLIB::ZLIB 的 .xlsx (ZIP + OOXML) 读取器
// 严格只读源文件，支持 ZIP64、Store/Deflate、流式/溢写共享字符串、日期样式（1900/1904 历法）、稀疏坐标及 O(1) 内存流式写入 IRowAppender
class XlsxReader {
public:
    static constexpr size_t kDefaultSharedStringMemoryCapBytes = 32ULL * 1024 * 1024;

    ~XlsxReader();
    XlsxReader(XlsxReader&&) noexcept;
    XlsxReader& operator=(XlsxReader&&) noexcept;
    XlsxReader(const XlsxReader&) = delete;
    XlsxReader& operator=(const XlsxReader&) = delete;

    // 严格只读打开 .xlsx 文件并解析工作簿目录、流式共享字符串与样式表
    [[nodiscard]] static Result<XlsxReader> open(
        std::string_view path,
        size_t shared_strings_mem_cap_bytes = kDefaultSharedStringMemoryCapBytes);

    // 列出全部工作表
    [[nodiscard]] const std::vector<XlsxSheetInfo>& sheets() const noexcept;

    // 共享字符串表诊断信息（是否触发磁盘溢写、条目总数、溢写文件路径）
    [[nodiscard]] bool shared_strings_spilled() const noexcept;
    [[nodiscard]] size_t shared_string_count() const noexcept;
    [[nodiscard]] std::string shared_strings_spill_path() const;

    // 预览指定工作表（空 sheet_name 默认取首个工作表），支持 skip_rows、has_header 与长编码保护
    [[nodiscard]] Result<XlsxPreviewResult> preview_sheet(
        const XlsxImportOptions& opts = {}, int32_t max_sample_rows = 100) const;

    // 采样推断指定工作表的最终导入列模式（最多扫描 max_sniff_rows 行）
    [[nodiscard]] Result<XlsxSchemaResult> infer_sheet_schema(
        const XlsxImportOptions& opts = {}, int32_t max_sniff_rows = 2000) const;

    // 将整个工作表以 O(1) 内存流式解压并写入 IRowAppender（支持进度回调、取消与样本外类型漂移检测）
    [[nodiscard]] Result<int64_t> stream_sheet_to_appender(
        const XlsxImportOptions& opts,
        const std::vector<ColumnSchema>& schema,
        IRowAppender& appender,
        ProgressCallback on_progress = nullptr,
        std::vector<XlsxTypeDrift>* out_drifts = nullptr) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    explicit XlsxReader(std::unique_ptr<Impl> impl);
};

} // namespace aurry
