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

`cycle` 接受与 `archive` 相同的参数，自动完成一批归档、文件和目录 fsync、回读校验；只有策略显式开启时才继续清理。默认仅归档预览。每次输出仍需独立留存摘要并管理归档副本。原生命令仍只运行一批；下面的独立巡检器提供有界续跑和可选定时模板，不自动配置持续运行。

## 有界巡检与可选定时（2026-11-14 增量）

Scada 交付 `share/powercomm/ops/audit_maintenance.py`、相邻配置契约与 `audit-maintenance.example.json`，以及用户 systemd service/timer 示例。默认配置 `enabled=false`，保留策略仍默认 `cleanupEnabled=false`；运行一次、启用巡检及允许清理是不同步骤。应用与 Forward 不运行该维护器，不改变运行账号权限。完整契约见[维护巡检](../../contracts/audit/v1/maintenance.md)。

以独立 OS 维护用户部署，在私有目录保存配置和策略（目录 0700、文件 0600），工作目录单独使用，不能复用实时日志缓冲目录。配置中的原生命令须是绝对安装路径，文件及父目录不允许其他用户可写；源码构建目录通常组可写，不应作为维护执行目标。数据库使用独立维护账号；`passwordEnvironment` 只存变量名，密码由既有机密设施注入。不要将口令放在 JSON、命令参数或命令历史。

```bash
LD_LIBRARY_PATH=/opt/powercomm/lib QT_PLUGIN_PATH=/opt/powercomm/plugins python3 /opt/powercomm/share/powercomm/ops/audit_maintenance.py --config /private/audit/maintenance.json
```

先保持策略清理关闭，显式启用巡检配置进行预览，再核对私有归档、摘要凭据和独立副本。每次默认最多 10 批、300 秒，单个子进程 40 秒；每批扫描的行数沿用策略 `batchLimit`，包括尚未到期、永久保留及回执行。预算耗尽返回 `status=budget`，下次从检查点继续；完整巡检结束后游标归零，后续重新巡检以发现晚提交的较小序号。它不是数据库一致性快照。

每批新建 `batch-<uuid>.json` 和不可覆盖的 `.pin.json`。先同步归档与摘要凭据、同步待处理检查点，再单独执行原生 `verify` / `prune`；清理提交结果未知时保留同一批次，重启后原摘要核验和幂等清理，确认完成才推进游标。没有通过新的最大序号删除数据。临时孤立文件保留，不自动猜测、删除或合并。

`state.json` 为当前进度，`last-run.json` 为最近运行状态。固定字段报告 `status`、`reasonCode`、`batches`、`recordCount`、`retiredCount`、`afterSequence`、`sweepComplete`、`budgetExhausted`、`pendingArchive`、`statusPersisted`；`pendingArchive=null` 表示未能可靠核验进度。容量/状态写入失败仍返回非零，旧证据保留；不能把旧状态文件当作本次成功。并行运行以同一目录 flock 拒绝，返回 `RUN_ALREADY_ACTIVE`，不会改动正在运行者的检查点。

待处理批次存在时改变策略会阻断，连格式变化也保守视为改变；保留原策略副本以便核验和重试，或完整保留旧工作目录后显式使用新目录从零巡检。没有待处理批次时变更策略，下次自动从零开始。数据库、维护身份、可执行路径等指纹变更拒绝复用原检查点；不要手工改写检查点来跳过错误。

每次新归档前为完整 16 MiB 批次和元数据预留空间，同时检查最低可用空间和工作目录总文件/字节预算；所有已完成、待处理、孤立文件都计额，默认工作目录上限 10 GiB / 10000 文件。达到限额停止，不自动删归档、清理回执或业务数据以腾空间。完成的归档及凭据需另行核验、复制到受控归档存储并维护清单；待处理批次必须留在原处。空候选页也有有界归档凭据，应计入文件容量规划。此上限不是数据库硬空间配额。

