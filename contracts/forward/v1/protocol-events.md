# Protocol lifecycle evidence v1

`protocolEventsV1` is optional, negotiated independently of replaceable channel
samples. Old peers receive no new messages. Events contain fixed phase/error
codes only, never endpoint addresses, packets, credentials or free error text.

Forward captures actual Framework channel/operational/subscription and non-point
request callbacks. Automatic IEC104 GI initialization is identified explicitly;
state evidence must not be presented as an independently observed protocol ACK.
TLS events describe the management transport, not field-device TLS. An operation
which the adapter does not expose (currently device time synchronization) is not
invented. Per-point successful Publish/Read and ReportSubmitted are excluded.

Each immutable event has a UUID, boot source UUID, source uint64 sequence, source capture
UTC instant (this is Forward callback time, not an invented device timestamp), project/node/revision/channel/generation, protocol, kind, phase,
fixed reason, request/command/effect/evidence and channel-generation incident UUID.
Source sequence counts attempted records: rejected writes leave a detectable gap.
New capture starts with a capture_started boundary. A later gap event reports
rejected memory/storage admissions; pre-persistence crash gaps remain unknown.

A separate Forward SQLite v1 queue uses FULL synchronous commits, 4096 records /
16 MiB encoded data, 128 pending writes and a 32 MiB database page bound. It never
silently evicts unacknowledged events. Acknowledgement requires exact IDs and
payload hashes from the one outstanding frozen batch. Source callbacks perform
no SQL. Disk failure affects diagnostic health, not data/control dispatch.

ProtocolEventBatch is at most 16 events / 48 KiB, one in flight, at most once per
250 ms. It binds the current admitted node, instance, project and session epoch;
record revisions may be historical within that same registered project/node.
The central independent 1-worker/16-batch budget verifies every record, prepares
stable audit IDs and acknowledges only after every idempotent database commit.
Partial/unknown commits are retried from Forward with identical original events.
A same-ID/different-payload conflict is rejected. No ACK is sent for memory-only
admission. ACK contains batch SHA-256 and exact ordered event IDs; it is accepted
only for the current TLS session and outstanding batch. Invalidation prevents
late completion from acknowledging a replacement session. Retries never execute
protocol commands, restore alarms or create point/SOE/history rows.

The existing audit repository/full-backup/retention participants store the central
facts. Source SQLite is separate from SCADA packages; take its online `backup`
operation, or copy the closed database with its WAL after stopping Forward.
Unknown user_version, integrity/hash failures and altered backups fail closed.
Restoring it can resend already committed UUIDs safely. File name includes the
configuration-authority generation; changing authority never reassigns old data.

Incident association means same boot/project/node/revision/channel/generation, not proven root
cause. Request association is an additional narrower link. A running/recovered
phase does not close an incident or prove remote receipt. Old/offline revisions
remain historical facts and never refresh current runtime state.
