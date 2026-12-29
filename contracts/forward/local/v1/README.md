# 本机采集转发配置候选 v1

2026-11-19：新增持久草稿与按草稿发布，SQLite 配置库 v1→v2；正式网页一键生效经 draft/publish，兼容 apply 与恢复在服务端也经过同一路径。详见[统一配置生命周期](../../../configuration/v1/README.md)。下文配置载荷 schemaVersion 仍为1，不能与数据库版本混淆。

IEC 104 目标可选 `allowedClientAddresses` 非空 IP 数组；省略沿用旧版无限制行为。限制仅对实际 TCP 来源地址匹配，运行模型使用 schemaVersion 7，并在配置激活后生效。

本目录规定本机采集转发开发候选的规范化配置和接口；完整产品验收尚未完成。顶层为 `schemaVersion: 1` 和 `channels`、`points`、`destinations`、`mappings` 四个数组；每条记录的 `id` 在所属数组内唯一，点引用通道，映射引用点和转发目标。保存按 ID 排序后计算 SHA-256。未知字段拒绝；运行数据不写入配置。采集通道可带可选 pointTable 来源基线，保存原始工程文件及合并证据，见[配置生命周期契约](../../../configuration/v1/README.md)。

首批模型适配 IEC 104 采集：通道 `protocol: iec104`。通道包含 `id`、`name`、`enabled`、设备 `address`、`port`、`commonAddress`、`timeZone`，可包含 `localAddress`、`autoReconnect`、`reconnectIntervalMs` 和 `automaticGeneralInterrogation`。未指定重连间隔时为 20000 毫秒，显式设置仍按该值生效（底层最短 100 毫秒）；总召或启动就绪超时的单通道重试使用相同间隔。点包含 `id`、`channelId`、`name`、`enabled`、`type`（`single_point`、`double_point`、`analog` 或 `counter`）、信息体 `address`、IEC 类型 `typeId` 与 `unit`。

目标 `protocol` 支持 `iec104Server`、`modbusTcpServer` 和 `udpSender`。共同字段为 `id`、`name`、`enabled`、`address`、`port`、`sendMode`、`intervalMs`、`deadband`、`qualityLossPolicy`。IEC 104 目标另支持 `commonAddress`、`timeZone`、`maximumConnections`、`independentSessions` 和 `interrogationEnabled`；Modbus 目标另支持 `defaultUnitId`、`maximumConnections`；UDP 目标另支持 `localAddress`、`localPort`、`payloadProfileId`、`maximumDatagramBytes`、`batchWindowMs`、`maximumPointsPerBatch`、`ackMode`、`ackTimeoutMs`、`maximumRetries`、`maximumPendingBatches`，EV8000 模式另需 `stationId`、`timestampZone` 和 `missingSourceTime`。

映射共同字段为 `id`、`pointId`、`destinationId`、`enabled`、`operation`、`scale` 和 `offset`。IEC 104 映射包含输出 `address`、`typeId`；Modbus 映射包含 `address`、`unitId`、`table`、`valueEncoding`、`registerCount`、`wordOrder` 和 `byteOrder`；UDP 映射包含 `key`，EV8000 模式另含 `monitorIndex`。对于当前协议不会生效的字段一律拒绝。

设备与目标使用不同的 `address` 含义；点与映射的 `address` 为 IEC 104 信息体地址。可省略的默认值由运行模型适配器明确提供；已提供的值必须原样生效，不支持的协议、类型或非默认参数应拒绝而非忽略。单点输入缩放当前没有运行模型支持，非默认缩放必须拒绝。模型必须使用现有 Framework 校验后才可交给运行进程。

备份候选为普通不加密 ZIP，固定两项 `manifest.json` 和 `configuration.json`，仅接受本实现生成的固定结构，上限见本页「本机完整配置字节预算」；清单记录格式、版本、配置字节数和配置摘要。摘要只发现损坏，不证明来源。读取只生成候选配置，不能自行提交或生效。历史工程包不兼容。

本机进程通信候选采用 4 字节大端长度加 UTF-8 JSON 的有界帧；单帧 JSON 上限 1 MiB，`schemaVersion` 为 1，`type`、`requestId` 和 `instanceId` 为非空标识。发送方采用紧凑规范 JSON；接收端拒绝非规范编码、未知协议版本、长度为零和超限帧。大配置须在此帧之上分块，完整模型及源配置摘要由接收端复核；本帧协议不本身提供认证、重组或配置生效语义，须结合私有本机套接字与上层状态机使用。

