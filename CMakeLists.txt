cmake_minimum_required(VERSION 3.22)

project(PowerCommSCADA
    VERSION 0.1.0
    DESCRIPTION "模块化采集转发 / 电力集控与辅控服务端及 Web 工作区"
    LANGUAGES CXX)

# 需求文档 §3.2：C++17 起步、CMake 构建；服务端使用 QCoreApplication，
# 不链接 Widgets / QML / Qt WebEngine 作为运行前提。
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(MSVC)
    add_compile_options(/utf-8)
endif()

set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
# Expose the configured target graph to the product dependency regression test.
file(WRITE "${CMAKE_BINARY_DIR}/.cmake/api/v1/query/codemodel-v2" "")

# Product presets select complete, supported dependency closures. The forwarding
# process stays independent from the SCADA composition root in every profile.
set(POWERCOMM_PRODUCT_PROFILE "SCADA" CACHE STRING
    "Product profile: SCADA or FORWARD")
set_property(CACHE POWERCOMM_PRODUCT_PROFILE PROPERTY STRINGS SCADA FORWARD)
if(NOT POWERCOMM_PRODUCT_PROFILE MATCHES "^(SCADA|FORWARD)$")
    message(FATAL_ERROR "Unknown POWERCOMM_PRODUCT_PROFILE: ${POWERCOMM_PRODUCT_PROFILE}")
endif()
set(POWERCOMMSCADA_BUILD_SERVER ON)
if(POWERCOMM_PRODUCT_PROFILE STREQUAL "FORWARD")
    set(POWERCOMMSCADA_BUILD_SERVER OFF)
endif()

option(POWERCOMMSCADA_BUILD_TESTS "构建所选产品的单元、契约与集成测试" ON)
option(POWERCOMM_BUILD_SIMULATORS "构建独立开发模拟装置（不安装到产品组件）" OFF)
option(POWERCOMMSCADA_WITH_FRAMEWORK_APP_VALIDATION
    "链接 PowerCommFramework/app 校验 Forward 运行模型" ${POWERCOMMSCADA_BUILD_SERVER})
set(POWERCOMMSCADA_QT_SQL_PLUGIN_PATH "" CACHE PATH
    "额外 Qt SQL 插件目录的父目录，例如 <install>/plugins")
set(POWERCOMMSCADA_MYSQL_RUNTIME_DIR "" CACHE PATH
    "MySQL 客户端运行库目录，例如 <MySQL>/lib")

if(NOT POWERCOMMSCADA_QT_SQL_PLUGIN_PATH
   AND DEFINED ENV{POWERCOMMSCADA_QT_SQL_PLUGIN_PATH})
    set(POWERCOMMSCADA_QT_SQL_PLUGIN_PATH
        "$ENV{POWERCOMMSCADA_QT_SQL_PLUGIN_PATH}" CACHE PATH "" FORCE)
endif()
if(NOT POWERCOMMSCADA_MYSQL_RUNTIME_DIR AND DEFINED ENV{MYSQL_ROOT})
    set(POWERCOMMSCADA_MYSQL_RUNTIME_DIR
        "$ENV{MYSQL_ROOT}/lib" CACHE PATH "" FORCE)
endif()

find_package(Qt6 6.10 REQUIRED COMPONENTS Core Network Sql WebSockets Xml Concurrent)
find_package(ZLIB REQUIRED)
if(POWERCOMMSCADA_BUILD_SERVER)
    find_package(Qt6 6.10 REQUIRED COMPONENTS HttpServer)
    find_package(OpenSSL 3.0 REQUIRED COMPONENTS Crypto)
endif()

include(server/integration/cmake/FrameworkDependency.cmake)
powercomm_resolve_framework_app()

if(POWERCOMMSCADA_BUILD_TESTS)
    enable_testing()
    find_package(Qt6 6.10 REQUIRED COMPONENTS Test)
endif()

message(STATUS "PowerComm profile: ${POWERCOMM_PRODUCT_PROFILE} (SCADA=${POWERCOMMSCADA_BUILD_SERVER}, Forward=ON)")

add_subdirectory(server)

if(POWERCOMMSCADA_BUILD_TESTS)
    add_subdirectory(tests)
endif()

if(POWERCOMM_BUILD_SIMULATORS)
    add_subdirectory(tests/simulators)
endif()
