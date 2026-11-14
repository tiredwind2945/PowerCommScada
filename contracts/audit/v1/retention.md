# Audit retention v1

This is a bounded local deployment-maintenance capability, shared by all three
businesses. It does not expose a new HTTP endpoint or broaden IAM grants.
The application database account remains SELECT/INSERT-only for audit records.
A separately provisioned maintenance account needs SELECT/INSERT/DELETE on the
audit table. No role or grant is installed automatically.

Policy JSON is closed: `schemaVersion:1`, `cleanupEnabled:boolean`,
`categoryDays:{operation,event,security,performance,network,system}` (each an
integer 0..36500; zero means retain indefinitely), `batchLimit` (1..1000),
`minimumArchiveFreeBytes` (integer 0..1099511627776). The longest retention of
all matching categories wins; any zero wins. Unknown actions use system.
Only verified records strictly older than their boundary are eligible.
Legacy records, `audit.retention.*` receipts, and future timestamps are excluded.
Policy changes are host configuration; every cleanup receipt binds the actual
policy and archive digests. There is no online policy editor. Optional Linux host
maintenance supports bounded sweeps and delivered-but-disabled user-systemd
examples; see [maintenance](maintenance.md). No schedule is installed automatically.

Each archive is one canonical JSON file, at most 16 MiB and 1000 records.
It contains schemaVersion, recordType=`auditRetentionArchive`, archiveId (UUID),
targetSha256 (database connection target without username/credentials), capturedAt
(UTC milliseconds), policy, afterSequence, scannedThrough, hasMore, and records.
Records contain sequence (uint64 decimal string), event (canonical audit v1),
payloadSha256. There is no high-water deletion: only these exact records may be
removed. At most batchLimit source records are scanned per invocation; filtered
records still advance scannedThrough. Later commits, including lower sequence
numbers, are picked up by a subsequent sweep starting at zero. A sweep does not
assert snapshot completeness. Private files are fsynced before any cleanup.

`archive` only captures. `verify` is offline and requires an independently saved
SHA-256. `prune` requires the same pin, matching target, the current private policy file with the same policy digest and explicit cleanupEnabled,
unexpired policy eligibility, and verifies every source record under a row lock.
An entire batch commits or rolls back. A concurrent change or missing record
without a matching receipt blocks the entire batch; no raw source is lost.
`cycle` runs one capture/verification batch and, only when enabled, prune.
Failed prune leaves the archive for retry. There is no automatic archive removal.

For each removed record a permanent `audit.retention.record` audit receipt is
inserted in the same transaction. Its stable ID is SHA-256 of
`powercomm.audit.retired.v1:` + original stable ID. It keeps original project scope,
original stable ID as subjectId (subjectType=`audit`), retiredSequence, retiredPayloadSha256,
archiveSha256 and retentionPolicySha256. The occurrence time is cleanup time.
Receipts cannot themselves be retired. The shared append infrastructure checks
this reserved identity: identical retry returns the original sequence without
restoring the payload; different content is rejected.
This idempotent ACK belongs only to the observation-delivery repository. The
business-transaction append helper rejects a retired identity with Conflict;
it must never let a second business mutation commit on an old audit identity.
These receipts are existing
audit entities and use the existing full-backup participant and v1/v2 safe-detail
contracts. Ordinary project imports continue to discard audit history.

This retires payloads, not all evidence or table rows. Permanent receipts consume
space. It does not promise a hard database byte quota, immediate physical file
shrinkage, DBA-proof integrity, WORM, or proof that an archive has external replicas.
Archive access is an OS maintenance privilege; archived content is not published
through the business UI. Linux private-file durability is supported; Windows
maintenance is explicitly unavailable until equivalent ACL/durability validation.

`query` provides [verified offline lookup](archive-query.md) of one such archive,
without database credentials or writes. Its explicit scope is a host-side filter,
not IAM authorization. Original payloads remain verifiable after online retirement.
Query-only options are rejected on archive/verify/prune/cycle; storage or cleanup
options are rejected on query, so ignored arguments cannot imply a cleanup scope.
