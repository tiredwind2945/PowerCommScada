# 本地管理接口契约

当前已实现的本地管理 v1 接口由以下文件定义：

- [openapi.json](openapi.json)：REST 路径、请求/响应、鉴权与容量限制。
- [events.schema.json](events.schema.json)：`/api/v1/events` WebSocket 通知信封。

接口运行在 `--management-port` 本地管理模式中，与 SCADA 纳管模式互斥。
Forwarder 是配置和运行状态权威；Web 不直接读取 SQLite、服务器文件或协议对象。
契约反映当前实现，后续扩展应同时修改契约、服务、客户端和对应测试；破坏性变化须升级主版本。

## 当前资源

| 资源 | 当前语义 |
| --- | --- |
| `system`、`health/live`、`health/ready` | 服务快照、存活与管理就绪；就绪不等同设备在线 |
| `metrics` | 每秒采样的实际窗口吞吐、累计量与即时内存请求队列积压 |
| `config`、`config/status`、`config/draft`、`config/validate` | 完整工程、轻量配置元信息、带预期修订的草稿保存及预检 |
| `config/apply`、`config/rollback`、`operations/{id}` | 异步全工程停启、失败恢复及操作结果 |
| `config/history` | 已保存的修订历史，分页查询 |
| `channels`、`channels/{id}/commands` | 实际通道分页及启停/重启命令 |
| `points`、`forward-rules` | 点定义/当前值/品质/接收时间及规则记录；点查询支持服务端筛选、排序与分页 |
| `config/iec104-preview` | 有界 CSV 解析与 IEC104 工程预览，不保存或应用 |
| `diagnostics` | 系统、版本、最多 100 条通道/运行日志/审计的诊断 JSON，不含管理令牌 |
| `audit-events`、`logs` | 独立管理审计与持久运行日志；日志保留 2000 条，每秒最多 20 条，并返回本次运行省略数量 |
| `event-queue/status`、`event-queue` | SOE 本地队列状态及只读分页导出，`after` 为全局 queueId |
| `events-ticket`、`events` | 经鉴权的一次性事件票据与 WebSocket 通知 |

普通分页上限 100。成功响应使用 `data`，错误使用包含稳定 `code`、`message`、`resource`、`traceId`
的 `error`。事件重连需重新查询 REST 快照；通知序号不能恢复已丢失状态。
草稿保存不是应用成功，`activeRevision` 与运行状态必须一起查看。空/全禁用工程应用后可为 `ready`。

`GET /config/status` 返回 `GET /config` 中除 `project` 外的全部元信息，保留修订、配置状态、
操作结果和错误。周期状态刷新使用 `/config/status`；工程编辑或导出才读取完整 `/config`。
`/system` 查询也不解析草稿正文。

点查询支持 `q`（id/name 的 Unicode 大小写不敏感字面包含）、`channelId`（任意方向绑定，
包括禁用绑定）、`quality=good|bad|suspect|unobserved`。没有当前值的点为 `unobserved`。
`sort=id|name`、`order=asc|desc`；同名按 id 稳定排序。无排序参数保留工程顺序；指定 sort
时默认 asc，单独指定 order 时默认按 id 排序。

日志查询支持 `q`（resource/message 的相同字面搜索）、`level=info|warning|error`、
`resource`（精确匹配）、`from`/`to`（UTC ISO8601，from 包含、to 不包含边界）。UTC 时间
接受 `Z` 或 `+00:00`，可省略毫秒或使用1至3位毫秒，同时提供时必须满足 from < to。
`sort=time|id`、`order=asc|desc`，默认 id/desc；id 使用数值顺序，同一时刻按 id 排序。
`suppressed` 仍是本次运行全局省略计数。资源只在确认为真实通道 ID 时可作为通道入口。

筛选按 AND 组合，`total` 先统计筛选后的记录数，再应用 offset/limit；翻页不会改变筛选范围。
q 最多128个 Unicode 字符，channelId/resource 为1至128个字符，不接受控制字符。
点和日志查询的未知、重复、超限或非法筛选/排序参数返回 `400 INVALID_QUERY`；分页错误
保持 `400 INVALID_PAGINATION`。URL 参数采用浏览器 `URLSearchParams` 的编码规则，空格可为 `+`，
字面加号须编码为 `%2B`。

