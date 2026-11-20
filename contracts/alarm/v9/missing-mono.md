# 完整目录下的单调恢复检查点

ObservationMonoCheckpoint schemaVersion 2 在旧字段之外携带 `coverageCatalog`，包含
`catalogSha256` 与完整排序 bindings（与 PointCoverageCatalog 同形）。仅由已验证的
快照 wire v3 建立；目录总来源数仍不超过 128。points/origins 只保存真正观测过的来源。
未观测项不填写值、品质、时间或来源代次。原始 observation/sourceValidity/clockFence v2
保持原字节：其既有全来源 fence 允许 unknown/invalid 且位置为零，不能把缺失项从 fence
或目录中省略。流水序号、Store 水位、单调时钟和 fence 前驱任一缺失仍整体阻断恢复。

对应 observationEvidence schemaVersion 2 增加 catalogSha256；仅该版本允许来源缺首值的
lastPoint=null、lastObservation=null、validity=unknown、condition=indeterminate。状态
检查点版本 9、runtime 记录版本 7。原 v1 证据、状态版本 7/runtime 5 不改变语义或字节。
缺首值及不可用后的首个可信输入只建立该依赖闭包的基线，不产生补偿变位或自动动作；
健康来源的原单调计时继续。真实坏品质仍为 observation，保留原品质规则语义。

边界必须同时核验已发布目录摘要、原始 fence 全来源、真实点与原位置。工程包 envelope
随内部新检查点使用 schemaVersion 2；旧 envelope 1 不重标。恢复后按原 staleInstallation
关闭执行资格。复用现有 JSON/blob 列，无表结构或 Forward SQLite schema 变更；该切片
已覆盖部分可用基线的独立 MySQL 安装、末端失败回滚及同原回执复查；不宣称完整安装
故障矩阵、整库恢复和生产者联合验收完成。
