# Forward节点连接中断规则 v6

在既有规则字段上使用 `schemaVersion:6 / kind:nodeConnectionLost`。pointId、bindingId、channelId 是当前工程中已核验的授权锚点，不是虚构遥信；告警对象为该来源的 Forward 认证会话，不宣称现场设备或通道离线。沿用 rule.edit、alarm.read/ack/shelve/export 的同条动作与点范围授权、草稿/发布和既有规则数预算。

必须明确等级；activationDelayMillis 为100～86400000毫秒，recoveryDelayMillis=0，threshold/hysteresis=0。只在本进程已观察同会话 connected 后，transport_disconnected、session_timeout、protocol_rejected 才启动延时。其余管理/中心原因置未知并取消计时，不产生故障或恢复。延时同时检查单调时钟、中心UTC及原行版本；重连取消未完成延时，已有发生在新认证连接时恢复。确认与恢复独立。

规则/检查点/转换携带版本。连接记录的 `connection` 是独立证据：schemaVersion=1、runtimeId（中心进程唯一ID）、sessionEpoch（非零十进制字符串）、connected（布尔）、observedTime（中心UTC seconds字符串/nanos整数）、disconnectReason（连接时空字符串，否则使用既有中心原因枚举）。lastPoint/point 为null；identity 的 instanceId=runtimeId、streamId=node-connection，sequence为中心会话代次，绝非设备点流序号；不造点值、品质或设备源时标。

同既有告警状态/转换Repository事务与审计保存，复用 MySQL 既有表结构与工程包参与器，无新增实体或DDL。旧规则/检查点规范字节不变；v6转换使用独立版本的连接证据编码。完整备份保留原连接证据及确认；克隆仅重写规则引用、不恢复运行发生。重启只读取陈旧发生，不从历史日志重建在线或离线时长，不续跑延时、不补发声音或设备动作。连接规则不参与点流SOE/边界重算，不调用自动动作观察器。完整实例恢复保持原门槛。
