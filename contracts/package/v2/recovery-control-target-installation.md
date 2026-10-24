# 恢复控制目标配置写入验证 v1

后续控制历史增量已将临时写入/读回验证扩至12/35项，见[当前记录](recovery-control-history-installation.md)；下文10项与25项剩余数保留本阶段语境。仍不构成完整恢复提交。

在[告警规则切片](recovery-alarm-rule-installation.md)的同一维护事务增加control.targets，累计10/35项临时写入验证。成功仍强制回滚，不恢复可发送命令、不执行场景、不授予控制或IAM信任。schema35、45表、35参与器及包格式不变。

完整来源与原计划复核后返回ControlTargetSet及control_target_set根摘要；此根摘要使用kind+包内record（不是外层envelope），嵌入control_target动作必须与根一致。revisionRowVersion须与来源修订当前行版本一致，源rowVersion保留。读取目标JSON后核对归属和表行版本，再按实际父修订行版本重建包记录，兼容既有仓储中JSON缓存的旧revisionRowVersion；新增写入保存当前规范领域JSON，不递增父修订或目标版本。

全部预检先于任何业务INSERT。核对同修订设备点绑定、输入绑定/节点、许可/反馈单点类型及同设备绑定、IEC104通道/参数、协议命令公共地址和类型化设定参数来源。启用来源需恰好一个启用输入和启用采集/双向通道；禁用目标仍核对真实来源，允许空节点或unassigned。反馈/许可代次、协议地址、审批要求、精确整数/十进制参数、场景步骤与触发条件保留为配置证据，不视为当前运行证据。

自动场景额外读取受同一元数据预算约束的来源系统主体证据，仅作关系校验，不写IAM表。主体须属于同工程，其原计划不能为冲突/阻断；启用场景还须为来源enabled/internal_rules/scada.rules且无外部节点/通道的主体。报警触发核对同修订规则和点/绑定/节点，数值或布尔触发核对源型。新主体的DisableAndReviewTrust决策继续保留，既有跨身份域/信任/独立IAM复核blocker均不解除；保存配置不恢复主体执行能力。禁用场景仍核对引用，但不要求来源主体启用或已建立内部信任。

配置和系统主体证据继续与目录共享默认64MiB元数据预算，按原记录三倍加每条1024字节计费，失败无部分输出。新增目标集只落本次新修订；已有修订只读保留完全相同目标，不覆盖/补写缺项。固定SQL以revision_id为键保存并逐条读回规范领域值；持续核验原授权、密钥字节、应用停止门禁、期限和取消，任何晚故障回滚全部临时数据。报告增加insertedControlTargets/keptControlTargets，进度增加insertedControlTargets，均按目标集行计数。

新工程仍待启用、activeRevision=NULL，执行/登记/激活资格仍false。控制命令/操作凭证、其余25项、IAM/机密、全局维护、目标幂等、正式提交/登记/代次切换和独立激活继续待实施；当前来源限IEC104，不恢复源generation为当前设备证据。
