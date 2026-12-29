#pragma once

#include "core/interfaces.hpp"

#include <memory>

namespace aurry {

struct EngineConfig {
    std::string memory_limit = "3GB";
    int32_t threads = 0; // 0 = 自动使用硬件并发数
    std::string temp_dir_override;
};

// 创建原生 DuckDB 2.0 引擎实例（由 aurry_engine 提供实现）
[[nodiscard]] std::unique_ptr<IQueryEngine> create_duckdb_engine(const EngineConfig& config = {});

} // namespace aurry
