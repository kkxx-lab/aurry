#pragma once

#include "core/pipeline_types.hpp"
#include "core/result.hpp"

#include <string>

namespace aurry {

class DiffCompiler {
public:
    // 生成通用双表全外连接差异明细 SQL（_diff_status / _changed_cols / 键列 / 旧__与新__成对比较列）
    [[nodiscard]] static Result<std::string> compile_table_diff(const TableDiffSpec& spec);

    // 生成按 _diff_status（新增/删除/变更/一致）分组计数的差异汇总 SQL
    [[nodiscard]] static Result<std::string> compile_table_diff_summary(const TableDiffSpec& spec);
};

} // namespace aurry
