# packaging

Windows / Linux 安装、服务注册、依赖检查、离线 Web 资源与升级恢复脚本的预留位置。

当前没有可交付安装包。本目录开始实现前需关闭相关 Qt/入口组件许可结论，并明确数据库驱动、证书、Forward/SCADA 启停顺序和失败回退。

`build-qmysql-plugin.ps1` 用本机 Qt 源码和 MySQL 客户端开发文件构建与 Qt ABI 匹配的 QMYSQL Release 插件，输出仅进入 `.build/`。插件和 `libmysql.dll` 后续必须由安装包按许可结论显式部署，不能依赖开发机全局 Qt 目录。

SCADA 的全实例捕获工具使用 OpenSSL 3.x Crypto，安装组件为 `Scada`；运行包须显式纳入匹配的 libcrypto/DLL 与许可材料，不能仅部署Qt。Linux开发验证及当前范围见[快照捕获工具](../docs/interfaces/实例快照捕获工具.md)。Windows和最终SCADA安装包尚未重新验收，FORWARD不链接此业务工具。
