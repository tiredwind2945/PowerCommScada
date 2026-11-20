# Alarm isolated event recovery v1

本增量使用既有持久 `EventBatch` 原始输入和独立 `alarm-events-v1` 消费位置，生成隔离历史证据。它不安装当前运行状态，不改变人工确认，不发送通知、声音或设备动作，也不升级 Forward 的 `locallyPersisted` 或 `received` 确认等级。

## 记录

记录携带 `schemaVersion=1`、稳定 `recordId`、`projectId/nodeId/streamId`、原 `sequence`、`configRevision`、`pointId`、原始 `event`、独立 `processedTime` 和 `complete=false`。`kind=transition` 附带 `transition=activated|recovered`、完整原规则、规则指纹及 `occurrenceId`；`kind=gap` 附带缺口码及可用的原规则。没有确认动作或执行资格字段。转换和缺口都按源事件身份、原规则指纹和种类生成确定性 ID。

缺口码：`InitialBaselineMissing`、`RuleVersionMissing`、`SourceChanged`、`OldGeneration`、`ReceiveTimeRegression`、`InvalidBindingOrType`、`QualityIndeterminate`、`IncompleteInputBoundary`。现有持久输入没有完整快照、恢复截止边界或可证明的事件前状态，所以重建记录始终不能声明完整恢复。首观测仅建立可确定的历史基线，不补造其之前的激活/恢复；回差内无法确定基线时继续报告缺口。延时仅由连续有效历史观测的接收时间推进，缺质量或边界变化清除待判定计时。

每次至多读取 100 个连续事件、1 MiB 原始输入，历史规则/状态最多 10000 条，检查点最多 64 MiB。输出至多 25600 条记录、64 MiB；超限或损坏输入拒绝推进消费位置。原规则版本缺失作为明确缺口提交；数据库不可读属于可重试失败，不伪装为规则缺失。原规则必须来自对应工程的已发布修订，不能以当前修订代替。

记录和消费位置经同一 Repository 事务提交；位置不超过原始输入连续高水位。失败保留旧位置；结果未知后重新读取检查点，避免重复产生历史。不可变记录保留原值类型、品质和独立源/接收/处理时间。

## 查询

`GET /api/v1/alarms/recovery?projectId=...&pointId=...&afterOrdinal=0&limit=100`，`pointId` 必填。返回 `{schemaVersion:1,projectId,pointId,complete:false,records:[{ordinal,record}],nextAfterOrdinal}`。查询跨已保留原修订，只返回该稳定逻辑点的隔离记录。`ordinal` 和游标是十进制字符串，`limit` 为 1～100；未知/重复参数拒绝。

服务端逐请求核验当前会话及同一角色绑定的 `alarm.read` 与工程/点范围，在查询前和结果返回前重新授权。不得通过不同角色的动作与范围并集获得访问权。响应不缓存，不包含其他点的计数或状态；旧规则版本缺失也不能绕过点范围。该入口复用现有读取动作，不提供重建执行、确认或控制动作。

完整备份增加 `alarm.recoveryRecords` 记录参与器；普通工程导入/克隆验证后丢弃这些历史执行记录。`event.consumerCheckpoints` 接受历史和告警两个消费者，恢复均回到原始输入起点重新验证；保留稳定记录身份消除重复，不能恢复领先水位。记录级参与器不代表完整包任务已交付。
