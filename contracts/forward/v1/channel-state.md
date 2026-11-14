# 通道当前状态观测 v1

可选能力 `channelStateV1` 经既有 capabilityNegotiationV1 双方交集协商。未协商不发送、不接收。Forward 复用原 Framework/app ChannelManager，不新增采集连接。独立 FORWARD 只链接纯线值定义，不依赖 SCADA 业务。

`ChannelStateBatch`：protocolVersion="1"、schemaVersion=1、messageType、projectId、nodeId、instanceId、sessionEpoch、configRevision、sequence、requestId、sampledTime、channels。epoch/sequence 为非零 canonical uint64 字符串；sampledTime 是 Forward 采样 UTC seconds/nanos，不是故障发生时间。每通道携带 channelId、generation 和 state；generation 是通道运行代次，不是逻辑点 sourceGeneration。state 为 stopped/starting/connecting/initializing/running/disconnected/stopping/error/unavailable；仅 unavailable 允许 generation="0"。不发送协议错误文本、地址或凭据。

每批为同工程当前全部已启用输入通道的显示快照，至多1024通道/256KiB；首范围为IEC104与IEC61850 Client的启用DataInput来源。中心按已发布同工程/修订/节点点绑定核对通道集合，不接受自报工程归属。匹配当前未过期探测的接收序号严格递增，代次不得倒退，旧会话不得覆盖新会话。运行就绪指协议/初始化就绪，不证明点值新鲜、设备健康或控制许可；初次连接失败和管理停止保持原状态，不自动归因现场故障。

中心每2秒发送带随机requestId的ChannelStateRequest，同工程最多一个在途探测，响应须在中心单调时钟2秒期限内到达。Forward收到探测后采样并回显requestId，不主动推送旧快照，不把中间状态变化当作无损事件流。迟到/旧探测响应不刷新证据，也不打断正常点流。中心从探测发起时间计算6秒有效期，扣除响应耗时，避免网络积压使旧样本重新变新；源墙钟不决定新鲜度。切换/撤销会话、激活、状态核查和停服使证据失效。重启无旧实时状态恢复，不补造通信事件、告警或设备动作。

中心当前缓存至多65536条通道记录、每节点至多1024条；容量不足清空该节点当前观测并计数，返回未知，不阻塞原点流。缓存不持久化、无ACK/补发或targetCommitted。完整通信事件、离线告警的发生/确认/恢复、持久重建和现场/容量验收另行实施。

告警当前状态API为授权规则的锚点通道增加可选 channelState。只投影该规则已授权的工程/节点/版本/通道，不返回整批其他通道。current含可信证据、中心receivedTime及剩余单调有效期validForMillis（1～6000ms）；浏览器从请求开始计时扣除传输/展示耗时，到期立即转未知，不依赖轮询刷新。stale保留最近证据并标注expired/session_unavailable/configuration_changed；unknown无证据。该诊断不改变告警判定状态、点质量或控制链路。

2026-11-01：协商 `forwardingStateV1` 后可携带 `runtimeStatistics`，具体字段、权限及容量见 [运行状态与空配置核验](../runtime/v1/运行状态与空配置核验.md)。旧告警通道证据继续剥离统计扩展，未协商时拒绝扩展。

2026-11-14：新增可选 `networkDiagnosticsV1`，须同时协商 `channelStateV1` 和 `forwardingStateV1`。仅扩展每行统计中的封闭 `network` 对象：协议/角色、字节、重连、超时、取消、丢弃、错误计数及固定错误码；不携带地址、报文或自由错误文本。状态和统计来自同次采样；帧超限先省略网络扩展，再沿用统计降级。旧端不接收扩展，未协商扩展仍拒绝。公开运行响应及告警证据剥离该对象，中心独立观察器将已验证样本投影到共用日志。原观测缓存仍不持久化，不新增 Forward 事件 ACK 或离线补发；持久化的是已进入中心日志队列的观测事实。详见[采样网络日志](../../audit/v1/network-observations.md)。
