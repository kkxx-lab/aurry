#pragma once

#include "core/interfaces.hpp"

#include <memory>

namespace aurry {

struct EngineConfig {
    std::string memory_limit = "auto"; // "auto" = 按宿主机内存 65% 自动分配并钳位至 [2GB, 16GB]
    int32_t threads = 0;               // 0 = 自动（>=8 核保留 1 核给 Qt 6 120fps UI 线程）
    std::string temp_dir_override;
};

// 创建原生 DuckDB 2.0 引擎实例（由 aurry_engine 提供实现）
[[nodiscard]] std::unique_ptr<IQueryEngine> create_duckdb_engine(const EngineConfig& config = {});

} // namespace aurry