`GET /metrics` 使用固定1秒后台采样和目标10秒窗口，不接受查询参数。最多保留12个样本，
速率为累计量差值除以实际单调时长 `elapsedWindowMs`；启动窗口可短于10秒，延迟采样可更长，
不会伪装成固定间隔。累计量与速率对应 `sampledAt`，`sampleAgeMs` 表示样本年龄；反复查询
不推进采样。四项速率为 receivedPointsPerSecond、submittedPointsPerSecond、
receivedBytesPerSecond、sentBytesPerSecond。

`serviceInstanceId` 标识进程，`runtimeEpoch` 在该进程内单调递增；新运行工程、采样通道集合变化
或计数下降重建窗口。通道独立启停和重连保留累计量，失败恢复同一运行实例也保留统计代次。
无工程为 `no-runtime`，空/全禁用工程为 `idle`，两者速率均为 null；启用通道首次单样本为
`warmup`，形成窗口为 `measured`。聚合累计量溢出时 `counterOverflow=true`、状态为 `overflow`，
counters/rates 返回 null，避免整数回绕。累计量保留十进制字符串精度。

点接收量是端点通过通道代次检查后的点事件数，可能包含后续统一点处理拒绝的事件；提交转发量
是协议端点接受 Publish 的次数，不表示远端接收或持久确认。字节量来自协议帧，包含控制帧。
`queue` 是查询时读取的内存请求队列，queued 与 inFlight 共同占用 capacity；utilization 为
二者之和除以启用通道容量总和，零容量为 null。SOE 持久积压继续由 event-queue/status 单独查询。
通道 statistics 附加 queueCapacity、generation、rates、rateStatus、rateWindowMs。
失败、超时、取消和旧值合并存在不同口径，不能相加宣称为互斥的异常总量或网络丢包数。

当前安全机制是单管理员 Bearer 令牌、Host/Origin 校验、同源访问和有界请求/事件连接。
HTTP 只允许回环地址，非回环地址必须使用配置证书的 TLS。WebSocket 使用 30 秒一次性票据，
健康端点无需令牌且不返回业务数据；没有多账号、密码会话或 RBAC。

IEC104 CSV 支持引号和 CRLF，最大 1 MiB/2000 点，TI 为 1 或 13；错误包含数据行号。`acquisitionOnly=true` 时表头为 `id,name,type,inputIoa`，只生成采集通道和输入绑定；省略或 false 时保留原五列表头 `id,name,type,inputIoa,outputIoa` 和双通道行为。预览不修改现有工程。Web 通道/点定义与绑定/转换/组/路由编辑共用 schemaVersion 6 工程正文及既有保存、校验、应用契约，不引入单项资源写接口。复杂工程仍可编辑 JSON。XLSX 追加导入见下；历史指标图尚未提供。

`udpForward=true` 时，传入 `udpRemoteAddress`（IP）、`udpRemotePort`、显式 `stationId`（0–65535），CSV 表头为 `id,name,type,inputIoa,monitorIndex`，巡视索引为 0–65535 且同通道唯一。预览生成的 schemaVersion 6 工程采用专用 `ev8000.point.v1` profile，并通过顶层 `ev8000Outputs` 版本 1 提供每通道站号、时区、缺失源时标策略和按绑定 ID 的显式索引。专用 profile 与扩展必须一一对应；缺失或不完整时校验拒绝，不能降级为通用 UDP。旧通用 UDP profile 与点键不变。校验与应用前仍须显式保存草稿；UDP 发送成功不代表接收方收到。候选报文不含质量，非良好质量拒绝发送；遥测按六位小数舍入，缺少源时标时该快捷配置编码发送时刻。此格式参考 EV8000 数字孪生点值应答，尚须现场对端确认兼容。

## CSV/TSV/XLSX 列映射追加导入

