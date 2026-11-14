# Verified offline archive query v1

Linux `powercommscada-audit-retention query` reads one existing retention archive,
at most 16 MiB / 1000 records. It requires the same private-file checks and an
independently pinned archive SHA-256, and validates the entire canonical archive
before returning any row. It performs no SQL, file writes, restore or business
action. It works after the corresponding online payload has been retired.

This is host maintenance access: the operator already owns the private archive.
It is not an HTTP endpoint, business IAM authorization or a grant to browser users.
No public service may call this selector as a substitute for per-request grants.
Receipt-bound authorized HTTP lookup is described in `archived-receipt-read.md`;
general Web cold-archive search and an online archive catalog remain separate capabilities.
For an explicitly pinned offline set of files, see `archive-set-query.md`.
This offline read does not append an access-audit event to the live database;
host access accounting remains the deployment operator's responsibility.

`--scope` is mandatory: `project` requires one exact `--project-id`; `instance`
matches empty project IDs; `all` explicitly selects every scope in this file.
A project ID with either other scope is rejected. Filters are exact, case-sensitive
action, module ID, actor ID, subject ID, stable ID, outcome, request/task/command,
reason, source ID and configuration revision. Category/level use the existing
shared classification catalog. `--from-utc` is inclusive and `--until-utc` exclusive,
using canonical UTC milliseconds (`YYYY-MM-DDTHH:mm:ss.sssZ`). Time means the original
audit occurrence time; source sampled seconds/nanoseconds stay in original details.
Unknown scopes/categories/levels, malformed IDs, invalid ranges or limits fail.

All filters apply before the 1..100 row limit (default 50). Ascending/descending
order uses the original uint64 sequence, never lossy numeric conversion or source
wall-clock sorting. A page returns at most 2 MiB. Response recordType is
`auditRetentionQuery`, schemaVersion=1. Its records contain original sequence,
event and payloadSha256 plus separate derived categories/level. Original payloads
and hashes are not rewritten. No unfiltered totals, current object names or
filesystem paths are returned.

`nextCursor` is an unpadded base64url canonical JSON envelope: schemaVersion=1,
archiveSha256, filterSha256 and lastSequence. It binds the exact archive pin and
all query settings, including limit/order and the compiled classification digest.
It must reference a matching row. Changing any bound setting starts a new query;
cross-file/filter/catalog cursors are refused. Cursor size is at most 768 bytes.
The cursor is not a signed authorization token; it only guards pagination context.

Query-only options are invalid on archive/verify/prune/cycle. Conversely, query
rejects explicit host/port/database/username/password-env/policy/output/after-sequence
and cleanup-actor options. It never silently treats a query filter as a cleanup
restriction. The response contract is `archive-query-response.schema.json`, shipped
in Scada as `audit-archive-query-response.schema.json` beside the audit event schema.

Response metadata includes archiveId, archiveSha256, targetSha256,
classificationSha256, filterSha256, scope, projectId, order, limit, returnedCount,
hasMore and nextCursor. It covers this file's matching records only. An archive's
own hasMore/scannedThrough describe the original maintenance scan, not query
completeness across online and other archived records. A valid hash/pin is content
verification, not WORM, an external signature or proof of archive replication.
