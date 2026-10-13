# repositories

业务 Repository 与 UnitOfWork 的接口边界。公共数据库结果、能力探测、事务状态和适配器边界已定义在 `DbContracts.h`，线程归属守卫定义在 `ThreadBoundResource.h`。

首个切片已经实现 `IProjectRepository` 及 MySQL `MySqlProjectRepository`，覆盖稳定 ID 创建、按 ID 查询、中文名称、UTC 时间、重复 ID 冲突和基于 `rowVersion` 的乐观并发。SQL 只存在于 MySQL 仓储实现中，没有向业务模块暴露 `QSqlQuery` 或数据库句柄。

新增持久化实体时必须同时补 Repository、三库迁移、工程包参与器、引用重写及往返测试。

控制切片接口位于 `server/control/include/powercommscada/control/IControlRepository.h`，MySQL 实现位于 `adapters/mysql`。目标保存使用修订/集合双 CAS 与持久操作回执，命令创建按工程/主体/幂等键唯一，审批/派发意图/状态更新与共享审计同事务；提交结果未知须按原标识通过新连接查证。业务层持领域值，不取得 SQL 句柄。

设计状态和未关闭门槛见 `docs/architecture/持久化与工程包基础设计.md`。当前只有 Project 元数据的 MySQL 实库语义通过；这不代表其余 Repository 或完整 MySQL 适配已经完成。