`POST /config/point-imports/inspect` 接收 `fileName`、`format`（csv/tsv）及规范标准 Base64 `contentBase64`，返回服务器解析的列与最多五条样例。原文件须为有效 UTF-8，最大 2 MiB；UTF-8 BOM、引号、CRLF 与引用字段内换行受支持。该入口只读取样例，完整文件检查在任务中进行。

`POST /config/point-imports` 另带 `expectedRevision`、`mapping`、`inputChannelId`、`outputChannelId`，返回 202 任务。必选列为 id/name/type/inputIoa/outputIoa，可选 unit/description；列索引从 0 开始，同一列可复用。采集/转发必须是草稿中的启用 IEC104 Client/Server。只支持 TI=1/13、IOA 0～16777215。PointId 保留原文且非空，不允许覆盖既有 ID；生成绑定 ID 为 `in-`/`out-` + PointId。所选通道相同方向的重复 IOA 包括禁用绑定均被拒绝。

任务 `GET /config/point-imports/{id}` 返回状态、实际扫描字节/记录数、错误统计与完整工程预检结果。`/{id}/rows` 和 `/{id}/errors` 支持普通 offset/limit 分页，每页最多 100。上限为 10000 条数据逻辑记录、64 列、每字段 2048 UTF-16 单元。行号包含表头，表头为 1；错误列从 0 开始，全局错误记录号为 null、列为 null。最多保留 1000 条错误，`errorCount` 与 `errorsTruncated` 报告完整错误数量和截断；错误分页 total 为实际保留数量。原工程关系和未知字段保留，候选完整工程不得超过 8 MiB。有任一错误则整批不可提交。

`POST /{id}/cancel` 协作取消任务，已提交任务返回 409。最多保留 4 个任务，满额优先淘汰最旧终态任务；任务创建后 15 分钟过期，服务重启后未提交任务与报告消失。未知、过期或重启丢失的任务返回 404。任务进度通过 REST 查询，无新增 WebSocket 消息。

`POST /{id}/commit` 接收 `expectedRevision`；仅 ready、无错误且完整预检通过的任务可提交，任务基础修订、请求修订和当前草稿须相同。草稿、来源与 `config.point-import` 审计同事务提交，清除已校验标记；返回 `{job, configuration}`，沿用 `config.draft` 通知。重复提交不会再次追加。此操作只创建草稿，不自动应用；运行工程仍遵循既有独立校验、全工程停启、失败恢复及回滚流程。

`GET /config/import-history` 分页读取已提交来源，跨重启保留文件名/格式/SHA256/字节数、列映射、通道、基础与新修订、预检结果、提交时间和 `single-admin-token` 操作者。该标识不是多账号身份。原文件、失败与取消报告不持久保存；CSV/TSV/XLSX 是现有工程追加入口，固定五列表头的首版 IEC104 工程生成入口继续保持原契约。

### XLSX 选择与单元格边界

`format=xlsx` 使用同一文件请求与任务路径。inspect 不提供 `sheetName` 时只发现 `sheets:[{name,state}]`，`selectedSheet=null`，列和样例为空；`state` 为 visible/hidden/veryHidden。显式提供 `sheetName` 后，按 `headerRow`（默认1、范围1～1000）读取最多五条非空样例；空表头返回空列，允许调整行号。create 必须显式提供两个字段。检查和任务来源在明确选择后保存 sheetName/headerRow；CSV/TSV 请求携带这些字段返回400。

限制为上传归档2MiB、ZIP条目256、工作表32、共享字符串100000、单项展开16MiB及总展开32MiB。只接受标准非加密、无宏、非ZIP64 ZIP（stored/deflate），验证CRC/目录/内部关系，不解压到磁盘、不访问外部资源。支持共享字符串、内联字符串、数字；数字整值如61.0/6.1E1用于TI/IOA时转为61，文本003保持原文。公式、错误、明确日期类型及可识别内置/自定义日期时间样式拒绝；不使用缓存公式值，不应用显示格式。

