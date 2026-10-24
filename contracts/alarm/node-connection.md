# 告警来源节点连接观测

GET /api/v1/alarms/states 的每条已授权记录新增可选 `nodeConnection`，旧客户端可忽略。对象严格字段为 `schemaVersion:1`、`status:unknown|connected|disconnected`、`sessionEpoch`（十进制字符串）和 `observedTime`（UTC seconds字符串/nanos数字或null）。unknown仅允许epoch="0"且time=null；其余须非零epoch及有效时间。

这是中心当前进程对认证Forward会话的观测，首次未连接、监听停止/未启用及进程重启均为unknown。只有通过节点身份准入后才记connected，当前会话关闭后记disconnected；旧会话晚到关闭不能覆盖新会话。管理撤销、配置切换及网络断开都可能关闭会话，因此disconnected不等于现场设备或通道故障。观测时间是中心时间，不是设备源时标，也不是离线开始时间的补证。

只随已授权的当前规则返回，不提供节点枚举入口。沿alarm.read同条角色的动作/点范围检查和返回前再授权。connected不证明点值当前或告警消费者同步，原synchronized/indeterminate继续独立计算。此字段不产生告警发生/恢复/确认、不持久化、不触发通知或控制，也不作为恢复检查点或完整备份数据。

## 断开原因增量

`schemaVersion:1` 新增可选 `disconnectReason`，只允许在 disconnected 时出现；缺失表示旧响应未提供原因。取值为 transport_disconnected（传输断开，无法推断网络或对端根因）、protocol_rejected（会话校验拒绝）、session_timeout（会话期限到达）、center_revoked（中心撤销，未进一步分类）、configuration_changed（发布配置刷新）、session_replaced（新认证会话替换）、service_stopped（中心停止）、center_processing_failed（中心消费/持久化或容量处理失败）。枚举由中心代码生成，不接受对端自报。关闭原因首次确定后不被 socket 的后续断开信号覆盖。新会话接管后，旧会话关闭不输出新的断开观测。

这些原因不直接判定设备故障，也不将管理原因当作正常恢复；仍不持久化，不产生离线告警或执行动作。

连接观测现另由后台[共享审计日志](connection-journal.md)异步持久化；本状态字段没有单条落库确认含义，不从日志恢复在线状态。
