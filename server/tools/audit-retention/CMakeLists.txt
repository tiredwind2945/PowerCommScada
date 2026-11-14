add_executable(powercommscada-audit-retention main.cpp)
target_link_libraries(powercommscada-audit-retention PRIVATE
    Qt6::Core powercommscada_persistence_mysql powercommscada_identity)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    install(TARGETS powercommscada-audit-retention RUNTIME DESTINATION bin COMPONENT Scada)
endif()
