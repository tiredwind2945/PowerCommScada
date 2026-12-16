# 中心转发工程契约 v1

IEC 104 目标可携带 `allowedClientAddresses`，为 1–64 个不重复的具体来源 IP；省略表示旧目标维持原无限制行为，空数组无效。限制按目标独立，在 TCP 接入回调检查，观察到的是 NAT 后的来源地址。含此限制的节点运行模型使用 schemaVersion 7；旧节点应拒绝该模型，不能忽略限制。修改仍须发布生效；IP 过滤不是身份认证。

2026-11-02 历史增量（发送范围已由下文更新）：IEC104 输出地址兼容新增 ASDU 1（无时标单点）、13（无时标短浮点）；执行器支持 1/13/30/36，31/35 仍拒绝生成运行工件。1/13 输入默认生成 1/13 输出，30/36 输入保留带源时标输出。13 与 36 同为实数类型族，允许实数线性变换，禁止整数隐式转换；不补造源时标。高级编辑保留显式选择，已有映射不静默改写。schemaVersion 仍为 1，既有配置保持兼容。

本契约属于 SCADA 正式工程权威，配置经已授权草稿、派生运行工件和既有发布流程部署到本仓 Forward 独立进程。浏览器不访问纳管节点的本地管理 API。保存只改变草稿，不启用网络、不修改 activeRevision、不授权任何控制。

源点选择使用专用只读 `GET /api/v1/forwarding/sources`，同一绑定核验 `forwarding.read + project.edit + point.read` 和工程工作区入口，不要求点位或采集通道写权限。查询包含 projectId/revisionId、limit（1～128，默认64）、afterPointId、nodeId 和 q（点名或ID，最多128字符）。响应携带 revisionRowVersion、nodes、points、nextAfterPointId；每点源状态为 active/disabled/unbound/ambiguous/unsupported，并保留 bindingId/channelId/nodeId/enabled/IOA/typeId 明细，不能把有配置来源描述为在线通信。前后修订与当前授权复核失败不返回混合页。该接口不生成新采集来源、不读取现场实时值。

接口为 `GET/PUT /api/v1/forwarding/draft`、`GET /api/v1/forwarding/published`、`GET /api/v1/forwarding/operations`。快照是 `configuration: {schemaVersion: 2, projectId, destinations, mappings, iec104Ranges}`，读写信封和小回执分别见 `forwarding-api.schema.json`。草稿读取核验同一工程范围角色绑定的 `forwarding.read + project.edit + point.read`；写入和操作查证核验 `forwarding.edit + project.edit + point.read`，Origin/CSRF 和当前会话必须有效，事务提交前重新核验。上述同一绑定还必须具有工程工作区入口权限。已发布读取核验同一绑定的 `forwarding.read + point.read` 及工程或运行工作区入口。不能拼接不同角色的动作、入口和数据范围。

写入携带 `operationId`、`expectedRevisionRowVersion` 和 `expectedConfigurationRowVersion`。旧修订没有配置时 configurationRowVersion 是 `"0"`，持久记录从 1 开始。所有版本为 canonical uint64 十进制字符串。双 CAS、点位与通道引用、正式生效基线和操作审计在同一事务校验并提交。同 actor、operationId 和完整输入重试返回原回执；更改输入或 actor 冲突，已提交回执不因后续编辑或发布变成可重复写入。提交结果未知保留原 operationId 查证，不生成新 ID 自动重发。保存后权限变化不能披露回执，响应仍须明确为结果未知。

配置最多 2 MiB、100 个去向、4096 行映射、单去向 2048 行。各对象 stable ID 为 1～64 个 ASCII 字符（首字母或数字，其余字母/数字/`_.:-`）；未知字段、浮点 NaN/Infinity、未知协议与 ASDU 类型一律拒绝。

去向包含稳定 destinationId、名称、执行 nodeId、enabled、类型化协议设置、qualityLossPolicy 和发送策略。协议仅为 IEC104 Server、ModbusTCP Server、UDP Sender。IEC104 不接受控制 ASDU，时钟同步关闭；Modbus 写策略固定 reject；UDP profile 可选择原有 powercomm.point.v1 或显式 ev8000.point.v1。禁用去向 nodeId 可为空，普通导入关闭去向和映射并清空节点分配，必须另行授权发布。