数据上限沿用10000条非空行/64列/2048 UTF-16字段，空行不形成点记录，预览/错误row为实际Excel行。`progress.phase` 表示archive/workbook/strings/worksheet/rows/complete，bytesRead是原始文件进度，不是解压XML字节。任一单元格或业务预检错误阻止整批提交，任务生命周期、修订与同事务来源/审计语义沿用上述规则。旧XLS、带宏格式、公式计算、超限上传和任务持久恢复仍未实现。

## 与 SCADA 内部协议的区分

SCADA 内部纳管协议的权威 v1 schema 位于本仓 `contracts/forward/v1/`，
与这里的浏览器管理 API 独立。`server/forward/integration/scada/` 已接入 TLS 1.3 认证客户端、Hello/Welcome、
首次 Prepare/Activate、单工程替换/失败恢复、已应用快照恢复和 IEC104 当前值快照/增量。
点流最大声明已提高到兼容 v1 的 1 MiB。浏览器管理 API 不承接纳管工程写入。

SOE 有本地持久队列，事件 ID、流与序号可跨重启恢复。只有可信适配器验证的
`locallyPersisted` / `targetCommitted` 检查点可清理事件；`received` 绝不清理，管理 HTTP 没有确认删除接口。
纳管模式已通过认证 TLS 派发 EventBatch；SCADA 在 MySQL 同一事务保存原始输入、去重及连续水位，
成功后返回 `locallyPersisted`，Forward 验证当前会话与精确水位后清理队列。确认丢失会重发；
这不等于告警/历史/通知消费者已 `targetCommitted`，点值仍采用 `received` 与重连全快照。
当前验收边界见 [纳管/systemd 验收](../../../../docs/forward/acceptance/managed-systemd.md)。

## 规则策略、普通持久转发与存储维护（2026-10-03）

schema 6 转发规则增加可选 `filter` 与 `sendPolicy`。省略时保持值或品质变化发送。
filter.pointIds 是输出 PointId 白名单（空为全部），qualities 为 good/suspect/bad 的非空子集；minimum/maximum 是可选有限数值范围，布尔值不会通过数值范围。过滤作用于原值与派生值，并覆盖恢复同步。
sendPolicy.mode 为 onChange/everyUpdate/periodic/changeOrPeriodic，deadband 为有限非负数，intervalMs 为100～86400000整数，durable 默认为false。死区相对上次成功调度的数字，品质变化绕过死区；everyUpdate 不去重，周期仅使用实际观测的最新值和单调时钟，过滤失败不继续发送旧值。

普通转发持久化使用独立 writer 的 forwarding-authority-代次.db，SQLite WAL/FULL 提交成功后才受理。最多10000记录/64MiB、同配置每目标2000记录；拒绝新记录保留旧记录，不与SOE合并。配置正文规范JSON的SHA256隔离队列，只有准确当前配置重放，旧配置保留；归属代次另隔离数据库。每目标FIFO、一次一条、失败1～30秒退避，重启重试可能重复。IEC104 Server等Active会话才重放；清理依据现有端点成功完成证据（localModelUpdated/protocolSubmitted/protocolConfirmed），不是目标业务持久确认或恰好一次。GET /forward-queue只读诊断容量、当前/隔离数量、失败及完成证据；HTTP无删除或人工确认入口。

GET /storage返回schemaVersion=2、policyRevision、policy、usage、counts、preview、lastMaintenance。
PUT /storage/policy接收expectedDraftRevision/expectedPolicyRevision/policy；POST /storage/maintenance接收同两种修订与confirm=true。策略更新不自动删除，维护重新计算执行时影响并审计，只清理终态历史。保留draft/active/previous/validated、非终态操作和保留导入来源关联修订，故实际revision数可高于revisionCount。SOE和普通转发队列排除。维护前执行有界SQLite PASSIVE检查点并记录busy/logFrames/checkpointedFrames，不执行运行期VACUUM。普通写入保留64MiB低空间保护；维护允许在低空间尝试释放页，不保证立即缩小主数据库文件。

