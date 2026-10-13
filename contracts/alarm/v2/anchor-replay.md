# Alarm replay from archived boundary checkpoints v2

`GET /api/v2/alarms/anchor-replay?projectId=...&pointId=...&startOrdinal=...&endOrdinal=...` 为按点授权的只读核对，沿用 v1 四个严格参数与范围/容量；v1 路由、响应和快照核对语义保留。v2 响应 `schemaVersion=2`，始终 `coverage=soeOnly, complete=false, installable=false`。

统一会话 Cookie 使用 `Path=/api` 覆盖两个 API 版本，保留 Secure、HttpOnly 和 SameSite=Strict。登录及成功 `auth/me` 会清除旧 `/api/v1` 同名 Cookie 并设置新路径；退出与无效会话同时清两路径，避免重复 Cookie。旧令牌仍逐次核验服务端状态，不新增缓存授权，重复 Cookie 请求仍拒绝。

SCADA 在同一 AlarmPipeline FIFO 中先提交完整点快照的告警边界，再冻结原规则的完整运行检查点。首次点增量仍等待 anchor ACK。仓储在单一事务中核验生效修订、完整原规则、当前运行行版本/检查点字节和原点证据，再原子保存 anchor、点索引及不可变规则状态；失败没有成功回执。不得事后把最新状态补配到旧 anchor。

`alarmRecoveryCheckpoint` 记录版本为 1，字段为 `schemaVersion,checkpointId,anchorOrdinal,anchor,capturedTime,provenance,runtime`。anchor 使用既有 wire v1；runtime 复用完整 AlarmRuntimeRecord 编码，保留原 active、发生、确认及 pendingActive/pendingSince。`provenance=postBoundary` 表示本次同步后服务端精确基线：现有 prepareBoundary/restoreStale 会清除旧计时，新 pendingSince 可来自快照点原 receivedTime，不能声称断线前计时被保留。记录仅为归档证据，不恢复当前执行资格。

v24 增加归档子实体。`alarm.recoveryCheckpoints` 仅参与 FullBackup，依赖原 anchor、规则和逻辑点；包保存完整 pending/确认原证据，但普通导入/克隆验证后丢弃，备份记录不能进入实时安装入口。v23 旧 anchor 没有规则检查点时，明确 `StateCheckpointMissing`，不查询当前运行表来补造旧证据。

v2 保留 v1 报告的起止点、原规则、输入范围、点证据比较及缺口字段。每个规则结果增加 `startCheckpoint,endCheckpoint,candidateState`：检查点可为空，非空含 `checkpointId,capturedTime,provenance,state`（原完整公开状态）；candidateState 为只读活动/质量/发生/确认/计时摘要，不带实时同步资格或运行行版本。转换的 occurrenceOrigin 新增 `checkpoint`，引用起始归档的实际发生 ID；区间内激活仍为 `event`，稳定转换身份与检查点、原规则和原事件关联。

使用冻结 active 播种零延时回差核对。源/质量/绑定/类型/修订/时钟/序号缺口阻断跨缺口转换。确认只在候选中保留或因新候选发生重置，绝不改写当前人工确认；同一真实发生的两端原确认变化在延时/输入缺口时也独立报告，候选与终点确认不同同样报告，不重放确认操作。checkpoint 来源恢复接受原检查点的稳定发生 ID；event/snapshot 来源仍要求 SHA256 身份。发生 ID 属于不同来源时不能以字符串差异伪称设备状态不一致。

延时规则展示起止真实 pending 状态，保留 `DelayInputCoverageMissing`，首版不据 SOE-only 输入证明延时条件持续成立或计算完整延时过程。回差候选即使与终点一致，也不证明中间普通值/品质完整，不安装当前状态，不推进消费者，不触发声音、通知或设备动作。
