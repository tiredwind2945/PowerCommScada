# 恢复告警规则类型化写入验证 v1

后续控制目标增量将当前范围扩为10项，见[控制配置记录](recovery-control-target-installation.md)；下文保留本切片9项的原范围与验证结果。

在[配置文档写入验证](recovery-configuration-installation.md)的同一维护事务中增加 `alarm.rules`，累计9/35项参与器。完整封存源、原计划与当前授权复核后才输出有界规则领域值，仍共享64MiB默认元数据预算。每条规则绑定原 `alarm_rule` 的 kind+完整包记录摘要，以及 `(projectId,revisionId,ruleId)` 决策；不改变包格式、schema35或45表清单。

全部预检先于任何INSERT：规则修订必须来自同一来源工程，每修订不超过256条；点型匹配条件（包括复合条件的源族），绑定ID、通道ID和节点必须一致。当前只接受IEC104来源，整数条件须为11/12/35，浮点条件须为9/10/13/14/21/34/36，质量条件保留源语义；布尔/心跳和双点分别核对单点及双点ASDU。启用规则还要求输入、通道启用且具备有效采集/双向配置，节点不得unassigned。禁用规则仍核对类型与实际来源，允许原unassigned节点和禁用输入/通道，不据此激活规则。MMS工件证据的安装另行实施，不能仅凭协议名放行。

新增规则仅能写入本次新增修订；已有修订只允许内容及行版本完全相同的KeepExisting，不覆盖、不补写缺项。固定SQL分别保存归属列、enabled、rowVersion和不含重复归属字段的条件JSON，读回后重组并通过原领域Codec逐字段比较。规则稳定ID可跨修订复用。写入后逐次核验当前同条grant、实际密钥材料、原期限、取消及真实应用停止门禁；拒写、晚撤权/换钥/取消/异常均回滚此前全部临时写入，成功也强制回滚。

进度增加insertedAlarmRules，报告增加insertedAlarmRules/keptAlarmRules；这些是事务内验证计数。新工程保持待启用、activeRevision=NULL，不装配告警引擎、不重放告警/通知/控制或改变消费者水位。executionEligible、activationEligible、pendingRegistrationComplete仍为false。其余26项、全局维护、IAM/机密、目标幂等、正式登记/存储代次切换和独立激活仍待实施。
