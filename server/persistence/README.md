# 持久化边界

Repository 接口跟随所属领域，例如 `server/project/include/powercommscada/project/IProjectRepository.h` 和 `server/control/include/powercommscada/control/IControlRepository.h`。不另建只有说明文件的 `repositories` 汇总目录。

- `include/powercommscada/persistence`：公共数据库结果、能力、事务状态与线程归属边界。
- `adapters/mysql/src/repositories`：按领域实现的 MySQL 仓储。
- `adapters/mysql/src/package`：工程包、全实例快照及恢复目标实现。
- `adapters/mysql/src/infrastructure`：驱动、迁移、连接探测与适配器私有 SQL 辅助。
- `adapters/kingbase`、`adapters/dameng`：各库适配目录，实际支持程度以实库证据为准。
- `migrations`：逐版迁移输入；不得因目录调整重写既有迁移内容或版本。

业务模块只持 Repository 返回的领域对象，不取得 SQL 句柄。新增实体须同步三库迁移、工程包参与器、引用重写及往返测试。Forward 的专用 SQLite 仓储仍位于 `server/forward/infrastructure/repositories`，不改接 SCADA 业务库。

设计见[持久化与工程包基础设计](../../docs/architecture/持久化与工程包基础设计.md)，实测范围见[验证索引](../../docs/verification/README.md)。
