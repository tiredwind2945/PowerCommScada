# Verified offline archive set query v1

Linux `powercommscada-audit-retention query-set` reads an explicitly pinned,
immutable manifest of 1..32 native retention archives in the manifest's private
directory. It uses the same scope, exact filters, time bounds, page limits and
original uint64 ordering as `query`. It performs no database connection, writes,
directory discovery, restoration, cleanup or business action. Host ownership is
required; this is not a Web/IAM capability or an access-audit service.

The manifest is canonical compact UTF-8 JSON (sorted object keys, no trailing
newline), at most 16 KiB, with schemaVersion=1, recordType=`auditRetentionSet`,
targetSha256 and archives. Each entry has archiveFile and archiveSha256. Entries
are strictly sorted by filename; filenames are ASCII basenames ending in `.json`,
at most 128 characters, with no directory traversal or absolute paths. Filenames
and hashes are unique. A separate independently retained SHA-256 pins the complete
manifest. These hashes verify content, not an external signature or WORM storage.

Every listed file must pass the existing private owner/mode/link checks, exact
pinned hash and full canonical retention decoder before any filtered page is
returned, including files with no matching records. Each file is at most 16 MiB /
1000 rows; the complete set is at most 64 MiB / 32000 input rows. All archives must
match targetSha256 and have distinct archive IDs. The target digest identifies
the configured database address/name, not a cryptographically proven database
incarnation. Operators must not mix snapshots from a reset/recreated database.

Overlapping maintenance sweeps may contain the same original row. Equal sequence,
stable ID and payload hash are deduplicated, with all source archive hashes kept
as provenance. A reused sequence with different content or one stable ID at
different sequences fails the whole query, even outside the selected scope/time.
No last-writer-wins merge is permitted.

The response is schemaVersion=1, recordType=`auditRetentionSetQuery`, with
archiveSetSha256, targetSha256, classificationSha256, filterSha256, coverage,
archives, scope/projectId, order/limit, returnedCount, hasMore, nextCursor and
records. coverage is always `listedArchivesOnly`: neither gaps between sequences
nor successful verification proves complete online/offline history. Archives
contains archive IDs and hashes, never host paths; each original record includes
derived categories/level and sorted archiveSha256s outside the unchanged event.
There are no unfiltered record totals. A response is at most 2 MiB / 100 rows.

The canonical unpadded base64url cursor has schemaVersion=1, archiveSetSha256,
filterSha256 and lastSequence. It binds the entire manifest and all query settings,
including page size/order and compiled classification digest. It must identify a
matching original row; single-file cursors and modified/missing/re-pinned sets
are rejected. Cursor size is at most 768 bytes. It is not an authorization token.
Every page revalidates all fixed input bytes; changing the list starts a new query.

The two new schemas are shipped only in Scada beside `audit-event.schema.json`.
The manifest is an operator-supplied offline input, not a new persisted business
entity, online catalog or automatically maintained index. Existing single-file
query and all maintenance/archive formats remain unchanged. Query flags remain
invalid on cleanup commands; database/storage/cleanup flags are invalid on both
query commands. Missing/corrupt inputs return an error and no partial stdout.
