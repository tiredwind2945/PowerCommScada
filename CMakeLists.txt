cmake_minimum_required(VERSION 3.22)

project(PowerCommSCADA
    VERSION 0.1.0
    DESCRIPTION "电力集控 / 辅控 SCADA 服务端与 Web 工作区"
    LANGUAGES CXX)

# 需求文档 §3.2：C++17 起步、CMake 构建；服务端使用 QCoreApplication，
# 不链接 Widgets / QML / Qt WebEngine 作为运行前提。
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

option(POWERCOMMSCADA_BUILD_TESTS "构建单元与契约测试" ON)
option(POWERCOMMSCADA_WITH_FRAMEWORK_APP_VALIDATION
    "链接 PowerCommFramework/app 校验 Forward 运行模型" OFF)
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

# 最低 Qt 版本与 PowerCommFramework/app 保持一致（该层强制 Qt 6.5+），
# 避免后续同时接入两个 Qt 版本基线。实际验证版本为 6.10.0。
find_package(Qt6 6.5 REQUIRED COMPONENTS Core Network HttpServer Sql)

if(POWERCOMMSCADA_WITH_FRAMEWORK_APP_VALIDATION)
    find_package(PowerCommApp 0.7 CONFIG REQUIRED COMPONENTS App)
endif()

if(POWERCOMMSCADA_BUILD_TESTS)
    enable_testing()
    find_package(Qt6 6.5 REQUIRED COMPONENTS Test)
endif()

add_subdirectory(server)

if(POWERCOMMSCADA_BUILD_TESTS)
    add_subdirectory(tests)
endif()
