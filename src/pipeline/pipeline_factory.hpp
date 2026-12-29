#pragma once

#include "core/interfaces.hpp"

#include <memory>

namespace aurry {

// 创建确定性流水线 SQL CTE 编译器实例（由 aurry_pipeline 提供实现）
[[nodiscard]] std::unique_ptr<IPipelineCompiler> create_pipeline_compiler();

} // namespace aurry
