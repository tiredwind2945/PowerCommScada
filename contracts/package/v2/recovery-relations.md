# 恢复来源记录关联校验 v1

本契约补充[来源目录](recovery-source-catalog.md)和[封存来源重开](stored-recovery-source.md)。它校验认证来源中的跨记录事实，不授予业务安装、当前值有效、身份登录、节点信任或激活资格；不增加持久实体、包字段、参与器或 HTTP 动作。

来源目录投影在既有严格 typed 校验之后建立有界的临时摘要事实，所有关系在完整来源结束时核对，与参与器顺序无关：

- `event.inputs` 的 `(projectId,nodeId,streamId,sequence)` 与 `(projectId,nodeId,eventId)` 均唯一。不同流重复 eventId 同样拒绝。
- `history.eventSamples`、`alarm.recoveryRecords` 携带的原始事件，须按前一复合键对应到实际输入，完整原始 JSON 内容摘要须相同，包括值、品质、源时间、接收时间、修订、来源代次及补发标记。仅存在同名点或相同序号不充分；完整输入中缺少该记录时拒绝，不合成事件。
- `history.samples` 的唯一键是 `(projectId,nodeId,instanceId,streamId,sessionEpoch,sequence)`，不包含 pointId。相同序号换点仍属重复。
- 告警恢复边界的全局 ordinal 与 `(projectId,nodeId,anchorId)` 分别唯一。检查点同时核对 ordinal 所属的完整 anchor header、该 anchor 实际包含的规则及其 fingerprint、该规则对应点的完整原始证据；不能分别找到 ordinal 和 anchorId 后就认为二者对应。
- 检查点的 checkpointId 全局唯一，`(anchorOrdinal,ruleId)` 也唯一。保留原始 checkpoint/确认/待延时字节，只读核对，不重新执行告警、通知或设备动作。
- `alarm.recoveryRecords` 的 recordId 全局唯一，ordinal 仍按既有规则严格递增；同一历史恢复记录换 ordinal 或处理时间不能规避唯一性检查。

临时关系只保存带域区分的规范键摘要和内容摘要，不保留解密的原始事件或秘密，不形成逐行规划项，不写明文暂存文件。事实与要求条目合计受 `maximumDistinctReferences`（默认200000）约束，新增项保守计入既有 `maximumMetadataBytes`（默认64MiB）的工作预算；这是读取/校验上限，不是历史容量承诺。超限明确拒绝整次来源，不截断、跳过或输出部分目录。现有对象、引用及流预算继续分别约束。

`finish(...,verifyRequiredRefs=true)` 对来源执行完整关联核对；目标只读盘点的 `false` 模式不把未满足的跨记录要求当作完整来源证明。上传来源规划、SQL隔离读回封存和封存源重新规划共用同一投影器。一次关联失败后投影器不可继续或输出目录。

有效旧来源的公开目录结构和摘要算法保持不变；此前已封存但存在错误关系的来源会在重开时被拒绝，保留原密文及状态。上述源内关联检查不替代目标 SQL collation/唯一键冲突、历史安装幂等、全部告警边界覆盖、机密处理或写入屏障。已有未实施 blocker 和全部 false 安装/执行/激活标记继续保留，不能据此宣布完整恢复完成。
