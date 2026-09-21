# packaging

Windows / Linux 安装、服务注册、依赖检查、离线 Web 资源与升级恢复脚本的预留位置。

当前没有可交付安装包。本目录开始实现前需关闭相关 Qt/入口组件许可结论，并明确数据库驱动、证书、Forward/SCADA 启停顺序和失败回退。

`build-qmysql-plugin.ps1` 用本机 Qt 源码和 MySQL 客户端开发文件构建与 Qt ABI 匹配的 QMYSQL Release 插件，输出仅进入 `.build/`。插件和 `libmysql.dll` 后续必须由安装包按许可结论显式部署，不能依赖开发机全局 Qt 目录。