需要定时时，编辑两份 `.example` 的实际安装路径、配置和机密文件位置，再以该维护用户安装到自己的 systemd unit 目录并明确启用；本工具和安装器不安装或启用它们。模板中的 `LD_LIBRARY_PATH` / `QT_PLUGIN_PATH` 与原生命令须来自同一受控安装版本，沿用产品运行库加载方式，不使用其他用户可写的库或插件。模板为启动后 15 分钟及每次退出后 1 小时运行，随机延迟最多 5 分钟，含整组进程清理和最长运行超时。使用 `systemd-analyze --user verify` 核对编辑后的 unit，再手工触发预览并检查最近运行状态。持续预算耗尽、运行失败或迟迟未完成巡检需要运维跟进；没有自动关闭历史事故。

完整实例离线备份应先停止维护 timer/service，确认无维护进程后捕获整个工作目录、配置/原策略以及所有另存的归档与凭据；机密按原独立流程保护。恢复到相同数据库目标、身份和配置路径再核验，不能跨实例重绑定。数据库完整包本身不含这些本机文件。该脚本只推进归档维护，不执行业务、控制或应用发布。

清理逐条锁定归档中的稳定 ID 和原序号，重新核验完整规范载荷与摘要。每条删除与 `audit.retention.record` 去重回执在同一事务提交；任一条变化、缺失、权限不足或写入失败，整批回滚，归档文件保留。重试同一归档已提交的批次返回 0 条新清理。提交回执未知时仍用原文件/摘要重试，不重生成或删证据。新回执受原工程范围权限控制，并出现在操作与系统分类。

永久回执保留原 ID、序号、摘要和策略/归档摘要，仅观测补传命中时返回原序号而不重新插入原载荷；不同内容拒绝。业务事务追加遇到已归档的旧身份仍返回冲突，不能利用补传去重再次提交业务修改。回执是已有审计实体，沿用完整备份参与器及原包 v1/v2 字段契约，普通工程导入仍丢弃审计。数据库完整快照只能包含当前在线审计和回执，**已移出的原载荷须将归档文件及独立固定摘要作为完整实例离线副本单独保存**；数据库包不自动包含这些文件。不要从数据库中手工删除回执。

该能力清理的是原载荷，永久最小回执仍占表空间，不保证表行数下降或立即收缩 InnoDB 文件。最低可用空间只检查归档所在文件系统；硬性数据库字节配额、数据库磁盘预警、归档自动轮转/外部复制、冷归档在线检索和 Web 策略编辑尚未实现。独立有界巡检与可选定时模板已交付，但不自动启用。清理不会自动删除任何归档文件，也不因磁盘不足跳过归档核验。段签名、WORM、Windows ACL/落盘保证、物理断电和现场长稳仍须另行实施或验证。

## 已清理日志的离线回查（2026-11-14 增量）

原生命令增加 `query`，只读取一份由原生 `archive/cycle` 或维护巡检生成的 JSON 归档。无需数据库或密码；即使在线原载荷已清理，仍可按原序号/稳定标识和原摘要回查。整个归档先通过私有文件、独立固定 SHA-256、规范格式和每条载荷校验，才能返回第一页。只查看归档尾部损坏文件的首页也会失败，不返回局部成功。

```bash
LD_LIBRARY_PATH=/opt/powercomm/lib QT_PLUGIN_PATH=/opt/powercomm/plugins /opt/powercomm/bin/powercommscada-audit-retention query --input /private/audit/batch-001.json --expected-sha256 <independently-pinned-sha256> --scope project --project-id <actual-project-id> --category network --level warning --limit 50
```

`--scope` 必须明确为 `project`、`instance` 或 `all`：工程范围必须给实际工程 ID；实例仅匹配工程 ID 为空的系统记录；`all` 是显式选择文件内全部范围，其他两种范围不能同时填写工程 ID。此处是已拥有私有文件的主机维护权限，不是给 Web 用户授予实例日志读取权限；不要将命令直接包装成未授权 HTTP 接口。离线读取不回写数据库访问审计，主机侧访问记录按部署要求管理。

可组合精确的 `--action`、`--module-id`、`--actor-id`、`--subject-id`、`--stable-id`、`--outcome`、`--request-id`、`--task-id`、`--command-id`、`--reason-code`、`--source-id`、`--config-revision`，以及共享六类/三等级。时间为原审计发生 UTC，格式必须含毫秒与 Z：`--from-utc` 包含，`--until-utc` 不含；原源采样秒和纳秒保留在详情，不据此重排时间线。

