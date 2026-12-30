#pragma once

#include "core/result.hpp"
#include "core/types.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace aurry {

// 100% 离线纯 C++26 + ZLIB::ZLIB 的 .xlsx 写入器
// 支持流式 O(1) 内存多工作表写入、CRC-32 + Raw DEFLATE 压缩、UTF-8 中文转义，
// 并强制将文本与长编码/前导零/高精度长数字写为 inlineStr 文本单元格（绝不被 Excel 科学计数法破坏）
class XlsxWriter {
public:
    explicit XlsxWriter(std::string output_path);
    ~XlsxWriter();

    XlsxWriter(XlsxWriter&&) noexcept;
    XlsxWriter& operator=(XlsxWriter&&) noexcept;
    XlsxWriter(const XlsxWriter&) = delete;
    XlsxWriter& operator=(const XlsxWriter&) = delete;

    // 开始写入一个新工作表（自动清洗不合法的 Excel 工作表名并去重）
    [[nodiscard]] Result<void> begin_sheet(std::string_view sheet_name,
                                           const std::vector<ColumnSchema>& columns,
                                           bool write_header = true);

    // 流式追加一行数据（NULL 单元格自动稀疏省略；长编码/前导零强制写为文本单元格）
    [[nodiscard]] Result<void> write_row(const std::vector<CellValue>& row);

    // 结束当前工作表并刷盘压缩流
    [[nodiscard]] Result<void> end_sheet();

    // 写入 OOXML 元数据条目与 ZIP 中央目录/EOCD，返回总写入数据行数
    [[nodiscard]] Result<int64_t> finish();

    // 放弃并清理未完成的目标文件
    void abort();

    // 强制启用 ZIP64 扩展头与 ZIP64 EOCD（默认在超过 4 GiB / 65535 条目时自动启用）
    void set_force_zip64(bool enabled) noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace aurry
