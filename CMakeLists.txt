cmake_minimum_required(VERSION 3.22)

# Reject obsolete selectors and caches before compiler/dependency discovery.
if(DEFINED POWERCOMM_PRODUCT_PROFILE)
    message(FATAL_ERROR
        "POWERCOMM_PRODUCT_PROFILE was removed. Use cmake --preset linux or windows "
        "with a new .build/linux or .build/windows directory; old product caches cannot be reused.")
endif()
if(EXISTS "${CMAKE_BINARY_DIR}/CMakeCache.txt" AND NOT DEFINED POWERCOMM_BUILD_LAYOUT_VERSION)
    message(FATAL_ERROR
        "Legacy build cache detected. Configure a new .build/linux or .build/windows directory "
        "with the linux or windows preset; old build caches cannot be reused.")
endif()
if(DEFINED POWERCOMM_BUILD_LAYOUT_VERSION AND NOT POWERCOMM_BUILD_LAYOUT_VERSION EQUAL 1)
    message(FATAL_ERROR "Unsupported POWERCOMM_BUILD_LAYOUT_VERSION; use a new build directory.")
endif()
set(POWERCOMM_BUILD_LAYOUT_VERSION 1 CACHE INTERNAL "Unified product build layout version")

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

# Every build produces both independent services; deployment selects components.
option(POWERCOMMSCADA_BUILD_TESTS "构建统一产品的单元、契约与集成测试" ON)
option(POWERCOMMSCADA_BUILD_CAPACITY_BENCHMARKS
    "构建显式运行的容量组件基准（不安装、不加入普通CTest）" OFF)
option(POWERCOMM_BUILD_SIMULATORS "构建独立开发模拟装置（不安装到产品组件）" OFF)
option(POWERCOMMSCADA_WITH_FRAMEWORK_APP_VALIDATION
    "链接 PowerCommFramework/app 校验 Forward 运行模型" ON)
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

find_package(Qt6 6.10 REQUIRED COMPONENTS Core Network Sql Xml Concurrent)
find_package(ZLIB REQUIRED)
find_package(OpenSSL 3.0 REQUIRED COMPONENTS Crypto SSL)
set(_dependency_lock "${CMAKE_CURRENT_SOURCE_DIR}/packaging/dependencies/dependencies.lock.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_dependency_lock}")
file(READ "${_dependency_lock}" _dependency_versions)
string(JSON _boost_minimum GET "${_dependency_versions}" minimumBoostVersion)
find_package(Boost ${_boost_minimum} REQUIRED)
find_package(Threads REQUIRED)
message(STATUS "PowerComm Web transport: Boost ${Boost_VERSION} (${Boost_INCLUDE_DIRS})")

include(server/integration/cmake/FrameworkDependency.cmake)
powercomm_resolve_framework_app()

if(POWERCOMMSCADA_BUILD_TESTS)
    enable_testing()
    find_package(Qt6 6.10 REQUIRED COMPONENTS Test HttpServer WebSockets)
endif()

message(STATUS "PowerComm unified product: SCADA Server + Forward (independent install components)")

include(web/PowerCommWeb.cmake)
add_subdirectory(server)
include(packaging/product/PowerCommPackaging.cmake)

if(POWERCOMMSCADA_BUILD_TESTS)
    add_subdirectory(tests)
endif()

if(POWERCOMMSCADA_BUILD_CAPACITY_BENCHMARKS)
    add_subdirectory(tests/performance)
endif()

if(POWERCOMM_BUILD_SIMULATORS)
    add_subdirectory(tests/simulators)
endif()
