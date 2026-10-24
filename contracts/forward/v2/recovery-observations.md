# Persistent observation records v2

Capability `recoveryObservationsV2` is separate from v1. It is negotiated only
with `recoveryObservationBoundariesV1` and the complete durable observation writer.
The v1 SOE, point stream and observation protocol remain unchanged.

Schema-2 records keep the v1 stream/context/sequence/storeSequence/monotonicNanos/
point/reason fields and add `fence`. All records in a capture use one record
schema; v1 records are never relabeled as v2. `observation` and `gap` retain their
v1 payload meaning and use `fence: null`. New `clockFence` and `sourceValidity`
kinds use `point: null`, empty reason and a version-1 fence object:

- `observedTime`: the original node UTC observation time, display/audit only.
- `previousSequence`, `previousMonotonicNanos`: the previous durable ordered
  source/clock fence, or both zero for the first one.
- `nodeState`: `running` or `unknown`; no claim about an unobserved center.
- `sources`: complete sorted set of pointId, bindingId, channelId,
  sourceGeneration, lastRawSequence, lastStoreSequence, lastMonotonicNanos and validity
  (`valid`, `invalid`, `unknown`, `baseline`). Zero last-observation position
  requires the explicit full-snapshot baseline proof described below.
- `channels`: complete sorted original channelId/state/generation rows, using
  the existing channel-state vocabulary. Every accepted channel state change
  creates an ordered sourceValidity record; periodic snapshots are not a
  substitute for the change journal.

The writer assigns raw sequence, lastRawSequence and previous-fence links inside its own FIFO; source positions remain in the durable stream head after prefix ACK deletion.
Clock/source records may repeat the last original Store sequence; observations
must strictly advance it. All records must preserve monotonic order. The maximum
fence interval is 1000 ms; the default sampling interval is 250 ms. A missed
interval, unclean restart, queue overflow or inability to persist closes the
capture with the existing explicit gap mechanism. Fence records consume the
same bounded row/byte budget as observations; terminal gap space is reserved.

One capture identity denotes exactly one durable stream and monotonic epoch.
Upgrading an already started schema-1 capture to negotiated schema 2 closes the
old stream with its original schema/context and starts a new captureId and epoch;
both streams remain queued for their own exact durable ACKs. The SOE stream is
independent and is retained. Reconnecting SCADA while the schema-2 producer
continues retains that capture/stream/epoch. Enqueuing creation alone does not
prove a durable capture exists: asynchronous creation failure closes the session,
and the first snapshot/boundary has a total timeout starting with the upgrade.

The snapshot boundary enqueues one final complete source/clock fence at the
frozen Store high water and returns its FIFO cursor only after persistence.
Complete source position references must agree with the frozen original point
snapshot. Both durable boundary acknowledgements remain necessary before live
point increments are released. Batch/receipt envelope schema 2 is accepted only
for v2-capable sessions; exact durable-prefix ACK rules are unchanged.

If the FIFO head contains schema-2 records but the authenticated session did not
negotiate `recoveryObservationsV2`, the observation uploader suspends for that
session with diagnostic `RECOVERY_OBSERVATIONS_V2_NOT_NEGOTIATED`. It retains the
complete original FIFO and accepts no receipt for the unsent prefix. It neither
relabels records as v1 nor repeatedly disconnects the independent current-point
stream. A later v2-capable session can hand off that prefix using its exact
durable ACK. Suspended handoff does not restore invalid capture continuity or
authorize a recovery anchor; a fresh authorized snapshot may establish current
point availability independently.

An `ActivateConfig` accepted against the original authenticated session first
suspends point, event and observation sending, anchor/boundary waits and device
control. Closing the old capture during this controlled configuration change
still invalidates its proof and retains every unacknowledged FIFO record. This
expected invalidation does not close the suspended configuration reply channel:
the same session may receive only the original activation result. It grants no
new current-point or recovery availability; the new committed revision needs a
fresh authenticated handshake and snapshot. Late observation/boundary receipts
from the suspended old stream are ignored without advancing a cursor or deleting
FIFO rows, just as its late point/anchor receipts are ignored. Outside that accepted activation
suspension, an unexpected invalidation of a negotiated v2 capture still closes
the session. Lost results remain subject to original-publication state lookup,
never automatic activation replay.