筛选先于每页 1..100 条（默认 50）上限，`--order asc|desc` 按原 uint64 序号排序。返回 JSON 的 `records` 保留原 `event`、`sequence` 和 `payloadSha256`，分类/等级在外层另列；不改写旧摘要，不按当前账号/对象名反推历史。一页最多 2 MiB，不读取其他文件或在线库。输出是安全日志原内容，保存或转交结果须沿用部署侧的访问权限。

有下一页时返回 `nextCursor`，下次使用相同输入、摘要和全部筛选（含页大小/顺序），另加 `--cursor <nextCursor>`。游标绑定归档摘要、筛选和当前编译分类规则摘要；换文件、条件或分类版本必须从第一页重查。`hasMore` 仅说明此文件内匹配记录还有下一页，不证明全实例、其他归档或原维护扫描完整。游标不是签名或授权凭据。

查询只接受输入/摘要和查询参数；显式传数据库、策略、输出或清理操作者参数会失败。反过来，`archive/verify/prune/cycle` 也拒绝查询专用参数，防止把被忽略的查询条件误认为清理范围。原生清理仍仅按已核验归档中的准确记录执行。

响应契约随 Scada 安装到 `share/powercomm/ops/audit-archive-query-response.schema.json`，相邻 `audit-event.schema.json` 提供原载荷规则。详见[回查契约](../../contracts/audit/v1/archive-query.md)。多文件离线合并见下节；当前不提供自动归档索引、旧 NDJSON 目录/数据库包回查、在线混查或 Web 导出授权；归档签名和独立副本仍需另行配置。

## 多归档统一离线回查（2026-11-15 增量）

新增 `query-set`，使用显式固定的清单合并 1..32 份原生 JSON 归档。把待回查归档及清单放到同一私有目录，清单每项填写原来独立固定的摘要，文件名按 ASCII 升序排列；不扫描目录、不按当前文件重算摘要来替代原证据。清单格式如下（展示排版，实际须使用规范紧凑 JSON）：

```json
{
  "schemaVersion": 1,
  "recordType": "auditRetentionSet",
  "targetSha256": "<same-original-target-sha256>",
  "archives": [
    {"archiveFile": "batch-001.json", "archiveSha256": "<original-independent-pin>"},
    {"archiveFile": "batch-002.json", "archiveSha256": "<original-independent-pin>"}
  ]
}
```

只允许 ASCII 单文件名（不含路径，最多 128 字符且以 `.json` 结尾）。清单与原生归档一样采用 UTF-8、对象键排序、无空白/末尾换行的规范 JSON；可用 Python `json.dumps(value, ensure_ascii=False, sort_keys=True, separators=(',', ':')).encode('utf-8')` 生成。清单至多 16 KiB，设为 0600，并把其 SHA-256 独立留存后作为查询固定摘要；后续翻页不得改变该清单。清单不是新的自动目录或数据库实体。

```bash
LD_LIBRARY_PATH=/opt/powercomm/lib QT_PLUGIN_PATH=/opt/powercomm/plugins /opt/powercomm/bin/powercommscada-audit-retention query-set --input /private/audit/set.json --expected-sha256 <independently-pinned-manifest-sha256> --scope project --project-id <actual-project-id> --category network --limit 50
```

筛选、升降序和 `--cursor` 使用方式与 `query` 相同；游标绑定整份清单、全部筛选/页大小/顺序及分类规则，不能与单文件游标混用。每页都重新核验清单及全部归档，任何文件缺失、损坏、权限/链接异常都会失败，不返回部分结果。每文件上限 16 MiB / 1000 条，整组最多 64 MiB / 32000 输入行；每页仍最多 100 条 / 2 MiB。读取特殊文件使用非阻塞打开，FIFO 不会造成输入阶段阻塞。

维护巡检可能多次归档同一原始记录：原序号、稳定 ID 和载荷摘要相同则只返回一次，外层 `archiveSha256s` 保留所有来源摘要，原中文、源时标/纳秒与载荷保持。不同内容占用同一序号、同一稳定 ID 出现在不同序号、重复归档身份或混合数据库目标，一律拒绝整次查询；即使冲突不匹配当前筛选也不能隐藏。

