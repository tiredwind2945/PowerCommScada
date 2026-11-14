# Bounded local audit maintenance v1

The Linux `audit_maintenance.py --config <private-file>` deployment tool invokes
the existing native archive/verify/prune executable without a shell. It does not
run inside SCADA or Forward, broaden application grants, or install a schedule.
The versioned closed config defaults to disabled; the retention policy separately
defaults to cleanup disabled. No password appears in the config, argv, output or
checkpoint. Use a dedicated maintenance account and an inherited secret variable.

One invocation scans at most maximumBatches native pages, bounds monotonic elapsed
time and each child timeout, and holds an exclusive work-directory flock. Each
native page still scans at most policy.batchLimit (1..1000) source rows. A private,
atomic, fsynced checkpoint resumes the cursor across invocations. End of a sweep
resets the next cursor to zero, so a later sweep revisits late lower-sequence
commits. This is an eventually repeated scan, not a consistent snapshot.

Every batch uses a new UUID archive name. Its private immutable digest pin and
pending checkpoint are fsynced before prune. Prune remains a separate native call,
which rechecks the current private policy and exact original records transactionally.
After an unknown child result or process restart, verify the same archive and pin
and repeat the same prune; permanent receipts prevent duplicate deletion or payload
resurrection. Only confirmed completion advances the cursor. Preview mode also
pins and verifies archives, but never invokes prune.

Policy change with a pending batch stops maintenance and preserves its evidence.
Resolve it with the original policy or preserve the entire old work directory and
explicitly configure a fresh one for a new sweep. Changing policy between completed
batches restarts scanning at zero. Rebinding an existing checkpoint to a different
database/operator/executable is refused. Corrupt state or digest evidence is not
skipped, deleted or overwritten. Orphans left before checkpoint admission remain
untouched; no prune could have begun for those archives.

`state.json` is canonical closed JSON: schemaVersion=1,
recordType=`auditMaintenanceCheckpoint`, configurationSha256, policySha256,
afterSequence (canonical uint64 string), and pending (null or the closed pair
archiveFile/archiveSha256). Each `batch-<uuid>.json.pin.json` is canonical closed
JSON with schemaVersion=1, archiveFile, archiveSha256, configurationSha256 and
policySha256. The policy fingerprint is the private file's exact bytes; even
format-only changes conservatively block a pending batch. A null pendingArchive
in a failed run summary means progress could not be safely established.
Only matching-version native reports are accepted, including afterSequence and
targetSha256; an older/malformed tool response cannot authorize prune.

The work directory and its files must be owned by the operator, 0700/0600; no links,
shared writable ancestors or nested directories. All files count against configured
file/byte budgets, including orphan evidence. Reserve a full 16 MiB batch plus
metadata before starting a new archive and keep minimumFreeBytes available. Pending
retry reserves metadata space. Quota exhaustion stops; it never deletes archives or
receipts to make room. Online DB byte quotas and archive replication/deletion are
separate concerns. Local pins must be copied to independent controlled storage to
provide an external trust anchor; the same-operator work directory is not WORM.

`last-run.json` and stdout report fixed status/reason codes, scan progress, current
invocation batch/record/retirement counts and whether a batch is pending. They are
host maintenance status, not business audit events or proof of source log coverage.
Failure to persist status still returns nonzero and leaves existing evidence.
Repeated backlog or failure needs operator attention; no automatic incident closure.

Optional user-systemd service/timer examples are delivered but never installed or
enabled. Their hourly monotonic schedule uses a random delay and no catch-up storm.
Run as a dedicated OS maintenance user, set the real absolute install path and
private config/secret paths, and explicitly enable only after manual preview and
backup verification. Systemd owns process cleanup and elapsed timeout; physical
power failure, filesystem stalls and external durability remain subject to the
underlying storage. Windows support is not claimed.

As with existing product tools, the service sets LD_LIBRARY_PATH and QT_PLUGIN_PATH
to the same protected installation's lib/plugins directories. Manual invocation
must provide that matching runtime environment too; the runner never obtains code
or plugins from a database or archive. Installation paths are operator configuration.