映射只引用既有逻辑点，不创建第二个采集来源。保存始终核验源点存在、expectedPointType 和协议地址相容；同时启用的映射/去向要求唯一已启用 IEC104 输入来源、启用采集通道和同节点归属。支持 single_point/double_point/analog；counter 仅支持 IEC 104 到 IEC 104 直接映射。direct 保持源值类型；scaleOffset 仅用于 real Analog，禁止整数来源强制转 double；boolInvert 仅用于 single_point；双点保持 0～3 原语义。

IEC 104 输出支持单点 TI 1/30、双点 TI 3/31、标度有符号 int16 TI 11/35、短浮点 TI 13/36、累计量 BCR 有符号 int32 TI 15/37（输出 IOA 从 1 开始）。新增类型需要带类型化监视能力的配套 Framework；旧 SDK 明确拒绝生成运行工件。TI 31/35/37 要求相同带 CP56 源类型和有效源时标，不借接收时间补值。MMS 双点可转无时标 TI 3；未证明可无损压缩到 int16 的 MMS 或计算整数，不允许转为 TI 11/35。累计量保留 BCR 的序号、进位、调整、无效位及有符号值，只支持自发上送和只读累计量召唤，不执行冻结或清零；累计量不混入总召。ASDU 36 编码为 Float32；线性变换结果可能按该协议精度舍入，保留 Float64 数值编码可选 UDP 原生载荷或 Modbus Float64。Modbus 地址按 unit/table/register 区间拒绝重叠，类型和寄存器数必须一致，单点为 Boolean、双点为 UInt16、整数 Analog 为 Int16/Int32、real Analog 为 Float64；双点不能编码为 Boolean。Modbus 无质量与时标字段，质量损失策略必须明确，默认 reject 可保存草稿但禁止生成运行工件，选择 allowWithDiagnostic 后才允许生成，不能宣称无损转发。框架进程内映射保留源时标和质量对象，接收时间独立记录；线上发送仍受目标协议的编码能力约束。

UDP `powercomm.point.v1` 当前编码 bool/int64/float64 值、数据质量 validity/11 个标志/原始质量码，以及可选源时标的种类和毫秒值。它不编码完整 TimeQuality（夏令时、时钟故障/未同步、闰秒、accuracy 和原始时间质量码等）、原始 precisionBits、源接收时间或业务点类别；解码后时标精度设置为固定值。缺失源时标以 kind=0 表达，原生 codec 拒绝显式无效时标，不用接收时间补造源时标。双点保持 int64 的 0～3 数值，双点类别由工程 `expectedPointType` 约定，报文自身不携带该业务类型。`qualityLossPolicy` 复用 Framework 的数据质量策略，不代表这些时间元数据细节可以完整往返；本切片不改写或分叉外部 profile，也不宣称 UDP 保存完整中心点语义。

运行工件通过外部 Framework/app 原生 channel、point、DataOutput binding、mappingGroup 和 forwardRule 投影。派生对象 ID 使用 `fw-<kind>-<SHA256 前40位>`，摘要包含工程、去向、映射或源通道身份，生成时校验与所有输入 ID 无碰撞。多源通道按去向/源通道分组。禁止输出回写源点、重复输出地址、多个写入源、采集/输出端点闭环、跨节点源与任何直接控制通路。

发送策略为 onChange/everyUpdate/periodic/changeOrPeriodic，周期 100～86400000 ms，死区有限非负。onChange 依据数据质量和值/死区判定；同值、同数据质量只有源时标变化时不触发输出，需选择 everyUpdate、periodic 或 changeOrPeriodic 的周期触发。状态类点死区固定为 0，目标死区只作用于模拟量。首切片 `durable` 固定 false；原生 Forward 的持久队列能力需通过中心逐目标恢复验收后再装配，不以此开关宣称持久送达。普通数据输出策略不提供完整 SOE 逐事件送达保证，SOE、控制回执和审计仍经各自专用交接边界处理。完整运行模型原有点数及字节预算包括派生输出点，不能借转发配置绕过容量上限。

