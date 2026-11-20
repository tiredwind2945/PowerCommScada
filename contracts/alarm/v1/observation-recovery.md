# Isolated observation recovery v1

This recovery consumes the dedicated persistent observation stream and exact
FIFO boundary mappings; the old SOE-only replay remains a distinct interface.
Both mappings must bind the same project, node, configuration, capture and
monotonic epoch. Their original immutable anchors and complete runtime
checkpoints are verified, with unchanged original rule fingerprints. Input is
the exact contiguous half-open interval between the two observation cursors.

The first reducer covers ordinary single-point, double-point, float/integer
threshold, quality and same-point compound conditions with zero delays, including
inhibition whose complete original ordinary source-rule states are covered.
Delay/silence/connection/cross-point and center-calculated families explicitly
produce blockers. Missing input, capture termination, changed source generation,
time regression, indeterminate rule input or an endpoint differing from the
frozen end snapshot prevents a complete candidate. A current snapshot never
fills an absent input or proves continuity on its own.

Preparation reuses the pure alarm state machine in an isolated copy seeded from
the exact archived original checkpoint, including acknowledgement evidence.
It never calls the live processor, notification observer, controller or scene
engine. Stable transition identities bind the original rule, stream sequence
and starting checkpoint. All report records are explicitly recovery evidence.

A persistent isolated operation binds its stable operation ID to the two
boundary IDs and complete input/rule/report digests. The repository reads the
boundaries, anchors, checkpoints and raw interval within one read-consistent SQL
transaction and persists the report with the operation receipt. Same-operation
retries verify identical evidence; different content conflicts. A COMMIT unknown
closes the connection and must be reconciled on a fresh connection by that same
operation ID. Isolation does not update live alarm states or shared consumer
positions; its output has `installationRequiresCurrentFence=true` and never grants `targetCommitted`.
Current-state installation requires the separately authorized CAS/acknowledgement
merge and realtime fencing operation; this reducer is not an installation permit.

Limits are 10000 rules, 10000 raw observations, 8 MiB raw input and 4096 transitions;
capacity exhaustion fails instead of returning an apparently complete prefix.

Installation locks the operation, current published project, endpoint runtime
rows and raw-stream consumer head in one transaction. It rejects live advancement
past the original endpoint; acknowledgement and shelving changes may merge only
with a proven matching occurrence (rule-scoped shelving remains rule-scoped).
An uncertain acknowledgement namespace conflicts instead of discarding it.
The new stale state rows, immutable installation receipt, alarm-only consumer
watermark and shared audit commit together. The first watermark explicitly
records its starting baseline; later installation intervals must continue it.

The ordered alarm worker fences further input/automation, runs that transaction,
reads back the exact consumer and all runtime bytes and adopts only stale
machines without calling any observer. Only that verified handoff returns
`targetCommitted=true`; `liveCurrent=false` and `requiresFreshSnapshot=true`
remain explicit. An unknown COMMIT or failed memory handoff is resolved using
the same installation ID on a fresh connection. A retry adopts the original
committed receipt and never replays notifications, actions or SQL transitions.

HTTP endpoints under `/api/v1/alarms/observation-recovery` are `POST /prepare`,
`POST /install`, `GET /operation`, `GET /installation` and `GET /boundaries`.
Mutation bodies carry schemaVersion, project/node and stable operation IDs;
prepare also carries both boundary IDs, install carries installationId.
Mutation requires Origin/CSRF and one exact project grant simultaneously
containing `alarm.read`, `alarm.recovery.install` and either `workspace.ops.enter`
or `workspace.engineering.enter`. Queries require an exact project `alarm.read`
grant with that workspace-entry permission in the same binding. Current session, scope stamp and authorization are
checked before work, before SQL commit and at the final outbound fence.
Queries of a durable installation report SQL commit separately from runtime
handoff; the same-ID install retry completes an interrupted handoff.

The HTTP job has one shared 30-second deadline including queueing, repeated
current-session checks and runtime handoff waiting. Expiry closes the authorization
fence; clients reconcile the original operation ID after an uncertain timeout.
