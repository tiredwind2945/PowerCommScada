# Forward 独立服务

此目录是迁入 PowerCommSCADA 后的 Forward 单一源码。协议与通用工程运行时继续链接
PowerCommFramework/core+app；此目录不依赖 SCADA 业务模块。原命名空间、CLI、
`powercomm-forwarderd` 名称、本地数据库和配置归属格式保持兼容。

| 目录 | 当前职责 | CMake 目标 |
| --- | --- | --- |
| `app/` | 本地管理、SCADA 纳管、隔离工程入口，目录锁与信号退出 | `powercommforwarder` |
| `api/` | HTTP/TLS、Bearer、Host/Origin、容量校验、WebSocket 票据与静态资源 | `powercommforwarder_transport` |
| `application/` | 工程/资源/点表准备、配置生命周期、管理用例、指标及存储维护 | `powercommforwarder_configuration`、`powercommforwarder_application` |
| `infrastructure/` | 配置归属、专用 SQLite 事件与普通转发队列、配置库迁移/留存 | `powercommforwarder_storage`、`powercommforwarder_configuration_repository` |
| `integration/scada/` | v1 编解码、认证 TLS、配置发布、点流与 SOE 交接 | `powercommforwarder_scada_protocol`、`powercommforwarder_scada` |
| `runtime/` | Framework ProjectRuntime 装配、持久重放、存活检查与 systemd Watchdog | `powercommforwarder_runtime` |

配置仓储通过无 SQL 句柄的领域接口返回修订、操作、导入、审计与日志记录；所有配置及审计提交在
应用线程内完成同一事务。SQLite 连接、SQL、迁移和维护算法封装在 `infrastructure/repositories/`。

`powercommforwarder_core` 保留为兼容聚合目标。库按实际调用依赖分层：协议编解码位于存储之下，
工程资源准备位于运行装配之下，管理应用位于运行装配与 SCADA 客户端之上，HTTP/WebSocket 位于最外层。
这些服务目标由根 CMake 统一配置，Forward 可作为独立目标构建。

测试位于 [tests/forward](../../tests/forward/README.md)。Web 管理契约位于
[contracts/forward/management/v1](../../contracts/forward/management/v1/openapi.json)，
其中的 Web 适配由 `web/forward/` 用于兼容回归。普通采集转发使用[本机服务 API](../../contracts/forward/local/v1/README.md)，受管节点使用 `contracts/forward/v1/`。
