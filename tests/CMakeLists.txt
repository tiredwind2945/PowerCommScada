# 顶层测试目录（需求文档 §18）：单元、契约、集成、E2E、故障、性能。
add_subdirectory(unit)
add_subdirectory(integration)

find_program(POWERCOMMSCADA_NODE_EXECUTABLE node)
if(POWERCOMMSCADA_NODE_EXECUTABLE)
    add_test(NAME powercommscada_web_publication_create
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/web/test_publication_create.js")
    add_test(NAME powercommscada_web_ops_monitor
        COMMAND "${POWERCOMMSCADA_NODE_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/web/test_ops_monitor.js")
endif()
