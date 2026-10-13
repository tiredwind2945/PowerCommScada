# Alarm recovery anchor v1


本提交包含有界 anchor 值类型、归档仓储及按点查询实现。Forward 能力协商、捕获、发送和回执顺序，以及生产告警管线的接线仍由独立实现任务维护；以下载荷与归档规则不构成该运行链路的验收声明。

## 帧与顺序

`AlarmRecoveryAnchor` 严格 JSON：`protocolVersion="1"`、`schemaVersion=1`、`messageType`、`anchorId`、`projectId/nodeId/instanceId/configRevision`、`sessionEpoch`、`pointStreamId/snapshotId/pointNextSequence`、`snapshotChunksSha256`、`eventStreamId/eventReplayFrom/eventNextSequence`、`captureId`、`coverage="soeOnly"`。序号为规范十进制字符串且大于 0，事件范围为 `[eventReplayFrom,eventNextSequence)`，至多 10000 条；摘要为小写 SHA-256 十六进制，ID 为既有有界 ASCII 稳定 ID。


归档仓储保存原快照、已发布点位归属、规则指纹与事件游标映射；记录不安装当前状态，不推进原事件持久确认。单条 anchor 载荷最多 16 KiB，归档快照最多 8 MiB。

## 有范围的查询

`GET /api/v1/alarms/anchors?projectId=...&pointId=...&afterOrdinal=0&limit=100`。使用当前同一角色绑定的 `alarm.read` + 稳定点范围，读取前及返回前重新核验；只返回快照实际包含且属于该节点的目标点。返回 `{schemaVersion:1,projectId,pointId,complete:false,anchors:[{ordinal,anchor,point,ruleFingerprints,receivedNextSequence,consumerNextSequence,inputStatus}],nextAfterOrdinal}`。`inputStatus` 为 `pending` / `covered` / `gap`，消费水位和事件入库水位分别呈现；`covered` 只表示边界前声明输入已持久保留，完整性仍为 false。若 SCADA 已保留输入高水位小于 Forward 起始可补发位置，明确 `gap`，不把快照解释为补齐缺失事件。

完整备份增加 `alarm.recoveryAnchors`，保存边界、快照和原规则映射；普通工程导入/克隆验证后丢弃运行资格，备份仍保持陈旧历史证据，不能恢复会话、源可用性、告警活动执行或控制资格。三库迁移输入同步提供，实库结果只按测试声明。尚无全输入覆盖、隔离状态安装或 `targetCommitted`。
