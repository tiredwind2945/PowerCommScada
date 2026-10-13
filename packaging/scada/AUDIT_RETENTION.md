# 审计部署、归档与完整性检查

迁移 v29 将共享审计上下文与安全载荷摘要加入既有审计表。IAM、设备目录保存、告警转换/确认及发布任务通过仓储内同事务 append 接入；SQL 执行仍只在持有线程连接的基础设施仓储内。无独立的无界审计内存队列，调用继承所属有界业务工作池及数据库任务预算；写失败使相应事务回滚，提交未知必须按原业务操作 ID 查证。

运行账号的审计表权限应限定为 `SELECT, INSERT`，归档账号限定 `SELECT`。使用 `python3 packaging/scada/audit_permissions_mysql.py --database <name>` 生成待审阅 SQL；该工具不连库、不执行授权、不改已有账号。现有账号若已继承库级/全局 `UPDATE/DELETE/ALTER/DROP` 权限，给它加一个受限角色不会缩小原权限，须由部署管理员核对 `SHOW GRANTS` 并配置新专用账号与逐业务表授权。不要在服务运行期间撤销其必要业务表权限。

归档工具 `tests/tools/audit_archive.py export --defaults-file <owner-only-mysql-client-file> --database <name> --project <project-id> --output <new-directory>` 使用 MySQL 客户端文件读取凭据，argv、manifest、日志不含口令。先捕获选定工程高水位，再读取不超过该边界的记录；单次最多 1000 条、16 MiB、数据库调用 30 秒，超过单块时只生成有界块，并返回 `nextAfter` 与 `capturedThrough`。后续块使用 `--after-sequence <nextAfter> --through-sequence <capturedThrough>` 保持同一快照；不要把单块标为完整工程备份。仅做只读 SELECT，没有自动清理、删记录、改归档水位或替换旧归档目录。数据库客户端和真实授权环境须由操作者提供。

归档包含 canonical NDJSON 与 manifest：记录数、首尾/通过序号、工程范围、记录文件 SHA-256、无原存储摘要的 legacy 数量、捕获时间。`python3 tests/tools/audit_archive.py verify <directory> --expected-manifest-sha256 <independently-pinned-digest>` 核验文件摘要、逐条安全载荷摘要、顺序/稳定 ID、边界、计数与 legacy 缺口。续块可加 `--previous-archive <previous-directory>` 校验工程、高水位及游标连续，不允许重叠；新块的外部 manifest 摘要也应独立固定。旧 v27 记录没有可信存储摘要，归档必须报告 `legacyUnverifiedCount`，不能通过现场重算就宣称历史可信。

SHA-256 用于检测偶然损坏、保存后改动和对独立固定摘要的替换；拥有 DBA 权限的人仍能修改数据库并重算摘要，故这不是不可篡改存储证明。需要更强证据时，按部署策略把 manifest 摘要或签名交给独立留存系统。本轮不实现或宣称签名密钥托管、WORM、SIEM 保留、长期容量/清理 SLA，也不自动删除未归档的记录。国产库迁移只是输入，实库与跨库恢复仍须验证。
