#pragma once

#include "core/interfaces.hpp"

#include <memory>

namespace aurry {

// 创建离线数据接入与导出服务实例（由 aurry_ingest 提供实现）
[[nodiscard]] std::unique_ptr<IIngestService> create_ingest_service(IQueryEngine* engine);

} // namespace aurry
