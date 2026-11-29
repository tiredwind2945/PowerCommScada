# Alarm recovery anchor v1

独立能力 `alarmRecoveryAnchorV1` 经 `capabilityNegotiationV1` 协商后，Forward 可发送 `AlarmRecoveryAnchor`。旧 PointResume/RecoveryBoundary v1 不变。此记录只证明纳管 SOE 捕获与一个可信点值快照的顺序对应，覆盖模式固定 `soeOnly`；不表示所有当前值、质量或延时规则输入齐全，不升级 DataAck，不安装隔离告警状态、不撤销人工确认或触发通知/设备动作。

当前生产能力仅对全 IEC104 输入快照声明；IEC61850 或混合来源沿用既有点流/SOE，不协商此边界。证明范围只包含 Forward 实际接受并捕获的 SOE，不能证明设备没有未上送事件。

中心须实际装配边界持久器与告警捕获管线才协商此能力，不能仅回显 Hello。
未装配时 Forward 不发送 anchor，原始 SOE 仍按原持久确认流程交接；已协商后的
持久失败仍撤销会话。通用宿主集合与停服配置规则见
[实际宿主能力协商](../../forward/v1/capability-negotiation.md)。

## 帧与顺序

`AlarmRecoveryAnchor` 严格 JSON：`protocolVersion="1"`、`schemaVersion=1`、`messageType`、`anchorId`、`projectId/nodeId/instanceId/configRevision`、`sessionEpoch`、`pointStreamId/snapshotId/pointNextSequence`、`snapshotChunksSha256`、`eventStreamId/eventReplayFrom/eventNextSequence`、`captureId`、`coverage="soeOnly"`。序号为规范十进制字符串且大于 0，事件范围为 `[eventReplayFrom,eventNextSequence)`，至多 10000 条；摘要为小写 SHA-256 十六进制，ID 为既有有界 ASCII 稳定 ID。

Forward 由同一 owner 顺序回调先提交纳管 SOE 捕获请求，再更新点流；冻结快照后立即排入 SQLite FIFO 游标读取，后续观测仍进入有界点流缓冲。游标对应已排入捕获请求的持久结果，包含空事件流；投影/入队/提交失败、来源/配置/捕获代次/会话变化取消本边界，不能用状态缓存或普通 probe 代替。快照帧后发送 anchor，首次点值增量等待 anchor 持久回执；事件补发仍按原持久确认交接。

SCADA 只接受当前认证会话、当前认可修订、已协商能力、刚完整安装且尚未推进增量的相同快照/点流/序号/摘要。每个会话每工程至多一个在途边界；异步持久前保留不可变快照，重入/重复 ID 改写/超限拒绝。Repository 存储原快照及原已发布点位归属、规则指纹清单和事件游标映射，重新核验生效修订；失败不发送成功回执。

回执 `AlarmRecoveryAnchorAck` 携带上述会话和工程身份、`anchorId`、`schemaVersion=1/protocolVersion="1"`、`status="locallyPersisted"`。它只确认边界记录可恢复，不确认事件或告警消费者完成。回执身份不符、超时或提交未知须关闭会话后核验。单帧最多 16 KiB；快照沿用当前点流的分块校验、100000 点及检查点 64MiB 上限，不沿用早期 4096 点限制。

持久边界的 `snapshot` 字段最多 8MiB，完整记录最多 64MiB（迁移63扩容数据库列和约束）。归档记录内部 `schemaVersion=1` 保持原始检查点编码；原检查点超过 8MiB 时使用 `schemaVersion=2`，字段集合不变，`snapshot` 为 Qt qCompress 格式（4 字节大端原长度加 zlib 流）的规范 Base64。解压输出不得超过检查点 64MiB，固定缓冲要求原长度、完整流结束和输入消耗全部精确匹配；截断、尾随字节、损坏或越界长度拒绝。解压后仍核验原检查点摘要、完整身份、来源代次与规则。网络 anchor 和 ACK 版本不因此改变。新版本读取旧归档，小记录继续写原版本；包含 v2 记录的备份须由支持该归档版本的软件读取。恢复出的快照始终陈旧，不恢复运行资格。

## 有范围的查询

`GET /api/v1/alarms/anchors?projectId=...&pointId=...&afterOrdinal=0&limit=100`。使用当前同一角色绑定的 `alarm.read` + 稳定点范围，读取前及返回前重新核验；只返回快照实际包含且属于该节点的目标点。返回 `{schemaVersion:1,projectId,pointId,complete:false,anchors:[{ordinal,anchor,point,ruleFingerprints,receivedNextSequence,consumerNextSequence,inputStatus}],nextAfterOrdinal}`。`inputStatus` 为 `pending` / `covered` / `gap`，消费水位和事件入库水位分别呈现；`covered` 只表示边界前声明输入已持久保留，完整性仍为 false。若 SCADA 已保留输入高水位小于 Forward 起始可补发位置，明确 `gap`，不把快照解释为补齐缺失事件。

查询外壳保持 `schemaVersion:1`；每条 `anchor` 原样保留实际 wire 版本，可以是上述严格 v1，或已协商单调观测后的[严格 v2](../../forward/v2/alarm-recovery-anchor.schema.json)。v2 必需增加 `observationBoundaryId` 与六字段 `observationCursor`，不允许未知字段；cursor 的五字段 context 中 `projectId/nodeId/configRevision/captureId` 须逐字段等于原 anchor，`monotonicEpoch`、原始流和边界 ID 均须合法，所有位置须为规范 uint64 字符串，`nextSequence>0`，且 `storeThroughSequence===lastStoreSequence`。缺少、错配或损坏的 v2 证据应拒绝，不能删除新增字段后按 v1 接受。两版本都保持 `coverage=soeOnly`；读取到 v2 不使本查询完整、不授予隔离状态安装资格，恢复仍由独立观测区间接口核验。

完整备份增加 `alarm.recoveryAnchors`，保存边界、快照和原规则映射；普通工程导入/克隆验证后丢弃运行资格，备份仍保持陈旧历史证据，不能恢复会话、源可用性、告警活动执行或控制资格。MySQL 迁移同步提供，实库结果只按测试声明。尚无全输入覆盖、隔离状态安装或 `targetCommitted`。
