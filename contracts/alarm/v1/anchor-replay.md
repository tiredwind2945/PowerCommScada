# Paired alarm anchor replay v1

`GET /api/v1/alarms/anchor-replay?projectId=...&pointId=...&startOrdinal=...&endOrdinal=...` 是按点授权的只读隔离核对。使用当前同一角色绑定的 `alarm.read` 与稳定点范围，查库前及返回前重新核验；两个 ordinal 为规范正十进制字符串且 start < end。不需要当前工程仍生效在原修订，工程必须存在且未禁用。

起始快照对应其 `eventNextSequence` 之前已捕获输入的终点。只重算 `[start.eventNextSequence,end.eventNextSequence)`，不从起始快照倒算此前历史。两个边界必须同工程、点、节点、事件流、捕获代次和原配置修订，原点绑定和原规则指纹集合必须相同；不使用当前规则替换原规则。实例、TLS 会话、点流和快照 ID 可不同：现行 Forward 每次纳管连接生成新 instanceId，运行捕获连续性由持久事件流与未失效的 captureId 约束，不以连接实例代替运行代次。

仓储按工程、目标点及精确 ordinal 读取带摘要的归档证据，私下读取同一事件流的有界连续范围。每次最多 1000 个原输入、8 MiB 输入字节、10000 条原规则、4096 条输出转换和 4 MiB 响应；超限拒绝。查询不写消费者位置、运行态、确认、历史记录或审计，不产生通知或设备动作，不建立新的持久化实体。

返回的领域报告见 [响应 schema](anchor-replay.schema.json)，包括原起止快照、`coverage="soeOnly"`、`complete=false`、`installable=false`、核对停止序号、仅目标点输入计数、点证据比较、每条原规则的基线/候选/终点条件比较、目标点隔离转换、缺口及独立处理时间。`rules[].rule` 保留目标点的完整原条件；`pointComparison={comparison,candidate}` 并列保留候选原值或不可确定的 null。端点证据比较保留类型、原质量、来源代次及源/接收时间；不能把结束快照更新的时标或品质覆盖候选证据。

普通当前值、全部质量变化和延时输入未持久覆盖。即使候选与终点一致，仍不可完整恢复或安装活动执行状态。首版仅重算无延时、无回差的可确定规则；延时计时或回差状态不足分别报告 `DelayStateMissing` / `HysteresisStateMissing`。基线坏质量/不确定、源代次变化、接收时钟回退、绑定/类型错误、修订变化、序号缺口均明确报告；不能跨缺口补造转换。

快照基线只建立隔离现态，不补造激活事件。基线已有异常时，随后恢复的发生身份标记 `occurrenceOrigin="snapshot"`；区间内真实激活标记 `event`。转换 ID 由起始边界、原规则指纹、原事件身份/序号和转换身份稳定生成，重复查询不生成新身份；处理时间不参与去重身份。该报告不包含人工确认，也不会改变它。