模型传输候选限定一个活动传输：开始记录传输 ID、正配置代次、配置摘要、模型摘要和模型总字节数；模型上限 256 MiB。分块按从零开始的字节偏移严格顺序提交，每块最多 512 KiB。结束时必须收满并匹配完整模型 SHA-256 才产生候选模型；失败丢弃该次传输。传输 ID 与摘要并不替代本机进程身份、配置权威或接收方运行校验。

本机运行服务候选接收 `status`、`prepareBegin`、`prepareChunk`、`prepareEnd`、`stop`、`activate`；响应使用 `result`，带原请求 ID、运行实例 ID、请求类型、是否成功、代码、当前运行状态及最近运行错误。`prepareBegin` 携带 `transferId`、十进制字符串 `generation`、`configSha256`、`modelSha256`、`totalBytes`；`prepareChunk` 携带传输 ID、数字 `offset` 和规范 Base64 `data`；`prepareEnd` 携带传输 ID。`activate` 携带十进制字符串代次及配置摘要，须匹配已完成校验的候选；只有旧运行已停止时接受。`stop` 的响应可能表示停止中，调用方须查询直至停止后才能提交 SQLite 配置。运行服务不写任何配置快照，连接断开不会终止正在运行的配置。

平台侧候选客户端在专用工作线程串行使用套接字，同一连接绑定首次回复的运行实例 ID。请求超时、断连或无效回复时，标记结果未知并关闭连接，不自动重发可能已生效的停止或激活操作；恢复必须重新连接并先查询运行实例、配置代次及摘要。

本机身份候选仅接受固定 `admin/admin123`，会话令牌随机生成并仅在内存保存摘要；进程重启后全部失效。身份、密码、授权、会话、登录失败次数均不写 SQLite；账号管理与改密不可用。HTTP 层沿用现有安全 Cookie、来源检查、CSRF 和退出语义。

点表解析候选复用现有有界文件读取器，每次最多 2 MiB、10000 条数据行，由调用方明确选择采集通道、工作表和列（名称、地址，以及标识和 IEC 类型）；也可明确要求按通道、地址及类型生成稳定标识，并为整张表指定类型。相同通道内重复的地址和类型、重复标识、缺列与无效行被拒绝。解析只返回内存中的配置候选；保存前单独执行完整运行模型校验。正式采集页的文件检查使用下述共用文件载荷；旧列映射载荷仅供兼容调用。

## 本机 HTTP 和实时接口（开发候选）

启动 `powercommscada-server --forward-local --data-dir <私有绝对目录> --port <内部端口> --origin <HTTPS Origin>`；内部 HTTP 只接受回环监听，`<数据目录>/runtime.sock` 是 Forward 本机端点。HTTPS 和 WSS 由外部受控代理终结。固定账号沿用 `/api/v1/auth/login`、`/api/v1/auth/me`、`/api/v1/auth/logout`，所有下列接口均需有效内存会话，POST 另需精确 Origin 与 `X-CSRF-Token`。账号、密码、角色与会话接口不写库。

