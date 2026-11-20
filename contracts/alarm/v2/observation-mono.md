# Observation-monotonic alarm rules and recovery v2

An alarm rule opts in by using rule schema 11, `timingPolicy: "observationMonoV1"`
and `conditionSchemaVersion` for the original condition-family encoding. All
original condition and source fields remain present. The policy and condition
schema are included in the immutable rule fingerprint. Existing rule schemas,
fingerprints, center-steady-clock timers and v1 recovery reports keep their
original meaning; saving or restoring an old rule never upgrades its policy.

The new policy consumes only schema-2 persistent recovery observations and
ordered `clockFence` / `sourceValidity` records from the same node, capture,
monotonic epoch and input FIFO. A fence describes the complete admitted input
source/channel set and links its previous fence. A source-generation or channel
generation change, missing source, unknown validity, overflow, process restart,
fence gap longer than 1000 ms or unproved boundary closes continuity. UTC source,
receive and fence observation times remain evidence for display/audit; they are
never subtracted to decide a delay or silence interval.

Activation/recovery pending state records its target, raw input sequence and
exact monotonic start. Heartbeat state records the exact last valid observation
sequence and monotonic position, plus a separate continuity origin at the first
proved baseline. A baseline without the prior continuous interval starts the
heartbeat watch at that continuity origin; it never relabels the baseline as an
original sample. A timer may complete only on a subsequent
persisted fence or observation within the same proved validity interval. The
decision is made at that actual persisted record, not at an invented wall time.
A fresh snapshot establishes a baseline and never invents offline transitions.
An old checkpoint without these origins is insufficient for a timed recovery.

Same-node combinations and inhibition require the full original dependency
closure under the same policy and epoch. Base rules advance before combinations
for each raw position; combinations preserve the original operand checkpoints.
Unknown operands produce indeterminate state rather than a partial truth value.
An explicitly captured invalid/unknown source produces an exact indeterminate
state and clears pending timers; it is different from a missing record. Reports
separate complete input/rule coverage from determinate/indeterminate state counts.
Channel connection rules use the captured channel state/generation events and
their continuity. Node/center connection loss is reconstructed only where an
original qualifying connection observation exists; center downtime is unknown,
and a later connected snapshot does not fill that interval.

Schema 44 adds `observation_mono_heads` and `observation_mono_boundaries`. The
head is the registered `alarm-observation-mono-v1` live consumer with a complete
same-node rule checkpoint, input next-sequence and row version. A fixed boundary
seals the exact head and source/clock evidence at the existing raw FIFO cursor.
Both are FullBackup participants, retain full original bytes and references,
and are historical evidence on restore, never automatic live authority.

The version-2 isolated operation uses the original fixed checkpoints and exact
raw half-open interval. Installation keeps the existing operation-ID/CAS/
acknowledgement-merge/consumer/receipt/audit transaction and original-ID unknown
reconciliation. It additionally fences the live mono consumer and exact original
head checkpoint. SQL and memory handoff remain separate proofs. Installation
loads stale state and requires fresh synchronized input before current status.
No recovery path calls notifications, sound, controls or scenes.

Raw retention must lock the shared retention guard before any raw/head/operation
lock, enumerate all registered consumers and unfinished fixed intervals, and
save the exact resumable checkpoint with the deleted-prefix baseline in the
same transaction. Missing or uninitialized consumers are blockers. A retained
baseline is a proof of the removed prefix; it cannot convert an unknown old
interval into timed input or revive a previous process epoch.

Limits: 10000 rules per node, complete source/dependency coverage, 128 admitted
sources and channels per clock fence, 64 KiB per original record, 100 records /
1 MiB per batch, and the existing bounded disk/write/FIFO quotas. A limit failure
is explicit evidence loss, never successful prefix recovery.

### 隔离报告 v2

已有恢复接口继续使用固定 operationId / installationId。仅当两端均有 `boundToAnchor=true` 的完整 mono checkpoint 时输出 report.schemaVersion=2：保留原字段，增加 timingPolicy=`observationMonoV1`、knownRuleCount、indeterminateRuleCount 和内部 monoCheckpoint。公开 HTTP 不返回内部检查点，只返回相同策略及计数。`rulesComplete` 在 v2 表示完整输入与确定性状态重建（允许原始证据明确产生 indeterminate），并不把未知状态改为正常；v1 解释保持不变。旧策略规则混入仍明确 blocker，不能被隐式升级。内部完整 mono checkpoint 保留 baselineBoundaryId，零原始来源位置必须关联同 ID 的完整已绑定 capture/snapshot；没有原始观测的快照点不成为历史事件。

新策略组合条件的内部 operand checkpoint 仅归档条件证明：标准 checkpoint 校验封装保留，rowVersion 规范为 1，确认与搁置元数据清空；原始位置、值/品质、计时起点、时钟代次与条件状态完整保留。确认操作不改变输入判定，不能使同一原始发生身份的重建 transition 因操作元数据不同产生冲突。新策略 transition.processedTime 采用触发原记录的 receivedTime / fence.observedTime，仅作原始处理时刻元数据，计时判断仍只减同代次单调纳秒。

### 有界事务追平与安装回执 v2

固定操作的起止边界不随安装变化。若完整 live mono head 已推进，安装在同一事务把固定报告的 end checkpoint 经真实原始 tail 追平至该 head（最多 10000 条 / 8MiB、总转换最多 4096），严格比较当前位置/完整条件证明；缺口、上下文变化、超预算保持阻断。原发生身份的历史转换精确去重（内部条件证据不含 ACK/搁置），与当前 ACK/搁置三方合并、stale runtime、39 consumer、44完整stale checkpoint、安装回执及审计同 COMMIT。此路径没有 live observer。

内部 installation.schemaVersion=2 保留原字段，另含 monoCheckpoint、catchUpFromSequence、catchUpInputSha256；公开 HTTP 不含检查点和内部摘要，仅增加 installedThroughSequence（十进制字符串）与 coveredTailInputCount（整数）。原 schema1 解释不变。schema2 consumerNextSequence 表示该次有完整固定基线和追平证明的目标位置，不声称任意更早未选择区间也已重建。已完成 SQL 后任何装载/读回失败按原 installationId 查证，不能报告普通409或允许换新 ID。成功安装也主动关闭旧节点会话请求新的可信快照，liveCurrent 在该快照前为 false。

新 schema2 报告 `inputSha256` 和安装 `catchUpInputSha256` 使用同一有序输入承诺：按原 sequence 升序，将每条的 compact JSON `{sequence,recordSha256,recordBytes}`（三个值均为字符串，SHA256为小写64位hex，长度为原 canonical record 字节数）追加一个实际 LF 字节，再连续 SHA256。JSON 使用 Qt canonical 键序（recordBytes、recordSha256、sequence）。完整原文或已验证归档 leaf 可重算承诺；leaf 不能进入重建器。schema1 摘要保持原 canonical record 加 LF 的旧算法。
