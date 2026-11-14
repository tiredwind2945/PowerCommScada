# 审计部署、归档与完整性检查

迁移 v29 将共享审计上下文与安全载荷摘要加入既有审计表。IAM、设备目录保存、告警转换/确认及发布任务通过仓储内同事务 append 接入；SQL 执行仍只在持有线程连接的基础设施仓储内。无独立的无界审计内存队列，调用继承所属有界业务工作池及数据库任务预算；写失败使相应事务回滚，提交未知必须按原业务操作 ID 查证。

运行账号的审计表权限应限定为 `SELECT, INSERT`，归档账号限定 `SELECT`。使用 `python3 tools/ops/audit_permissions_mysql.py --database <name>` 生成待审阅 SQL；该工具不连库、不执行授权、不改已有账号。现有账号若已继承库级/全局 `UPDATE/DELETE/ALTER/DROP` 权限，给它加一个受限角色不会缩小原权限，须由部署管理员核对 `SHOW GRANTS` 并配置新专用账号与逐业务表授权。不要在服务运行期间撤销其必要业务表权限。

归档工具 `tools/ops/audit_archive.py export --defaults-file <owner-only-mysql-client-file> --database <name> --project <project-id> --output <new-directory>` 使用 MySQL 客户端文件读取凭据，argv、manifest、日志不含口令。先捕获选定工程高水位，再读取不超过该边界的记录；单次最多 1000 条、16 MiB、数据库调用 30 秒，超过单块时只生成有界块，并返回 `nextAfter` 与 `capturedThrough`。后续块使用 `--after-sequence <nextAfter> --through-sequence <capturedThrough>` 保持同一快照；不要把单块标为完整工程备份。仅做只读 SELECT，没有自动清理、删记录、改归档水位或替换旧归档目录。数据库客户端和真实授权环境须由操作者提供。

归档包含 canonical NDJSON 与 manifest：记录数、首尾/通过序号、工程范围、记录文件 SHA-256、无原存储摘要的 legacy 数量、捕获时间。`python3 tools/ops/audit_archive.py verify <directory> --expected-manifest-sha256 <independently-pinned-digest>` 核验文件摘要、逐条安全载荷摘要、顺序/稳定 ID、边界、计数与 legacy 缺口。续块可加 `--previous-archive <previous-directory>` 校验工程、高水位及游标连续，不允许重叠；新块的外部 manifest 摘要也应独立固定。旧 v27 记录没有可信存储摘要，归档必须报告 `legacyUnverifiedCount`，不能通过现场重算就宣称历史可信。

SHA-256 用于检测偶然损坏、保存后改动和对独立固定摘要的替换；拥有 DBA 权限的人仍能修改数据库并重算摘要，故这不是不可篡改存储证明。需要更强证据时，按部署策略把 manifest 摘要或签名交给独立留存系统。本轮不实现或宣称签名密钥托管、WORM、SIEM 保留、长期容量/清理 SLA，也不自动删除未归档的记录。国产库迁移只是输入，实库与跨库恢复仍须验证。

## 异步日志的本地投递副本

2026-11-14 增加 Linux 可选 `auditJournal` 配置，当前四个记录器独立保存在 `<directory>/runtime`、`<directory>/connections`、`<directory>/performance` 和 `<directory>/network`。新一键安装配置每个记录器各 64 MiB / 4096 文件，内存另各 1024 条；四个同时启用合计最多 256 MiB 磁盘预算，另有内存与文件元数据开销。已有安装未配置仍是内存模式，须显式升级配置并验证健康中的 `mode=durable`。根目录须由服务账号所有、0700，不接受符号链接或不安全父目录；记录器自行建立私有子目录。配置示例和健康字段见[接口说明](../../docs/interfaces/统一日志基础与实例审计.md)。

离线备份须停止 SCADA 后，以服务账号执行以下命令；`<new-private-directory>` 必须不存在且其父目录由该账号所有、0700。Linux Scada 发行组件交付 `share/powercomm/ops/audit_spool.py`、`audit_archive.py`、相邻字段契约和本说明；源码模式按下例运行并一同保留仓库契约相对目录。

```bash
python3 -B tools/ops/audit_spool.py copy /var/lib/powercomm/scada/audit-journal/runtime --instance <instance-id> --journal runtime --destination <new-private-directory>
python3 -B tools/ops/audit_spool.py verify <new-private-directory> --instance <instance-id> --journal runtime --expected-sha256 <independently-pinned-sha256>
```

对 `connections`、`performance`、`network` 目录分别以同名 `--journal` 参数处理（启用对应记录器后才存在）。完整离线副本必须包含所有已启用目录，各自核验并固定摘要。工具使用服务端相同的 `flock`，服务运行时拒绝复制；逐条检查封闭格式、安全详情、摘要、顺序、实例及文件权限，不接收旧的无摘要记录。输出包括记录数、占用和整个快照摘要，应把摘要独立固定在备份清单中。它不调用数据库、不执行业务、不删除源文件，也不覆盖目标。

恢复使用同一 `copy` 命令从核验后的副本复制到**新目录**，传入原实例标识和固定摘要，再在停服状态配置该实例使用恢复的根目录。记录 ID、规范内容和摘要保持；重启按原号与数据库核对，已入库副本不会重复插入。不能把一个实例的待投递文件改标识后导入另一个实例，也不能用于复制工程。只备份数据库不会包含本地尚未入库的文件。此离线副本工具不等于全实例在线恢复/激活已经完成。

损坏、权限异常和遗留 `.pending-*.tmp` 会阻断自动恢复，原件保留供核查；不要直接删除文件来使健康恢复。磁盘满时已有文件保留，新增内存达到上限会拒绝；停止结果报告未能持久的条数，此类内存缺口和本次启动计数本身没有掉电保证。健康中 `committed` 与 `durablePending` 分别表示数据库确认和磁盘待传，`append=true` 仍只确认内存受理。未执行物理断电或 72 小时长稳，不能据进程强杀恢复推定所有存储设备的断电保证。