`coverage=listedArchivesOnly` 只表示这份清单内的匹配记录，`hasMore` 只表示下一页；序号有空洞不自动报丢失，核验通过也不证明全量历史完整。目标摘要只绑定数据库地址和库名，不能区分同地址重建的数据库代次，不应合并重建前后的归档。响应只列归档 ID/摘要，不返回主机路径或未筛选记录总数。

Scada 另交付 `audit-archive-set.schema.json` 和 `audit-archive-set-query-response.schema.json`。它仍是已拥有原件的主机离线读取，不授予 Web/IAM 权限、不回写访问审计、不查询在线库或改动工程。完整契约见[多归档回查](../../contracts/audit/v1/archive-set-query.md)。在线目录/冷热统一、授权下载、签名、WORM 和归档副本管理继续单列。

## Web 从回执读取原文（2026-11-15 增量）

需要从日志页回查已移出在线库的原载荷时，可在平台配置显式增加：

```json
"auditArchiveRead": {
  "manifestFile": "/private/scada-archive-read/set.json",
  "manifestSha256": "<independently-pinned-manifest-sha256>"
}
```

这是配置片段，摘要占位符须替换为独立固定的 64 位小写十六进制；不填写该段即停用。只接受这两个字段，路径须为规范绝对路径。服务进程以自己的 OS 身份读取：清单和每份归档须为该用户所有、目录 0700、文件 0600，不允许组/其他用户可读、软硬链接或特殊文件。若维护工作目录属于独立维护用户，应由部署操作者将核验后的原件副本和固定清单放到服务用户的独立私有读取目录，保留原字节/摘要；不要放宽维护目录权限、共享活动投递副本或授予服务账号 DELETE。工具和安装器不自动复制、改所有者、配置或重启服务。

清单仍最多 32 文件 / 64 MiB，必须绑定当前同一 host/port/database 目标；地址别名也应与原归档配置一致。HTTP 不接受路径或清单选择，仅接受当前数据库中的回执序号。界面在归档回执详情显示“查看归档原文”，服务端以当前 `audit.read` 或独立 `audit.instance.read` 复核范围，读取后再次授权并留存访问审计。审计写入失败、回执/原文/源摘要不一致或文件异常时失败，不返回局部成功。查看原文不等于导出授权，不提供归档下载或恢复。

身份 HTTP 响应以 `auditArchiveReadEnabled` 表示部署是否配置，不证明当前文件可读；运行错误会直接显示并留下可归属的失败访问审计。专用文件池容量 2（执行 1 / 等待 1），主机操作预算 60 秒、Web 等待 65 秒；不是最坏物理 I/O 时延承诺。停服会停止受理并排空后再停身份服务；同进程重启恢复受理。当前不自动更新清单，替换清单须独立核验和显式更新配置后按部署流程重启。

完整实例离线副本须另含该私有清单、所有原件和独立摘要；数据库完整包只含在线审计与回执/访问审计。自动目录、在线/归档统一检索、授权归档导出、签名/WORM、副本转存/删除及数据库硬配额仍待实现。API 和原载荷契约见[授权原文回查](../../contracts/audit/v1/archived-receipt-read.md)。


### 协议事件的源端保留

`protocolEventsV1` 的中心事实沿同一审计库、归档和完整备份参与器。Forward 新文件为数据目录内 `protocol-authority-<generation>.db`，v1 独立格式，不混入 SOE、点值或普通转发队列。其 `DurableProtocolQueue::backup` 使用 SQLite 在线一致快照，或先停止 Forward 再复制关闭后的数据库及必要 WAL；不得只复制正在写入的主文件。恢复时核验版本、每条规范JSON及原摘要，再按原事件ID重传，中心重复提交不产生第二条事实。损坏/未知版本拒绝装载，源端诊断降级直接报告，不能靠删除未确认原件恢复健康。

源队列和中心数据库确认独立；内存受理、源端落盘、中心提交是三个状态。达到4096条/16 MiB后保留未确认原件，新记录明确拒绝并报告后续受理缺口；这不是无损无限留存。源采集器/尚未落盘的缺口计数没有掉电保证。此次未增加冷热混查、自动归档目录、转存/删除或其他暂缓能力。