## IEC61850 MMS 本地接入（2026-10-03）

`POST /config/iec61850-resources/inspect` 接收严格 `{fileName,contentBase64}`，返回原件hash资源与IED/AP、值/q/t及RCB目录。
不创建修订；客户端显式写入工程 `iec61850Resources` 后继续草稿CAS、校验、应用。资源单份≤2MiB、最多4份且原件合计≤4MiB，
随修订保存在原有正文事务中，运行时只消费服务端私有快照。DTD/实体、递归/过深/过大模型、未知字段及摘要不符显式拒绝。
目录可能有界截断，完整模型引用的合法性由预检确认。当前只支持标量，任何声明count的SCL数组显式拒绝；展开字符串/DA复制子树预算16MiB。协议字段及枚举保持Framework schema6公开codec；能力限BasicMms。

`POST /channels/{id}/commands` 扩展 `{command:"read",bindingId:"..."}`，仅已生效、启用的IEC61850采集绑定。
202返回accepted/id/bindingId/requestId字符串，不代表完成；完成观察日志和点快照。Read只读值，质量Suspect且无源时标；
连续采集应配置实际RCB报告，报告组合q/t。现有channel.command通知未新增载荷或对端消息。
Server发布成功依据LocalModelUpdated，普通持久转发仍可能重复。

这些字段仅属本地Forwarder工程扩展；Forward v1纳管准备/快照恢复拒绝iec61850Resources，尚未提供跨端SCL资源传输、
61850 SOE、GOOSE/SV或控制命令；详见 `docs/forward/ARCHITECTURE.md`。本地回环MMS验证不等同物理IED、7×24或正式新包验收。


## 队列明确处置与自动历史维护增量（2026-10-03）

`GET /forward-queue/scopes` 和 `/dispositions` 使用 offset/limit，`GET /records` 使用 scope/after/limit。
计数、字节、队列游标保留十进制字符串。原文 Base64 和存储/实际摘要可分页导出；每页最多100条、原文合计1MiB、单条32KiB，
过大损坏原文只导出前缀并标记 exportTruncated，该 scope 不产生可用于删除的水位。分页不是跨页一致性快照。
`POST /forward-queue/dispositions` 必须精确提供 action、scope、expectedWatermark、reason、confirm:true；quarantineHead 另带 channelId。
内容变化、活动 scope 丢弃、有效队首隔离及正在补发记录均拒绝。丢弃不可撤销；隔离保留原文并继续计入容量。
处置及 single-admin-token 专用审计在对应归属 outbox 同事务提交，保留最近1000条；这不是多人审计身份。
`isolatedCount` 为人工隔离记录，旧 `quarantinedCount` 为其他配置 scope 的记录，两者口径不同。

`GET /config/history/{revision}` 返回完整历史工程、原文摘要和规范化 forwardScope；
`POST /config/draft/restore` 核对 revision、expectedDraftRevision、expectedScope，只创建新草稿并清除校验标记。
重新校验和全工程应用后才切换运行配置，恢复不同 scope 不会重绑补发记录。

存储 schema 从2迁移到3，旧九字段 policy 补四项默认值并保留策略版本、数据及既有维护记录。
autoMaintenanceEnabled 默认false，autoMaintenanceIntervalMinutes 为5～1440，autoMaintenanceBatchRows 为10～1000，
lowSpaceWarningMiB 为64～8192。启用后启动/改策略等待完整间隔；到期忙时每分钟重试，按单调时钟调度。
自动清理共享总条数额度、双版本CAS、关系保护与同事务审计；SOE/outbox绝不参与留存删除。
预览及维护保护当前归属每个 outbox scope 的最新匹配历史修订；保护来源读取失败返回503并停止维护。
GET/PUT/POST 存储响应均包含 autoMaintenance 的状态、下次时间、忙跳过数及上次结果；
usage 报告 warningDiskSpace/warningFreeBytes。64MiB硬写保护不变，预警和恢复通知为 storage.warning。
队列处置通知为 forward-queue.disposition；通知只提示重新取REST，不包含原文或令牌。
