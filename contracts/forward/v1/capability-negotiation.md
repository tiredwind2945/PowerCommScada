# 可选能力按实际宿主协商

中心与纳管 Forward 的 `controlTypedDeviceV2` 仅覆盖已认证的人工单命令 TI50 预置执行。必须同时协商 `controlContextV1`、`controlProtocolV1` 和 `controlProtocolFeedbackV1`，中心 `control.typedProtocolEnabled` 与 Forward `--control-protocol-typed` 分别显式启用，默认关闭，不得从旧能力推断、降级或重发。它不授予上级主站下令权限，也不含直控、系统命令或场景。详见[单设备执行增量](../../control/v2/single-device-execution.md)。

2026-11-14：登记可选 `networkDiagnosticsV1`，依赖已协商的 `channelStateV1` 与 `forwardingStateV1`，用于闭合网络统计字段。中心和节点均核验依赖，单独宣告不启用；PrepareConfig 不能以仅宣告但未协商的此能力通过。Hello 仍至多 32 项；同时启用全部既有控制扩展导致超限时优先省略新的网络诊断能力，保留原控制能力。该能力不代表完整协议事件或可靠源端补传，见[网络日志契约](../../audit/v1/network-observations.md)。

`publicationQuiesceV1` 支持旧采集首值未齐时的单节点受控换版。
中心授权核验后发送 [PublicationQuiesce](publication-quiesce.schema.json)，绑定工程、当前修订、节点会话及原发布任务。节点核对当前会话与配置，停止旧点流、事件和原始观测发送，阻断控制与派生输入后，按相同身份回传 `PublicationQuiesceAck`。同一 TLS 流中确认之后不得再发送旧数据帧；已排队的旧回执不得推进节点持久队列。中心等待旧锚和边界持久回调收口后，重新核验用户授权及草稿来源，再按原任务执行准备、激活和提交。暂停或再次核验失败时关闭会话，重连后按真实状态恢复，不补造首值或边界。激活仍关闭旧捕获并持久记录数据缺口，新修订重新握手和建立真实快照。旧节点未协商此能力时保留原门禁；多节点批次尚不使用此路径。

`controlManagedDirectV1` 是独立的中心授权直控能力。同样依赖上下文、协议、独立反馈三项能力；遥调另需类型化能力。中心 `control.managedDirectEnabled` 和节点 `--control-protocol-managed-direct` 均默认关闭。只允许人工、独立审批、已发布明确配置的 TI45 分合或 TI50 设置，且每条命令只签发一次 `execute` 授权。上级明文监听器不从该能力获得任何命令权限。

沿 v1 的 `ForwardHello.capabilities` 与 `ForwardWelcome.negotiatedCapabilities`，
没有新增线字段或提升确认等级。Hello 是节点声明，不能证明 SCADA 已装配对应宿主。

现有协商扩展为 `iec61850ResourcesV1`、`iec61850DataV1`、
`alarmRecoveryAnchorV1`、`controlSimulationV1`、`controlAutomaticSimulationV1`。Welcome 只返回节点声明与中心
实际支持集合的交集。中心扩展支持默认空；已实现的 v1 协商编解码在节点声明
`capabilityNegotiationV1` 时返回该标记，未声明标记的旧节点仍使用原欢迎形状。
非空扩展集合必须含协商标记且为 Hello 的子集。未知中心扩展配置拒绝，不假装支持；
未知节点扩展不回显。基础节点要求继续按 Hello 准入，必需的上述扩展还必须已经
协商成功，缺失时拒绝会话或准备请求。

告警恢复能力只有在实际持久器与捕获管线装配后才能接受；未装配时不协商，
Forward 不发送 anchor，原始 SOE 持久交接仍继续。模拟控制须显式开启且身份/
控制服务装配；默认关闭不能从节点声明中自动开放。IEC61850 资源与数据能力由
现有编译/运行适配支持决定。能力协商不代替工程版本、来源、权限或控制授权。

宿主能力与持久器仅在停服时配置，当前连接的协商结果冻结，换代须重新认证握手。
未协商而主动发送扩展消息仍拒绝；已协商后持久器失败仍撤销会话，不用假 ACK
跳过失败或清理数据。SOE 仍仅 `locallyPersisted`，点值仍仅 `received`；不存在
新增 `targetCommitted`、完整恢复或现场控制声明。

`controlAutomaticSimulationV1` 表示支持显式 `subjectType=system` 的内部规则主体模拟命令，仍要求 `controlSimulationV1`、当前中心授权及模拟日志开关。不会授权现场协议动作。

2026-10-18：新增可选 `controlContextV1`，仅提供认证会话内的协议控制运行上下文只读查询，不授予执行权限，也不等于协议控制能力。节点与中心须显式协商，具体消息及失效规则见[上下文查询](../../../docs/interfaces/协议控制运行上下文查询.md)与[契约](../../control/v1/protocol-context.schema.json)。

2026-10-18：登记可选 `controlProtocolV1`，用于独立协议命令和分阶段挑战消息。当前仅中心会话和协商检查实现，普通应用/CLI 未宣告该能力；必须与成功的 `controlContextV1` 查询及完整中心授权链路组合，不能以能力名称单独启用现场控制。见[中心会话](../../../docs/interfaces/协议控制中心TLS会话.md)。

2026-10-23：新增可选 `controlProtocolFeedbackV1`，只有与 `controlProtocolV1`、`controlContextV1` 同时协商才允许人工协议命令携带原独立反馈配置及派发基线。中心仍判定反馈，Forward只负责协议执行；旧节点拒绝且不剥离字段降级。具体范围见[协议反馈首范围](../../control/v1/protocol-feedback.md)。

