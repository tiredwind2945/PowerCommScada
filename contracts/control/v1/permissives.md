# 设备控制许可条件 v1

目标可选 `permissives`，最多4项，角色 remote（远方）、maintenance（检修）、fault（故障）、permit（其他许可），每角色及点位不重复。每项含 pointId、bindingId、sourceGeneration、布尔 expectedValue；全部满足才允许控制。省略或空数组兼容旧模拟配置，不代表已具备设备闭锁。

输入必须是同一设备、同一节点、同一已发布修订下的 IEC104 单点；极性显式配置，不从名称猜测。配置经原草稿 CAS 和发布流程生效，参与命令摘要与审批绑定。原始布尔值比较，禁止整数、枚举、字符串转布尔。

v1 的 `permit` 可带 `automaticOnly: true`，用于同一目标上专属自动场景的运行方式许可。省略时沿用所有命令均需满足的语义。远方、检修和故障许可始终对人工及自动命令生效。运行方式取自独立档位反馈，触发沿仍来自原测点。后台按可信场景执行上下文判断适用范围；读写目标、设备命令及工程包保留原许可字段。

申请、审批、持久发送意图前、发送前、Forward 最终授权挑战均检查当前授权及全部条件。申请人及审批人须有各条件点的 point.read；原 control.request/control.approve 权限继续按同一角色绑定计算。坏质量、测试/替代、陈旧、缺值、断线、来源代次/修订/会话变化拒绝控制。首切片沿用30秒接收新鲜度上限。

失败码：CONTROL_PERMISSIVE_UNAVAILABLE（条件输入不可用）、CONTROL_REMOTE_REQUIRED、CONTROL_MAINTENANCE_BLOCKED、CONTROL_FAULT_BLOCKED、CONTROL_PERMIT_BLOCKED。条件点读取撤权返回 CONTROL_FORBIDDEN。运行目标仅在所有条件点读取授权满足时可见，不返回未授权点的值。

完整备份保留条件；克隆重写逻辑点/来源绑定引用；普通导入与克隆保持目标停用并清除节点。无新表，复用控制目标 JSON 和命令/审计参与器。旧 Forward 严格解析不认识新增字段时拒绝命令，禁止去掉条件重试。

此增量仅实现控制前许可，不实现独立反馈验证、任意表达式、跨节点互锁或现场协议执行。模拟回执仍只能达到 protocol_completed。
