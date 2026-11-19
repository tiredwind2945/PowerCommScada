# 配置生命周期 v1

配置编辑与运行配置分离。持久草稿绑定基础运行版本与规范内容摘要；发布只接受该不可变草稿身份，不能提交另一份配置。保存草稿不调用运行进程。发布后分别核验数据库发布版本和节点实际运行版本，已发布不等于运行成功。

本机 SQLite 适配沿用 `/api/forward-local/v1` 会话、Origin、CSRF 和固定管理员范围，新增：

- `POST draft`：`{schemaVersion:1,draftId:"<UUID>",expectedGeneration:"0",configuration:{...}}`，幂等保存不可变草稿。相同身份不同内容拒绝。
- `GET draft?draftId=<UUID>`：读取原草稿及状态，包含 `draftId`、`baseGeneration`、`sha256`、`state`、`publishedGeneration`；配置内容保留于服务端，不在回执中重复传输。
- `POST publish`：`{schemaVersion:1,draftId:"<UUID>"}`，发布指定草稿。重复调用只查询已有发布；进入 publishing 后不重发。中断且未提交的发布保持 unknown，用户可基于当前版本建立新草稿。

状态为 draft / publishing / published / failed。`publishing` 不表示数据库已提交；`publishedGeneration` 仅在配置与草稿发布记录同一 SQLite 事务提交后赋值。已发布记录的运行状态由当前运行进程核验；旧记录不得冒充当前版本。旧库 v1 原位迁移至 v2，现有配置及 generation 不变，不自动生成或发布草稿。

最多保存 16 个草稿/回执，配置载荷合计 128 MiB，单份仍为 64 MiB。达到预算时按创建顺序清理 published / failed 终态回执；不得清理 draft / publishing，无法释放预算时拒绝新草稿。已清理的旧身份返回 DRAFT_NOT_FOUND，不能作为重发依据。配置 ZIP 是当前发布配置的导出，不包含未发布编辑及操作回执；导入作为新草稿，须经发布才生效。

兼容 apply、备份恢复入口在服务端组合保存草稿和发布，不保留直接写运行配置的第二条管理路径。工程服务沿用现有修订/工件/发布任务及授权；两适配遵循同一生命周期，但本机配置格式与完整工程格式尚不互换。
