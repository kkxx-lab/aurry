cmake_minimum_required(VERSION 3.28)
project(Aurry VERSION 1.0.0 LANGUAGES CXX)

# ============================================================================
# 纯 C++26 编译器与全局配置
# ============================================================================
set(CMAKE_CXX_STANDARD 26)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# 便捷默认前缀路径（可通过 -DCMAKE_PREFIX_PATH 覆盖）
list(APPEND CMAKE_PREFIX_PATH
    "/Users/kkxx/Qt/6.8.3/macos"
    "/opt/homebrew"
    "/opt/homebrew/opt/duckdb"
)

# 依赖发现（100% 离线原生依赖，零 Python / 零 WebEngine / 零网络拉取）
find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Concurrent Svg SvgWidgets Test)
find_package(DuckDB REQUIRED)
find_package(ZLIB REQUIRED)
find_package(Iconv REQUIRED)
find_package(SQLite3 REQUIRED)

# 公共编译选项接口
add_library(aurry_build_options INTERFACE)
target_compile_features(aurry_build_options INTERFACE cxx_std_26)
target_compile_options(aurry_build_options INTERFACE
    -Wall
    -Wextra
    -Wpedantic
    -Wno-gnu-zero-variadic-macro-arguments
)

# ============================================================================
# 1. aurry_core — 纯 C++26 STL 共享契约层（零 Qt / 零 DuckDB 依赖）
# ============================================================================
add_library(aurry_core STATIC
    src/core/json.cpp
    src/core/sql_utils.cpp
)
target_include_directories(aurry_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(aurry_core PUBLIC aurry_build_options)

# ============================================================================
# 2. aurry_pipeline — 非破坏性 8 步骤流水线与确定性 CTE SQL 编译器
# ============================================================================
add_library(aurry_pipeline STATIC
    src/pipeline/pipeline_codec.cpp
    src/pipeline/sql_compiler.cpp
    src/pipeline/drill_compiler.cpp
    src/pipeline/diff_compiler.cpp
    src/pipeline/sql_formatter.cpp
)
target_link_libraries(aurry_pipeline PUBLIC aurry_core)

# ============================================================================
# 3. aurry_engine — 原生 DuckDB 2.0.1 多泳道异步引擎与 .aurrydb 存储
# ============================================================================
add_library(aurry_engine STATIC
    src/engine/duckdb_engine.cpp
    src/engine/query_executor.cpp
    src/engine/workspace_store.cpp
    src/engine/column_profiler.cpp
    src/engine/join_analyzer.cpp
    src/engine/type_formatter.cpp
)
target_include_directories(aurry_engine PRIVATE ${DuckDB_INCLUDE_DIRS})
target_link_libraries(aurry_engine
    PUBLIC aurry_core
    PRIVATE duckdb
)

# ============================================================================
# 4. aurry_ingest — 100% 离线数据接入与导出（GBK/XLSX/CSV/Parquet/JSON/SQLite/DuckDB）
# ============================================================================
add_library(aurry_ingest STATIC
    src/ingest/encoding_detector.cpp
    src/ingest/csv_sniffer.cpp
    src/ingest/xlsx_reader.cpp
    src/ingest/xlsx_writer.cpp
    src/ingest/ingest_service.cpp
    src/ingest/export_service.cpp
)
target_link_libraries(aurry_ingest
    PUBLIC aurry_core aurry_engine
    PRIVATE ZLIB::ZLIB Iconv::Iconv SQLite3::SQLite3
)

# ============================================================================
# 5. aurry_ui_grid — 主题、高密度虚拟分页网格、迷你分布表头与原生探索性图表
# ============================================================================
add_library(aurry_ui_grid STATIC
    src/ui/theme/theme_manager.hpp
    src/ui/theme/theme_manager.cpp
    src/ui/grid/virtual_table_model.cpp
    src/ui/grid/profile_header_view.cpp
    src/ui/grid/column_profile_drawer.cpp
    src/ui/grid/long_text_drawer.cpp
    src/ui/grid/data_grid_view.hpp
    src/ui/grid/data_grid_view.cpp
    src/ui/charts/exploratory_chart_widget.hpp
    src/ui/charts/exploratory_chart_widget.cpp
)
set_target_properties(aurry_ui_grid PROPERTIES AUTOMOC ON)
target_link_libraries(aurry_ui_grid
    PUBLIC aurry_core Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Svg
)

# ============================================================================
# 6. aurry_ui_studio — 主工作台外壳、8 步骤编辑器、SQL 工作台、表对比与命令面板
# ============================================================================
add_library(aurry_ui_studio STATIC
    src/ui/studio/main_window.hpp
    src/ui/studio/main_window.cpp
    src/ui/studio/pipeline_panel.cpp
    src/ui/studio/step_editors.cpp
    src/ui/studio/drill_bar.cpp
    src/ui/studio/sql_workbench.cpp
    src/ui/studio/table_diff_view.cpp
    src/ui/studio/import_wizard.cpp
    src/ui/studio/export_dialog.cpp
    src/ui/studio/command_palette.cpp
)
set_target_properties(aurry_ui_studio PROPERTIES AUTOMOC ON)
target_link_libraries(aurry_ui_studio
    PUBLIC aurry_core aurry_engine aurry_pipeline aurry_ingest aurry_ui_grid
           Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Concurrent Qt6::Svg Qt6::SvgWidgets
)

# ============================================================================
# 7. 主可执行程序 aurry
# ============================================================================
add_executable(aurry
    src/app/main.cpp
)
set_target_properties(aurry PROPERTIES AUTOMOC ON)
target_link_libraries(aurry PRIVATE aurry_ui_studio)

# ============================================================================
# 8. 单元与集成测试（CTest）
# ============================================================================
enable_testing()

function(aurry_add_unit_test test_name source_file)
    add_executable(${test_name} ${source_file})
    target_include_directories(${test_name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(${test_name} PRIVATE ${ARGN})
    add_test(NAME ${test_name} COMMAND ${test_name})
endfunction()

aurry_add_unit_test(test_core tests/test_core.cpp aurry_core)
aurry_add_unit_test(test_engine tests/test_engine.cpp aurry_engine)
aurry_add_unit_test(test_pipeline tests/test_pipeline.cpp aurry_pipeline)
aurry_add_unit_test(test_ingest tests/test_ingest.cpp aurry_ingest)
aurry_add_unit_test(test_ui_grid tests/test_ui_grid.cpp aurry_ui_grid Qt6::Test)
aurry_add_unit_test(test_ui_studio tests/test_ui_studio.cpp aurry_ui_studio Qt6::Test)

set_tests_properties(test_ui_grid test_ui_studio PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
)

# 允许 Wave 2 [verifier] 在 tests/integration/CMakeLists.txt 中独立注册端到端集成测试
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/integration/CMakeLists.txt")
    add_subdirectory(tests/integration)
endif()