性能记录器的详细留存口径见[分类与性能契约](../../contracts/audit/v1/classification-and-performance.md)。归档字段契约已包含窗口计数、耗时及截取信息；查询派生的分类/等级不进入原规范载荷，不能据类别变化判断原始摘要被修改。

网络日志采用[采样网络观测](../../contracts/audit/v1/network-observations.md)口径；`network-log` 健康项包含独立队列、持久副本及无效样本/容量/日志拒绝累计数。60 秒窗口带原始 uint64 差值、采样时间和覆盖类型，失效显示未知，不据此重建当前运行状态。网络窗口同时带性能与网络标签，保留期按最长标签计算；HTTP 趋势只读取 HTTP 窗口。

## 有界保留策略与精确清理（2026-11-14 增量）

新增 Linux 原生命令 `bin/powercommscada-audit-retention`，负责单批策略选取、归档、独立校验和已归档原载荷清理。前文 Python `audit_archive.py` 保持只读；下述是独立维护能力，不自动赋予运行账号删除权限，不添加 Web 清理入口或后台定时任务。

发行组件同时交付 `share/powercomm/ops/audit-retention.example.json`。复制至服务账号所有的私有目录，再设文件 0600、目录 0700；父路径不可包含符号链接或不安全可写目录。示例默认 `cleanupEnabled=false`，操作与安全永久保留，事件 180 天、性能 90 天、网络/系统 30 天，每批最多扫描 200 条，归档完成后至少留 1 GiB 可用空间。数字为可调整起点；多分类取最长保留期，任一分类为 0 表示永久保留。未到期记录、无可信摘要的旧记录及所有清理回执均不会被清理。

使用独立本机维护账号。`audit_permissions_mysql.py --database <name> --maintenance-role <new-role>` 只生成需审阅的独立 `SELECT, INSERT, DELETE` 角色 SQL，不连库或自动应用。该角色不得赋给应用运行账号；应用继续只需要审计表 `SELECT, INSERT`。维护文件属于本机部署权限，不因 Web 工程/实例读取权限而可访问；普通业务用户无此命令入口。密码由 `POWERCOMMSCADA_AUDIT_MAINTENANCE_PASSWORD` 提供，argv 和输出不含密码。按已有机密设施向进程注入，不在 shell 命令或命令历史写入口令。

```bash
bin/powercommscada-audit-retention archive --host 127.0.0.1 --port 3306 --database <database> --username <archive-account> --policy /private/audit/policy.json --output /private/audit/batch-001.json
bin/powercommscada-audit-retention verify --input /private/audit/batch-001.json --expected-sha256 <independently-pinned-sha256>
bin/powercommscada-audit-retention prune --policy /private/audit/policy.json --host 127.0.0.1 --port 3306 --database <database> --username <maintenance-account> --input /private/audit/batch-001.json --expected-sha256 <independently-pinned-sha256> --actor <operator-id>
```

`archive` 不删除，即使策略开启清理也只产出新归档；`prune` 还必须读取当前私有策略文件：当前策略须显式开启且与归档策略摘要一致，关闭或修改策略即阻止旧归档清理，不能通过参数覆写原策略。开启前应先用默认策略预览、核对和留存，再以开启的策略生成新归档。`verify` 不连接数据库。数据库目标摘要绑定同一 host/port/database（不绑定用户名或密码），不能把归档拿到另一个数据库清理。单批最多 1000 条/16 MiB，覆盖不足返回 `hasMore`、`scannedThrough`；下一批用 `--after-sequence` 接续。此游标仅优化有界扫描，后续完整巡检应重新从 0 开始，以发现晚提交的较小序号；最大序号不证明更小事务均已提交。

`cycle` 接受与 `archive` 相同的参数，自动完成一批归档、文件和目录 fsync、回读校验；只有策略显式开启时才继续清理。默认仅归档预览。每次输出仍需独立留存摘要并管理归档副本。未增加调度器；运维调度须另行显式配置，不能把一次运行当作持续启用。

清理逐条锁定归档中的稳定 ID 和原序号，重新核验完整规范载荷与摘要。每条删除与 `audit.retention.record` 去重回执在同一事务提交；任一条变化、缺失、权限不足或写入失败，整批回滚，归档文件保留。重试同一归档已提交的批次返回 0 条新清理。提交回执未知时仍用原文件/摘要重试，不重生成或删证据。新回执受原工程范围权限控制，并出现在操作与系统分类。

永久回执保留原 ID、序号、摘要和策略/归档摘要，仅观测补传命中时返回原序号而不重新插入原载荷；不同内容拒绝。业务事务追加遇到已归档的旧身份仍返回冲突，不能利用补传去重再次提交业务修改。回执是已有审计实体，沿用完整备份参与器及原包 v1/v2 字段契约，普通工程导入仍丢弃审计。数据库完整快照只能包含当前在线审计和回执，**已移出的原载荷须将归档文件及独立固定摘要作为完整实例离线副本单独保存**；数据库包不自动包含这些文件。不要从数据库中手工删除回执。

该能力清理的是原载荷，永久最小回执仍占表空间，不保证表行数下降或立即收缩 InnoDB 文件。最低可用空间只检查归档所在文件系统；硬性数据库字节配额、数据库磁盘预警、归档自动轮转/外部复制、冷归档在线检索、Web 策略编辑和定时调度尚未实现。清理不会自动删除任何归档文件，也不因磁盘不足跳过归档核验。段签名、WORM、Windows ACL/落盘保证、物理断电和现场长稳仍须另行实施或验证。
