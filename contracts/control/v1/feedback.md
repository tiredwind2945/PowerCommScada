# 独立反馈 v1

目标可选 feedback：同设备同节点的独立布尔点 pointId/bindingId/sourceGeneration、expectedValue、timeoutMillis（100～30000）。禁止复用控制目标点或绑定。配置进入命令摘要及审批绑定，缺省兼容旧目标。

命令可含 feedbackEvidence：armedAt、protocolCompletedAt、deadline、streamId、baselineSeconds/baselineNanos、sample。派发前持久基线；协议成功后命令保持 sent，reasonCode=CONTROL_FEEDBACK_PENDING；仅后续认证实时增量可形成 sample，快照/补发不参与。反馈时限从派发基线开始，且不超过命令 deadline。早于基线或接收时间未推进的旧样本不匹配；坏质量、流/会话/版本变化、断线或过期终止为 result_unknown，不重发。

当前仅模拟：匹配后为 protocol_completed + CONTROL_SIMULATION_FEEDBACK_MATCHED，不能变为 feedback_verified。独立反馈表明点状态满足预期，不证明模拟命令驱动了物理设备。场景等待核验结束才能执行下一步；失败/未知停止。所有证据沿原命令/审计事务持久，重启等待反馈的 sent 转未知，归档不恢复资格。

sample 保存序号、原布尔值、原接收时间、原源时间（缺失为null）、品质和协议原始质量；目标绑定/代次来自不可变目标，流来自基线。HTTP不接受客户端提交证据。查询需原控制读取授权及反馈点 point.read。完整备份保留证据；克隆重写反馈点/绑定，目标保持停用。

2026-10-23 人工协议执行的新增能力、envelope v3 与 `CONTROL_PROTOCOL_FEEDBACK_MATCHED` 见[协议反馈首范围](protocol-feedback.md)。上文模拟完成状态及历史编码保留，不能把模拟样本解释为协议或物理动作证明。
