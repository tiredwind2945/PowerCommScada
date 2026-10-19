# 可选能力按实际宿主协商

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
