# Partitioned realtime runtime v1

This is the versioned contract for the 100,000-input, 80-channel realtime-only
runtime. Implementation and acceptance status are recorded separately. Existing
single-stream configurations retain their original behavior.

## Authority and limits

The center freezes a partition plan with the project revision and node artifact.
Only an explicitly published `realtimeOnly` artifact selects this mode. It has no
history, alarm, calculation, control or output configuration. Incoming data cannot
create partitions or redefine point ownership. A node has at most 100,000 inputs,
80 acquisition channels and 128 partitions. Each partition has at most 4,096
points/bindings and belongs to exactly one acquisition channel. Splitting a
channel's data does not create another protocol connection.

The plan includes `schemaVersion: 1`, `mode: realtimeOnly`, `projectId`,
`revisionId`, `nodeId`, `sourceRowVersion` (decimal string), and sorted
`partitions`. Each partition contains `partitionId`, `channelId`, and sorted
`points` (`pointId`, `bindingId`). The SHA-256 of canonical compact JSON is the
plan identity. Stable IDs are retained across revisions for unchanged point and
channel ownership; new points fill existing channel partitions before allocation.
Empty partition identities remain reserved while their channel remains in the
plan. Removed channels are omitted; revision and plan digests fence any identity
reintroduced by a later revision.

## Artifact and transport

The runtime artifact is a canonical manifest plus immutable digest-addressed
model blocks. Blocks contain at most 500 point definitions and fit in a 1 MiB
frame including the transport envelope. They decode through the Framework model
codec and assemble into one typed model, which is validated before activation.
The manifest commits to the plan, ordered block identities, sizes and counts.
Incomplete or corrupt artifacts cannot be prepared or activated. Activation and
unknown-result lookup use the existing publication identity and authorization.

New peers negotiate `runtimeBundleV1` and `partitionedPointStreamV1`. A large
artifact never falls back to the single-stream wire protocol. Every partition
snapshot, delta, receipt and resynchronization message binds project, revision,
node, instance, session epoch, plan digest, partition ID and stream incarnation.
Snapshots use at most 256 points per chunk; deltas at most 1,024 updates and 1 MiB
per frame. Credits include queued and in-flight data, with both per-partition and
node-wide record/byte limits. Receipts acknowledge memory application only.

The partition-data frame begins with the four ASCII bytes `PDP1`, one unsigned
byte containing the length of a stable ASCII partition ID, and the ID itself.
The remaining bytes are the canonical partition envelope. The receiver must
compare this routing prefix to the decoded envelope and the frozen plan; the
prefix by itself never authorizes data or creates a partition. Frame budgets
include this prefix and the four-byte transport length. Barrier acknowledgements
bind the SHA-256 of the entire canonical partition frame, including the prefix.

## State, recovery and isolation

Snapshots install atomically per partition. Sequence gaps and partition resource
exhaustion mark that partition stale and request a new snapshot; unrelated
partitions continue. Invalid authentication, machine revocation and connection
loss invalidate all partitions on that node. Old revision/session/incarnation
callbacks cannot install data or acknowledge a newer stream.

Checkpoints bind the plan digest, revision and partition. Restored values are
always stale until a new authenticated snapshot and continuous tail are installed.
The checkpoint is a current-value cache, not a durable observation receipt.
Initial publication readiness requires every expected partition. Subsequent
partition failures produce degraded status without revoking authorized reads of
healthy partitions. Security graph or publication uncertainty remains fail-closed.

Queries retain existing authorization and point-count budgets. Cross-partition
results bind one revision/plan and include per-partition cursors and per-point
availability; they do not claim a simultaneous physical sample across sources.
