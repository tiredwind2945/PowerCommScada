# Recoverable observations v1

Current transport requires `recoveryObservationTransportV2` on both peers.
The record schema remains v1 or v2; there is no legacy single-flight fallback.
See [transport v2](../transport-v2/recovery-observations.md).

`recoveryObservationsV1` is an optional, explicitly negotiated capability. It is
independent of the existing SOE stream, `AlarmRecoveryAnchor` and point display
ACKs. Neither an SOE-only anchor nor a current point snapshot proves this stream
complete. Old peers continue their existing paths without claiming recovery.

Each capture has immutable project/node/configuration/capture/monotonic-epoch
identity, a separate persistent stream ID and a sequence beginning at 1. Records
contain the complete existing point-update value/quality/source-time/receive-time
envelope, original store sequence, and monotonic nanoseconds. The queue assigns
the persistent sequence, never a caller. `observation` records include current
values and quality observations; original SOE identity and acknowledgement stay
in the independent SOE queue. `gap` records have an explicit reason and no point.
Every capture begins with a `gap/captureStarted` record: obtaining a trustworthy
baseline is a separate operation, and a fresh capture cannot assert coverage of
an earlier outage. An interrupted capture is durably marked `processInterrupted`
on reopening before a new capture can accept observations. Capacity or storage
failure closes the capture and must never silently discard an observation while
retaining a complete claim. Original acquisition/forwarding may continue.

An observation is durable only after its payload and stream high water commit in
the same SQLite transaction. Queue acceptance is not a durability receipt. The
queue has independent count/byte/pending-request budgets. A gap marker has a
reserved slot outside the ordinary-observation budget. If storage cannot save
even that marker, the capture remains unclean and unavailable; reopening fails
closed until interruption evidence can be persisted. A capture is never resumed
after process restart, source replacement, or monotonic epoch change.

`RecoveryObservationBatch` has the standard v1 authenticated identity envelope,
`sessionEpoch`, `streamId`, and 1..1024 immutable records (maximum 1 MiB). The
center authenticates the current node/session and published provenance before
passing records to its inbox. The inbox atomically deduplicates the exact bytes
and advances the contiguous durable high water. Missing sequence, different
bytes at an existing identity, changed capture identity, or nonmonotonic store/
monotonic positions reject the batch. A retry may overlap an existing prefix.

`RecoveryObservationAck` binds the authenticated current identity, stream,
session, `nextSequence`, and durable `checkpointId`. Level `locallyPersisted`
means only the recoverable inbox transaction committed. It never means alarm
state installation. `targetCommitted` additionally names a consumer and an exact
persisted installation operation; it is forbidden before that operation commits.
ACK loss or COMMIT unknown is resolved by resending/querying the same identities,
not manufacturing new sequence/capture identities or acknowledging receipt.

This first capture/inbox slice has no full-recovery or installable flag. It does
not restore alarm states, acknowledgements, timers or consumer checkpoints and
never produces notification, sound, control, or automatic-scene inputs. Delay,
silence, connection and composite-rule recovery need their explicit continuity
and timer evidence in later capability versions; ordinary observations alone
cannot prove them.

## Exact boundary mapping

`recoveryObservationBoundariesV1` is separately negotiated only when the center
has the raw inbox, the existing alarm anchor/checkpoint persister and the new
boundary-mapping persister. The node must also have an active capture. The first
scope remains the IEC104 sources already eligible for the original anchor.

In the same owner turn that freezes the complete point snapshot, the node queues
a FIFO observation cursor with the original global store-through sequence and
monotonic position. The cursor executes after preceding accepted observation
writes. New source observations remain in the ordinary noncoalescing stream
buffer. `RecoveryObservationBoundary` binds that cursor, the original anchor ID,
point-stream/snapshot identity, chunk digest, capture ID and monotonic epoch.
It follows the original SOE anchor on the same authenticated TLS connection.

The original anchor's existing alarm FIFO captures the committed exact runtime
checkpoints. The center's mapping transaction then verifies the original anchor
bytes and every checkpoint, the raw persistent prefix and the exact tail
position, and atomically saves the immutable mapping. Raw input catching up is
pending, not success: the ingress worker is released between bounded retries.
The first point increment waits for both original anchor and mapping receipts;
the server independently rejects an early increment. A pending mapping cannot
be bypassed by publication or an actual-state query.

The mapping receipt says only `locallyPersisted`. It does not install replayed
states, advance an alarm consumer or grant `targetCommitted`. Mapping and
checkpoint evidence is archived in FullBackup and cannot activate an imported
engineering package. A COMMIT unknown is reconciled by the same boundary ID on
a fresh connection; current-session failure closes the session instead of
inventing a successful receipt.
