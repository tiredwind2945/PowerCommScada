# Sampled network observations v1

`networkDiagnosticsV1` is an optional Forward capability depending on
`channelStateV1` and `forwardingStateV1`. It adds a closed `network` object to
each existing runtimeStatistics row. An old peer never receives it. The original
2-second challenge, <2-second RTT, 6-second validity, authenticated node/instance,
session epoch, actual revision, and 256 KiB frame bound remain authoritative.
If the extended frame is too large, omit network objects first, then the existing
runtimeStatistics extension; do not drop or delay point/event/control transport.

Network fields: protocol (`iec104`, `iec61850`, `modbus`, `udp`, `other`), role
(`client`, `server`, `sender`, `receiver`, `other`), receivedBytes, sentBytes,
reconnectCount, errorCount, timedOutRequests, cancelledRequests, droppedRequests
(canonical uint64 strings), inFlightRequests (0..1000000 integer), lastErrorCode
(fixed framework error-code vocabulary). There are no endpoint addresses,
credentials, error messages, causes, raw frames or filesystem paths.
The existing public runtime response and alarm evidence strip the diagnostic
object; the independent log observer receives the accepted original sample.
The v1 Hello remains bounded to 32 capabilities. With all existing optional
control features enabled, the new optional diagnostic capability is omitted
first; existing control capabilities and ordinary state samples are preserved.

SCADA records only accepted samples from the formal ingress. A separate bounded
network journal uses the existing audit entity and archive/full-backup participant.
Its spool is `<auditJournal.directory>/network`, independently 1024 memory entries,
4096 durable files and the configured byte budget. No database/file I/O runs in
protocol callbacks. Forward sampling is replaceable display evidence, not a
durable channel-event stream; it cannot prove every intermediate transition.

State observation, problem, expiry/unavailability, counter reset and 60-second
counter-window events carry `observationCoverage=sampled`. Occurrence time is the
central observation time. Original sampled seconds/nanoseconds are retained as
separate fields, including missing/unrepresentable wall-clock values; monotonic
central time controls expiry and intervals. CounterBasis is cumulative on
baselines and delta on windows. A sample showing Running is not proof that a
physical output was received. UDP sent counters mean local socket acceptance.
Context sourceId is the central journal generation; forwardInstanceId and
sessionEpoch separately identify the remote source and admitted session.

Expiry or session/configuration invalidation flushes a partial counter window
only through the last accepted sample, marked `sample_window_partial`; the
unavailable record has unknown state and no current counters/queue gauges.
Omitted channels retain their previous revision/sample identity in that record.
Configuration invalidation is `configuration_unverified`, not proof that a
configuration actually changed. A direct generation/reset/coverage change starts
a fresh baseline; a previous unfinished window is not a complete interval.

No delta crosses node instance, session epoch, revision, channel generation,
counter reset, telemetry coverage change or an expired sample. Source-time
rollback is retained without changing monotonic intervals. A stale sample emits
unavailable evidence, never an invented disconnect. Duplicate/old frames cannot
refresh state. Bounds are 128 node/project scopes and 4096 channels globally;
capacity rejection does not evict an unrelated scope. Current state caches are
not rebuilt from historical log rows after restart.

Unchanged samples do not create per-point or per-request logs. Changed state or
last error is recorded, while continuous counter increases enter bounded windows.
Journal admission failures are counted and a later accepted gap record reports
the lost record count. In-memory samples/windows and gap counters are not crash
durable before journal admission/spool persistence. Health reports both current
backlog and cumulative loss; restarting does not resolve historical incidents.

This is not full protocol tracing: TLS/GI/time-sync phase events, packet capture,
offline Forward observation delivery, signed/WORM evidence and physical-device
capacity/soak verification remain separate. Forward business-history restrictions
are unchanged. All queries/exports keep existing project/instance audit grants;
there is no new public action or implicit expansion of roles.
