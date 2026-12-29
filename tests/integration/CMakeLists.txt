# ============================================================================
# Aurry 端到端集成与合规验证套件（由 verifier 独占维护）
# ============================================================================

# 1. 全 8 大原语 + 钻取 + 表对比 + 关联预检 + SQL 工作台后端端到端验证
add_executable(test_e2e_pipeline
    test_e2e_pipeline.cpp
)
target_include_directories(test_e2e_pipeline PRIVATE ${CMAKE_SOURCE_DIR})
target_link_libraries(test_e2e_pipeline PRIVATE
    aurry_pipeline
    aurry_engine
)
add_test(NAME test_e2e_pipeline COMMAND test_e2e_pipeline)

# 2. 全格式脏数据接入、精度保护、.aurrydb 闭环与 500 万行压测
add_executable(test_e2e_ingest_roundtrip
    test_e2e_ingest_roundtrip.cpp
)
target_include_directories(test_e2e_ingest_roundtrip PRIVATE ${CMAKE_SOURCE_DIR})
target_link_libraries(test_e2e_ingest_roundtrip PRIVATE
    aurry_pipeline
    aurry_ingest
    SQLite3::SQLite3
    Iconv::Iconv
)
add_test(NAME test_e2e_ingest_roundtrip COMMAND test_e2e_ingest_roundtrip)

# 3. 真实 MainWindow 端到端冒烟测试与高分截屏验证
add_executable(test_e2e_ui_smoke
    test_e2e_ui_smoke.cpp
)
target_include_directories(test_e2e_ui_smoke PRIVATE ${CMAKE_SOURCE_DIR})
target_link_libraries(test_e2e_ui_smoke PRIVATE
    aurry_ui_studio
    Qt6::Test
)
add_test(NAME test_e2e_ui_smoke COMMAND test_e2e_ui_smoke)
set_tests_properties(test_e2e_ui_smoke PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
)

# 4. 静态通用性 / 零网络 / 零 Python / 零 WebEngine 二进制合规审计
add_test(
    NAME verify_constraints
    COMMAND bash "${CMAKE_CURRENT_SOURCE_DIR}/verify_constraints.sh"
            "${CMAKE_SOURCE_DIR}"
            "${CMAKE_BINARY_DIR}"
)