The authenticated batch envelope names the session's current approved revision;
each immutable record keeps its original capture revision. Published historical
provenance may be verified and its exact raw FIFO prefix persisted under that
original context. Its durable receipt may then acknowledge only that inbox
prefix. If the record revision differs from the authenticated envelope revision,
the handoff does not enqueue live monotonic-alarm work, advance a live consumer,
reinterpret rules, notify or execute an action. It neither rewrites the original
context nor grants a current recovery boundary.

A current raw-observation job can become historical while waiting in the live
FIFO. Only that raw-input job may retire without executing after a successful
project read proves an active project with a nonempty different active revision.
Retirement completes no boundary/install callback, advances no checkpoint and
must not fault the new node session. This exception does not cover database read
failure, missing/inactive project, empty active revision, disabled processing,
current-source rejection, snapshot/boundary capture or installation jobs; those
retain their existing failure gates.

The dedicated SQLite schema migrates 1 to 2 without relabeling old rows or
discarding old captures. Every unclean old capture receives its own schema's
processInterrupted gap before a new v2 capture starts. Stop-copy-restore retains
the database and all sidecars; newer unknown schemas fail closed.

## 冻结快照与旧事件锚的联证

协商 `recoveryObservationsV2` 的新输入使用 `AlarmRecoveryAnchor` schemaVersion 2，原有字段及 `coverage:soeOnly` 保持原事件语义，另加必需 `observationCursor`（与既有边界的六字段 cursor 完全一致）。原 schemaVersion 1 不增加字段。节点等两个专用 writer 的固定 cursor 都返回后才发送 schema2 锚；cursor 的 context 必须匹配工程、节点、修订及 captureId，storeThroughSequence 必须等于 lastStoreSequence。中心在该原始 cursor 与冻结快照同 FIFO 联证后生成新策略检查点；不能以点流序号或中心 steady_clock 代替原始位置。

schema2 锚还携带 `observationBoundaryId`（节点与既有边界一起预分配的稳定 ID）。中心可先持久保存该 ID 的完整计时 capture，状态 `boundToAnchor=false`；其完整原锚、原始 cursor 和检查点在随后 39 边界事务内逐字段相等，才置 `boundToAnchor=true`。未绑定 capture 不成为可选恢复边界，不授安装资格；完整备份仍原样归档此明确的中间证据。

原始来源有效性另有 `baseline` 值：仅在 sourceGeneration>0 且 lastRawSequence/lastStoreSequence/lastMonotonicNanos 全零时使用，表示当前完整冻结快照提供基线值，但没有伪造一条原始观测。该值可在连续 fence 中延续，首个普通时延/静默起点最多从已绑定 baselineBoundaryId 开始；不能推断基线前事件。原始 writer 一旦记录该来源观测，后续 fence 必须指向真实原始位置，不能回退 baseline。完整 checkpoint 对零 origin 必须核同 ID 的完整 snapshot/anchor，leaf 不能替代此证明。

`fence.nodeState=running` 表示原始捕获生产者仍存活并在 Running 或 Degraded 运行；它不表示全部设备/通道连通。通道断线由原始 channels/sourceValidity 单独证明，不能因 ProjectRuntime 降为 Degraded 就抹掉已捕获的断线区间。Stopping/Stopped/Error 等不能产生持续存活证明。

Framework 在真实通道失效时产生的本地坏品质投影仍使当前点流失效，并等待新可信值建立快照。只有当前通道状态/代次、声明绑定和原值/原时标均严格相符、品质仅发生规定本地失效变更时，已启用 schema2 捕获才保持连续时钟；未知输入、无法表示的值变化及连续性损失仍以 gap 终止。持续捕获可用不等于当前完整快照边界可用。