2026-10-23 第二批后续：`controlProtocolSceneV1`允许中心已发布的有限协议场景步骤，仍须原协议/上下文/独立反馈能力，逐选择/执行阶段重新授权。`controlAutomaticProtocolV1`另要求Forward宿主显式automaticProtocolEnabled，默认关闭，只接受带规范场景命令ID的已登记系统主体，不接受普通单命令或设定值。`controlProtocolJournalQueryV1`只读取原日志，`controlProtocolReleaseV1`另要求宿主releaseEnabled并执行双人核查短期挑战，二者互不替代。详见[原日志查证与解除](protocol-control-recovery.md)。

中心部署字段为`control.enabled`、`protocolEnabled`、`automaticProtocolEnabled`、`protocolReleaseEnabled`、`typedProtocolEnabled`，全部默认false。后三项要求protocolEnabled=true，协议开关要求enabled=true，控制基础还要求身份服务和受管Forward入口；字段必须为bool，未知字段或依赖缺失拒绝启动，不返回部分启用配置。Forward协议日志路径必须显式给定，`--control-protocol-automatic`、`--control-protocol-release`和`--control-protocol-typed`为额外默认关闭的布尔选项，均要求受管模式及独立绝对路径协议日志，不能由中心Welcome、工程导入或浏览器请求开启。只读JournalQuery和HTTP查证GET不改日志或中心占用；每次双人解除审批120秒有效，节点短grant至多2秒，证据变化、超时或撤权须重查重批。节点先解除而中心未提交时中心继续封锁；同releaseId新review只查原节点回执后再经最新双人授权收口。

2026-10-21：新增可选channelStateV1。实际宿主使用中心限时只读探测，原Framework/app通道统计经认证会话返回；按已发布工程/修订/输入通道集合校验，迟到旧响应不刷新缓存。单节点总通道超过1024不协商，旧端保持原链路。[契约](channel-state.md)、[接口](../../../docs/interfaces/采集通道当前状态观测.md)。不提供通信事件持久化或通道离线告警。


2026-11-15：新增独立可选 `protocolEventsV1`，只有中心实际装配有界持久写入器、Forward 有可用专用队列时协商。旧端不收新帧。Hello 超过32项时依次省略新网络统计、协议事件能力，保留原控制与数据能力。它不扩权、不确认业务数据，也不暗示设备对时或完整协议报文跟踪。见[协议生命周期事件](protocol-events.md)。

2026-11-15：中心支持集合受服务端已固定业务约束。采集转发不装配告警恢复/原始观测恢复持久器及派生输入服务，故不协商对应扩展；正常 EV8000 输出、原始 SOE 独立持久交接及点流保持。节点收到认证 Welcome 后，未协商 recoveryObservationsV1 时停止可选观测生产，先排空已接纳批次再以既有 captureStopped 缺口封口，保留旧记录，不伪造持久确认；重新启用需建立新的捕获。握手前及未连接时沿用上一已核验的运行策略；进程首次启动未取得中心声明时保持原保守捕获策略。
# 已观测点快照

辅控整节点点流可另行协商 [recoveryPointDisplayV1](recovery-point-display.md)，在原始观测追平前单独接收完整实时显示流。此能力依赖 recoveryObservationBoundariesV1、recoveryObservationsV1 和 alarmRecoveryAnchorV1，独立于显示子集。保留 32 项上限。已有恢复能力时优先给它让出互斥的普通子集快照位置，无法容纳时保留既有必要能力并回到原恢复流程。

可选能力 `pointSnapshotSubsetV1` 仅供采集转发的旧式整节点点流，见 [子集快照契约](point-snapshot-subset.md)。不与告警恢复或原始观测消费能力组合；分区快照仍须完整。

2026-11-19：辅控可协商独立的 [pointDisplaySubsetV1](point-display-subset.md)。已观测子集仅用于实时显示，不替代完整业务快照，不产生恢复锚点或完整检查点。全部首值齐备后沿原完整恢复流程；Hello 容量不足时先省略此新增能力，旧节点保持原门禁。

2026-11-16：新增可选 `largeSingleModelV1`。仅在中心与节点协商成功时允许单体模型超过旧 Framework 的 16 MiB 解码上限；新模型上限 256 MiB、Prepare 帧上限 384 MiB。未协商时中心拒绝发送超旧限模型，节点保留 64 MiB 帧上限。Hello 仍最多 32 项，超限时先省略此新增能力。该能力不表示节点资源充足、发布已成功或备份可恢复。

已应用修订的受管节点可同时启用协议控制、模拟控制和单调原始观测。若按既有顺序省略部分显示快照、大单体工件、网络诊断和协议事件后，Hello 仍超出 32 项，按需再省略空节点状态证明 `configEmptyStateV1` 和首次应用 `configFirstApply`。已应用修订使用 `configStateQuery` 核查，使用 `configReplace` 换版。满配节点若仍超限，完整恢复观测优先于与之互斥的普通子集快照 `pointSnapshotSubsetV1`。控制能力、恢复依赖和 32 项协议上限保持原约定。

2026-12-28：辅控可另行协商 [pointAckPreviewV1](recovery-point-display.md#在线点值确认暂缓)。要求同时协商 recoveryPointPreviewV1 及其全部依赖，原接收确认和传输期限保持不变。已应用修订的恢复节点首先按既有约定省略互斥的普通子集快照。具备全部预览依赖、`configReplace` 和 `configStateQuery` 的节点，如果只需省略空节点证明、再按需省略首次应用就能保留在线预览，可按此顺序腾出名额。否则先撤下在线预览，沿用原有能力取舍。空节点不因在线预览放弃首次应用或空节点证明。