- `GET /api/forward-local/v1/configuration`：当前规范化配置、十进制字符串代次及摘要。
- `GET /api/forward-local/v1/status`：已保存状态及运行状态；`GET .../channels?channelId=...` 最多查询 256 个通道。
- `POST .../apply`：JSON `{schemaVersion:1, expectedGeneration:"0", configuration:{...}}`；同内容不重复提交。
- `POST .../retry`：JSON `{schemaVersion:1}`；只重试当前已保存配置。
- `POST .../point-table/parse`：带页面配置、通道、格式、列映射和 Base64 文件的 JSON，仅返回内存候选；原始文件上限 2 MiB。`autoRecognize: true` 复用原工程点表识别器，可选 `ioaStart` 与 `dataEndRow`；此模式不能同时提供明确列映射。兼容解析请求不持久化原件、识别报告或生成工件。正式采集页使用互斥的 `{schemaVersion:1,configuration,channelId,file}` 载荷，`file` 直接遵循[工程文件契约](../../../project/engineering/v1/engineering-input.schema.json)，不再转换列名、丢弃字段或另设映射限制；混用新旧字段拒绝。三业务通过同一函数执行无状态文件检查，响应 `check` 使用[检查回执契约](../../../project/engineering/v1/point-file-check.schema.json#/$defs/fileCheck)，包含原文件 ID/摘要、工作表、表头、样例、排除行、警告及最多 20 条实际行号问题。成功 200 同时返回配置候选，逐行失败 422 携带 `check`；元数据/摘要或配置适配失败不提供可通过的检查回执。明确映射模式沿用工程规则，需要稳定来源编码；自动识别模式沿用原件身份规则。保存与发布仍分别验证配置，不因文件检查通过而自动提交。
  旧 `columns` 载荷与工程文件载荷共用序号、点号连续性规则。两个列名在去除空白后识别，每列独立校验连续递增，允许从 0 起号，问题指向原始行号。
- `GET .../backup`：返回 ZIP；`POST .../backup/preview` 和 `POST .../backup/restore` 接受 `application/zip`，后者需 `X-Expected-Generation`。ZIP 上限与本机配置字节预算联动，恢复整体替换。运行配置 128 MiB、IEC 104 原件与重导资料独立 64 MiB；新版 ZIP 原样保留原件与紧凑基线，版本兼容见[统一配置契约](../../../configuration/v1/README.md)。
- `GET .../points?pointId=...`：最多 256 点的当前值；`GET .../changes?epoch=...&after=...`：读取有序变化。
- `GET .../events?epoch=...&after=...`：读取当前运行期间的有界 SOE 缓冲；游标及保留、溢出、拒绝计数由状态接口的 `buffers` 提供。进程退出或配置切换后不恢复历史事件。
- `GET .../diagnostics`：平台进程有界内存诊断，最多 1024 项并提供丢弃计数。

`/api/forward-local/v1/realtime?pointId=...` 支持 WSS，同一订阅最多 256 点、进程最多 8 个订阅。首帧 `snapshot` 含点值、运行配置代次及摘要、流 epoch 和下一个序号；之后 `changes` 按源端内存队列顺序返回变化，未观测点的当前值为 `null`。进程/配置切换或有界队列发生覆盖时，先发送 `unavailable` 并重新捕获快照；慢客户端超过 512 KiB 排队上限时中止。队列最多 4096 项并有溢出计数，不保证跨进程重启续传。会话在每轮读取时重核，退出后连接关闭。

该接口目前仅作为开发候选：采集模型支持 IEC 104 与下述 IEC 61850 MMS，单点源端非默认倍率尚不支持；Modbus TCP、UDP 目标已有模型预检，真实端点覆盖仍不足。完整故障、长期稳定性、全部协议、安装及浏览器验收未完成。


2026-11-25：正式采集保存的重新导入调用共享工程规划器，文件载荷另带 `reimport:true,resolutions`，成功或需核对时返回 `reimportReport`。来源基线随配置草稿、发布和配置 ZIP 保留。`GET drafts`、显式 `GET draft?draftId=...&includeConfiguration=true`、按 UUID/基础代次/摘要 `POST draft/discard` 及目录 `includeSourceFiles=true` 的边界见[配置契约](../../../configuration/v1/README.md)。它们沿用本机认证及写入屏障，不绕过运行进程核验。


### 控制路由备份包

[control-route-package.schema.json](control-route-package.schema.json) 描述可导出的控制路由数据。
包只包含工程、来源发布代次、路由及摘要，不含主站证书、用户凭据、控制记录或任何投运授权。
导入须再次对照本机已发布目标、重新验证编辑权限，并只能写入草稿；来源代次不覆盖本机代次。
目前这是内部配置仓的文件契约，不代表已对外提供 HTTP 导入或激活接口。

### 独立可信控制入口（回环开发验证）

[control-gateway-request.schema.json](control-gateway-request.schema.json) 定义独立 mTLS 控制请求。
只接受经过当前允许名单登记的证书身份，每条请求都重新核对授权会话。消息不携带可以自报的主体、
项目、审批字段或指令目标地址；只携带稳定的发布点 ID、阶段、参数与关联号。连接内序号从 1 严格
递增，同一个已认证网关的操作 ID 跨重连绑定同一持久化记录，不允许重放为新命令。

回应中的 `accepted` 是预置或撤销被受理，`pending` 是等待执行结果；只有经过核对的下行执行结果
才能生成 `protocol-accepted`，它不代表独立的现场实际值已验证。结果未知不回成功，也不会自动重发。
该入口只绑定本机回环，不透明转发明文 104，也没有生产启动或审批接口。

The separate [loopback control runtime ingress](control-runtime-ingress.md) is opt-in; route publication alone never arms it.

### IEC 61850 MMS 采集

- 采集通道可以使用 `protocol: iec61850`。其中 `mms` 保存 SCL 摘要、IED、接入点、报告及实例、所选测点；`scl` 保存 `name`、`bytes`、`sha256`、`contentBase64`（单文件最多 2 MiB）。原件和选点随配置保存、备份、恢复；发布时重新从原件核验测点和报告。
- MMS 测点使用稳定的 SCL 点位 ID、`mmsReference` 和 `mmsType`，不使用 IEC 104 的采集 IOA 或 TI。测点增删在共享的采集通道模型编辑器里完成。现有转发点维护页可选取单点遥信及短浮点遥测，输出地址独立编号，默认 IEC 104 TI 1 / TI 13。
- `POST /api/forward-local/v1/iec61850/model` 要求会话及 CSRF。载荷包含 `schemaVersion: 1`、`resource`，以及 `channelId`、`mms`（选点预检）或 `ied`、`accessPoint`、`report`、`offset`（分页目录）。预检不修改配置或运行状态。
- 范围仅为 MMS 报告采集和既有目标协议的映射，不含 GOOSE、SV、MMS 服务端转发或 MMS 控制。

### 本机完整配置字节预算

规范化配置 JSON 最大 128 MiB；不改变点数、映射数及运行模型的独立上限。写入请求预留 64 KiB 给 HTTP JSON 外层，请求与配置正文分别核验；ZIP v1 仍为固定两个 STORE 条目，外层最多再用 4 KiB。超过 16 MiB 的写入与备份导出同一时间只接纳一个。草稿总量最多 256 MiB / 16 条，仍只清理已发布或失败草稿。跨过旧版本 64 MiB 上限后，不得用旧二进制直接回滚读取，须保留旧版本可读的配置备份。
备份预检支持请求头 `X-Forward-Backup-Preview: summary`：完整校验后返回 `sha256` 与 `counts`（channels、points、destinations、mappings），不回传点表，另附通道与目标各前 100 条的名称、地址及端口以供核对。未带该请求头时仍返回 V1 的完整 `configuration`。预检不修改 SQLite 或运行配置。

### 本机 SOE 历史与缺口诊断

授权管理员读取 `GET /api/forward-local/v1/status` 时，可得到可选对象 `soeContinuity`。本机私有
运行连接的 `status` 结果使用同名可选字段；旧节点省略字段时表示未提供诊断，不表示无缺口。
对象包含 `storageReady`、`uncleanShutdown`（布尔值）、`oldestRetainedAt` 与 `newestRetainedAt`
（UTC ISO 8601 落盘时间或 null）、`channels`（最多 200 条近期链路异常）。链路条目含
`kind`（`source` 或 `receiver`）、`name`、`interruptedAt`、`resumedAt`（尚未观察到恢复则为 null）；
每通道最多保留当前运行配置下最近一次中断。转发侧恢复只表示该通道有新会话进入传输态，不确认是同一主站。
不包含会话 ID、端点地址或凭据，也不承诺跨运行代次保留链路诊断。历史淘汰和拒收数量沿用 `buffers`。

`GET /api/forward-local/v1/events?epoch=…&after=…` 用 `resumeAfter` 继续按提交顺序读取，不使用高水位
跳页。当前历史位置已淘汰、超过尾部或日志标识改变时返回 HTTP 409 / `RESYNC_REQUIRED`；
存储不可读返回 HTTP 503 / `SOE_STORAGE_UNAVAILABLE`，均不推进游标。本机保留窗口不是装置端
事件完整性证明，也不代表 IEC 104 断线后会自动补发。

点表原件分页预览复用 POST point-table/parse 的 file 形式。可选 preview 遵循 [query](../../../project/engineering/v1/point-file-preview.schema.json#/$defs/query)，与 reimport、resolutions 互斥。此时 check 为同一契约的 page（不含 projectId），configuration 原样返回，不生成或修改配置。
