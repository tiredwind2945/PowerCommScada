# Authorized archived original read v1

`GET /api/v1/iam/audit-archive?schemaVersion=1&projectId=...&auditScope=project|instance&receiptAuditId=...`
reads one original identified by a current, verified `audit.retention.record` receipt.
No client path, manifest, digest, cursor, arbitrary original ID or `all` scope is accepted.
Query keys must be unique and exact; the receipt sequence is a canonical nonzero uint64.

This is the existing audit-read action over cold storage: project reads require
current `audit.read`, instance reads `audit.instance.read`, plus the existing scoped
engineering/diagnostics entry. Every permission is evaluated by the current backend
and its own binding scope. It does not grant export or change any roles. Receipt
lookup is exact within the requested scope; instance records never ride project
anonymous-record compatibility. An unavailable/wrong-scope receipt is 404 after
authorization, without archive metadata.

Deployment may configure `auditArchiveRead` with exactly manifestFile (absolute
private path) and manifestSha256 (independently pinned lowercase SHA-256). Absence
means disabled. This is one fixed offline set, not a public upload, automatic catalog
or persisted business entity. Inputs retain the 32-file/64 MiB set limits and Linux
private-owner/link checks. The set target must match the current configured database.
All files are verified even if unrelated to the receipt. A source archive hash must
match the receipt, as must original stable ID, sequence, project and payload hash.

A dedicated file pool admits at most two operations (one executing, one queued),
separate from authentication/SQL. The identity worker first authorizes and reads
the receipt, then, after file I/O, revalidates the current session, authorization,
receipt and original. Success/failure access audit `audit.archive.read` is committed
with the final receipt/permission check before any original is returned. The audit
records successful server-side lookup, not proof of client delivery. Invalid
sessions cannot be attributed as authenticated access. Failure to
retain access audit fails closed. Final transport authorization-lease guards remain
in force. This is not an execution/restore operation and never reintroduces retired
rows or point/SOE/computed business history.

Success JSON has schemaVersion=1, projectId (current entry context), auditScope,
receiptAuditId, archiveSetSha256, archiveSha256s and original (sequence, event,
payloadSha256). It contains exactly one original and only its contributing hashes,
not the full set's other archive IDs, targets, row totals or filesystem paths.
Original payload/time/nanoseconds and digest remain unchanged. No CSV/download is
provided. HTTP caching is disabled. Missing/disabled/corrupt archives return 503
with a fixed public code; no partial original is returned. A receipt absent from
this configured set returns 404. Audit failures, worker capacity and stopped worker
are 503, revoked sessions 401, permissions 403, malformed input 400.

The shared audit UI offers original lookup only on retention receipts when the
server advertises enabled archive reads and current audit-read actions. Query/
scope/session changes abort and discard stale original responses. An original is
cleared when read permission is lost. The Web validator binds it back to the selected
receipt; it does not treat a client hash computation as a server authorization.
The command uses a 60-second monotonic operation budget (including queue time);
Web timeout is 65 seconds. Deadline/stop checks occur before identity submissions,
between input files and after decoding; physical I/O stalls are not a hard real-time
guarantee. Online/archive mixed searches, catalog maintenance, archive exports, signatures,
WORM, replicas and archive deletion remain separate work.