工程包记录编解码为当前切片的一部分；并不代表完整工程包导入/导出任务已交付。操作回执只作完整备份证据，不在普通工程导入/克隆后安装为新的成功执行结果。SanitizedTemplate 当前不支持。

派生增量：mapping可选sourceKind=acquired|calculated；缺省与旧包为acquired，canonical省略默认。calculated仅引用同工程冻结计算定义与无协议输入的逻辑点，沿scadaDerivedInputs/derivedPointInputV1短租约接纳，禁止durable。引用修改、包导出与克隆必须同时闭合计算定义。


### EV8000 巡视 UDP 点值 profile

`ev8000.point.v1` 是参照 EV8000 数字孪生点值报文的独立候选格式，不是 `powercomm.point.v1`，也不宣称与现场巡视主机兼容。`udpSender` 须显式给出 `stationId`（0～65535）、有效 IANA `timestampZone`、`missingSourceTime`（`reject` 或 `sendTime`）；无源时标时 `sendTime` 使用发送时刻，不能当作源时标。`ackMode` 必须为 `none`、质量损失策略必须为 `allowWithDiagnostic`。逐条 `udpAddress` 仍含稳定 `key`，并须显式指定 `monitorIndex`（0～65535，同去向不得重复）；不能从 IEC 104 IOA 隐式推算。只接受采集单点和模拟量直接映射，不接受双点、计算点或变换。

格式不包含质量，质量不可信的值不能伪装为普通点值；模拟量使用六位小数，有精度舍入，报文投递成功只表示 UDP 已提交，不能证明巡视主机接收。普通工程导入仍关闭去向、清空节点并关闭映射；完整备份按原工程包规则保留配置，均不自动激活。

2026-11-25：源点编号分页可在通道第一页请求 `includeOriginalOrder:true`（明确节点/通道、全部类型、无搜索/已选过滤）。响应新增可选 `originalOrder`，由保存的原件经共同解析器重验，按文件/工作表数据记录顺序给出点序、原行号及稳定点 ID。跨页仍绑定同一修订；缺失、冲突或与当前来源不一致的点不得按地址或分页位置补造顺序。读取与导出沿用原工程授权、Origin/CSRF 和最终版本检查。

平台点维护复用共同的参考插入表单，插入时新点使用参考点的下一号；若已占用，当前通道后续连续同族点号顺延至第一个空号；生效前须同步设备侧点表。创建请求绑定 `referencePointId` 和 `expectedReferenceRowVersion`，服务端在草稿事务及修订 CAS 内核验参考点类型、通道、版本与地址冲突，创建新稳定 ID，既有点标识、绑定标识及其设备/历史/告警/转发引用保持。平台采集点插入到选中行之后，后续行顺延；不跨空号或其他通道重排，也不将人工新点伪称为原件中的数据行。未知提交按原新点 ID 核查。

点维护编号分页支持 `kind=signal|measurement|other`。分别筛选单点或双点遥信、模拟量遥测以及其余采集点类型，使用同一谓词统计与分页。保留通道、文字、修订版本和当前授权核验。

### 辅控、集控的四遥工程配置（仅配置，不下发）

两个业务共用此工程草稿及同一套权限、双 CAS 和保存查证接口。
可选的 `controlPoints` 保存下游 IEC 104 命令点定义：单点分/合 TI45，
或带独立同设备回读的短浮点 TI50。复用控制域的格式、量程与引用校验，
但这些点使用固定的 `forwarding-config-only` 标记且始终停用，不写入控制策略目标集。
`controlMappings` 保存 IEC 104 转发目标与上级命令 IOA、动作、下游目标的对应关系；
点位和去向必须在同一执行节点，分合共地址时必须指向同一个下游点。
每工程最多 2048 个命令点（同一通道、地址与命令类型的分合动作合计为一个点）、4096 条动作记录、8192 条映射；控制方式仍最多 256 个通道。旧快照不带字段时含义不变。保存不发布，不增加监听，
运行节点的发布清单可携带这些映射的工程元数据，但不会据此授权控制，也不改变既有现场控制权限。

完整备份回读保留这两组配置；克隆或跨工程配置导入不带入命令地址及映射，
需要在目标工程按设备和节点重新选择。遥信、遥测及原有控制策略继续使用原接口。
