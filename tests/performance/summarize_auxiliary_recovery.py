#!/usr/bin/env python3
"""Read mixed-workload JSON and its full Qt logs, including failed runs.

Run from the repository root, for example
    python3 tests/performance/summarize_auxiliary_recovery.py .build/auxiliary.json

For diagnostic runs only, enable powercomm.forward.observationTiming.debug
and powercommscada.recovery.{dispatchTiming,inputTiming,inboxTiming}.debug
in QT_LOGGING_RULES. The runner then adds ISO timestamps. Untimed older logs
are split at the service-stop markers, including setup and cleanup in those
segments. No raw messages are emitted.
"""
import argparse
from collections import Counter, defaultdict
from datetime import datetime
import json
import math
from pathlib import Path
import re
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "support"))
from auxiliary_health import calculated_alarm_health


def milliseconds(iso):
    return round(datetime.fromisoformat(iso.replace("Z", "+00:00")).timestamp() * 1000)


def distribution(samples):
    values = sorted(samples)
    n = len(values)
    return dict(count=n, mean=round(sum(values) / n, 3), maximum=values[-1],
                **{f"p{p}": values[math.ceil(n * p / 100) - 1] for p in (50, 95, 99)})


EVENT = re.compile(r"\b(OBSERVATION_TRANSPORT_TIMING|CALCULATION_HISTORY_TIMING|"
                   r"ALARM_PIPELINE_TIMING|CALCULATED_ALARM_TIMING|"
                   r"HISTORY_(?:APPEND|PRODUCER_(?:ENQUEUE|RETIRE|BARRIER|IDLE|ADVANCE))_TIMING|"
                   r"RECOVERY_(?:INPUT_TIMING|INBOX_TIMING|CONNECTION_TIMING|"
                   r"DISPATCH_(?:ENQUEUE|WAIT|SELECTED|WORKER|PERSISTED|COMPLETED)))\s+(.+)")
STAMP = re.compile(r"\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d\.\d+(?:Z|[+-]\d\d:\d\d)?")
TRANSPORT = ("oldestAckMillis", "inFlightFrames", "inFlightBytes", "peakFrames", "peakBytes",
             "pendingWrites", "pendingBytes", "pendingReceipts", "retainedCount", "retainedBytes",
             "lastWriteMicros")
HISTORY = ("connectionsOpened", "acceptedRecords", "committedRecords", "inputRecords", "filteredRecords",
           "retiredRecords", "metadataPointIds", "metadataRevisions", "succeeded")
COSTS = {"frames", "records", "queue_before", "queue_after", "queue_frames", "pending_frames",
         "wire_bytes", "bytes", "remaining_ms", "queue_jobs", "peak_jobs", "peak_bytes", "peak_updates",
         "updates", "success", "cache_hit"}
FIELDS = re.compile(r"\b([a-zA-Z0-9_]+)\s+([0-9]+)\b")


def parse_logs(directory, bounds):
    samples = defaultdict(lambda: defaultdict(list))
    bad = Counter()
    for name in ("scada.log", "forward.log"):
        path = directory / name
        if not path.is_file():
            continue
        after_stop = False
        with path.open(encoding="utf-8", errors="replace") as log:
            for line in log:
                if "服务端已停止" in line or "SCADA managed session disconnected" in line:
                    after_stop = True
                match = EVENT.search(line)
                if not match:
                    continue
                kind, body = match.groups()
                stamp = STAMP.search(line, 0, match.start())
                if stamp:
                    at = milliseconds(stamp.group())
                    phase = next((phase for phase, (a, b) in bounds.items() if a <= at <= b),
                                 "outsideMeasurement")
                else:
                    phase = "afterStopUntimed" if after_stop else "beforeStopUntimed"
                if kind in ("OBSERVATION_TRANSPORT_TIMING", "CALCULATION_HISTORY_TIMING"):
                    try:
                        stats = json.loads(body)
                        keys = TRANSPORT if kind == "OBSERVATION_TRANSPORT_TIMING" else (
                            *HISTORY, *(key for key in stats if key.endswith("Micros")))
                        data = {key: int(stats[key]) for key in keys if stats.get(key) is not None}
                    except (ValueError, TypeError, AttributeError):
                        bad[kind] += 1
                        continue
                else:
                    data = {k: int(v) for k, v in FIELDS.findall(body) if k.endswith("_us") or k in COSTS}
                if not data:
                    bad[kind] += 1
                for key, value in data.items():
                    samples[phase][kind + "." + key].append(value)
    # Throughput below includes replays. Differences between stream high-water
    # marks in the timeline measure the net advance, including gaps and fences.
    result = {}
    for phase, metrics in samples.items():
        row = {"distributions": {k: distribution(v) for k, v in sorted(metrics.items())}}
        if phase in bounds:
            elapsed = bounds[phase][1] - bounds[phase][0]
            if elapsed > 0:
                row["perSecondIncludingReplay"] = {
                    k: round(sum(v) * 1000 / elapsed, 2) for k, v in sorted(metrics.items())
                    if k.endswith((".records", ".frames", ".wire_bytes"))}
                for key, suffix in (("OBSERVATION_TRANSPORT_TIMING.oldestAckMillis", "acks"),
                                    ("RECOVERY_INBOX_TIMING.records", "committedGroups")):
                    if key in metrics:
                        row["perSecondIncludingReplay"][suffix] = round(len(metrics[key]) * 1000 / elapsed, 2)
        result[phase] = row
    return {"phases": result, "unparsedRecords": dict(bad)}


# Keep raw cumulative values as integers. In particular two LSNs or file
# timer readings may be very close together even when both exceed 2**53.
MYSQL_COUNTERS = {
    "Innodb_redo_log_current_lsn": "currentLsn",
    "Innodb_redo_log_checkpoint_lsn": "checkpointLsn",
    "Innodb_redo_log_flushed_to_disk_lsn": "flushedLsn",
    "Innodb_redo_log_capacity_resized": "activeRedoBytes",
    "Innodb_buffer_pool_pages_flushed": "pagesFlushed",
    "Innodb_buffer_pool_pages_dirty": "dirtyPages",
    "Innodb_buffer_pool_pages_total": "totalPages",
    "Innodb_buffer_pool_wait_free": "bufferPoolWaits",
    "Innodb_buffer_pool_reads": "physicalReads",
    "Innodb_buffer_pool_read_requests": "readRequests",
    "Innodb_log_waits": "logWaits",
    "Innodb_row_lock_waits": "rowLockWaits",
    "Innodb_row_lock_time": "rowLockMilliseconds",
    "Innodb_row_lock_time_max": "maxRowLockMilliseconds",
    "Innodb_data_fsyncs": "dataFsyncs",
    "Innodb_data_pending_fsyncs": "pendingFsyncs",
    "Innodb_data_pending_writes": "pendingWrites",
    "Innodb_data_written": "dataBytesWritten",
    "Innodb_os_log_written": "redoBytesWritten",
    "Innodb_data_file_write_count": "dataFileWrites",
    "Innodb_data_file_write_picoseconds": "dataFileWritePs",
    "Innodb_redo_file_write_count": "redoFileWrites",
    "Innodb_redo_file_write_picoseconds": "redoFileWritePs",
}


def mysql_readings(sql):
    row = {name: int(sql[key]) for key, name in MYSQL_COUNTERS.items() if sql.get(key) is not None}
    if "currentLsn" in row and "checkpointLsn" in row:
        row["redoAgeBytes"] = row["currentLsn"] - row["checkpointLsn"]
    if "dirtyPages" in row and row.get("totalPages"):
        row["dirtyPercent"] = round(100 * row["dirtyPages"] / row["totalPages"], 2)
    return row


def interval(rows):
    """Time-weighted rates over a single stream. Missing counters stay unknown."""
    if len(rows) < 2:
        return None
    first, last = rows[0], rows[-1]
    elapsed = last["elapsedMilliseconds"] - first["elapsedMilliseconds"]
    if elapsed <= 0:
        return None

    def delta(key):
        if key not in first or key not in last or last[key] < first[key]:
            return None
        return last[key] - first[key]

    result = {"fromMilliseconds": first["elapsedMilliseconds"], "toMilliseconds": last["elapsedMilliseconds"],
              "samples": len(rows), "pendingAtStart": first["pendingSequenceSpan"],
              "pendingAtEnd": last["pendingSequenceSpan"]}
    for field in ("sourceCompleted", "centerNext", "localNext", "ackNext", "pagesFlushed", "dataFsyncs",
                  "currentLsn", "checkpointLsn", "physicalReads", "dataBytesWritten", "redoBytesWritten"):
        value = delta(field)
        if value is not None:
            result[field + "PerSecond"] = round(value * 1000 / elapsed, 2)
    for field in ("redoAgeBytes", "dirtyPages", "dirtyPercent"):
        values = [row[field] for row in rows if field in row]
        if values:
            result[field] = {"start": first.get(field), "end": last.get(field), "max": max(values)}
    for field in ("bufferPoolWaits", "logWaits", "rowLockWaits", "rowLockMilliseconds", "checkpointLsn", "currentLsn"):
        result[field + "Delta"] = delta(field)
    checkpoint = delta("checkpointLsn")
    capacity = first.get("activeRedoBytes")
    if checkpoint is not None and capacity and all(r.get("activeRedoBytes") == capacity for r in rows):
        result["checkpointProgressInRedoCapacities"] = round(checkpoint / capacity, 3)
    # File WRITE events exclude SYNC and FLUSH. Divide cumulative timer
    # differences by actual operations, never by the number of samples.
    for kind in ("data", "redo"):
        count = delta(kind + "FileWrites")
        time = delta(kind + "FileWritePs")
        result[kind + "FileWrites"] = count
        result[kind + "FileMeanWriteUs"] = round(time / (count * 1_000_000), 3) if count and time else None
    return result


def recovery_windows(rows, timing):
    # A late failure sample has no matching MySQL counters. It can establish
    # the last known lag, but must not be paired with an earlier LSN.
    usable = [r for r in rows if "centerNext" in r and "checkpointLsn" in r and "currentLsn" in r]
    first, both = timing.get("firstCurrentMilliseconds"), timing.get("bothCurrentMilliseconds")
    return {
        "observed": interval(usable),
        "waitingForCurrent": interval([r for r in usable if first is None or r["elapsedMilliseconds"] <= first]),
        "afterBothCurrent": interval([r for r in usable if both is not None and r["elapsedMilliseconds"] >= both]),
        "after30Seconds": interval([r for r in usable if r["elapsedMilliseconds"] >= 30000]),
    }


def summarize_samples(samples, stream_id, start):
    timeline = []
    for sample in samples:
        runtime = sample["runtime"]
        queue = runtime["observations"]
        stream = next((s for db in queue["databases"] for s in db.get("streams", [])
                       if s["streamId"] == stream_id), None)
        if not stream:
            continue
        local = int(stream["nextSequence"])
        ack = int(stream["ackNextSequence"])
        raw = sample.get("raw")
        row = {"elapsedMilliseconds": milliseconds(sample["at"]) - start,
               "sourceCompleted": int(runtime["source"]["completed"]),
               "localNext": local, "ackNext": ack, "pendingSequenceSpan": local - ack}
        row.update(mysql_readings(sample.get("mysql") or {}))
        if raw and raw["streamId"] == stream_id:
            # The local counters precede the read-only SQL sample, so a busy
            # live stream can show a small negative signed span. Do not clamp.
            row["centerNext"] = int(raw["nextSequence"])
            row["beforeCommitSpan"] = local - row["centerNext"]
            row["afterCommitSpan"] = row["centerNext"] - ack
        if timeline:
            previous = timeline[-1]
            dt = row["elapsedMilliseconds"] - previous["elapsedMilliseconds"]
            if dt > 0:
                for field in ("sourceCompleted", "localNext", "ackNext", "centerNext", "pendingSequenceSpan",
                              "pagesFlushed", "dataFsyncs", "dataBytesWritten", "redoBytesWritten"):
                    if field in row and field in previous:
                        row[field + "PerSecond"] = round((row[field] - previous[field]) * 1000 / dt, 2)
        timeline.append(row)
    resources = {}
    for service in ("scada", "forward"):
        rows = [(milliseconds(s["at"]), s["runtime"][service]) for s in samples
                if s["runtime"][service].get("available") and s["runtime"][service].get("running")]
        if not rows:
            continue
        stats = resources[service] = {
            "peakRssMiB": round(max(int(r["peakRssBytes"]) for _, r in rows) / 2**20, 2)}
        t0, first = rows[0]
        t1, last = rows[-1]
        if t1 > t0:
            cpu = (int(last["cpuTicks"]) - int(first["cpuTicks"])) / first["cpuTicksPerSecond"]
            stats.update(cpuSampleSeconds=(t1 - t0) / 1000, cpuSeconds=round(cpu, 2),
                         meanCpuPercent=round(cpu * 100000 / (t1 - t0), 2))
    return {"timeline": timeline, "resources": resources}


def summarize(path, logs=None):
    data = json.loads(path.read_text())
    if data.get("scope") != "auxiliary-mixed-real-chain":
        raise ValueError("Expected auxiliary mixed workload evidence")
    timing = data.get("recoveryTiming", {})
    bounds = {}
    started = {p["name"]: p["at"] for p in data.get("phases", [])}
    for phase, label in (("online", "online mixed steady load"),
                         ("offline", "SCADA fully stopped, source continuously offered"),
                         ("recovery", "restart SCADA and drain while source remains running")):
        period = data.get(phase, {})
        start = period.get("startedAt") or started.get(label)
        if phase == "recovery":
            start = timing.get("startedAt") or start or data.get("beforeRestart", {}).get("at")
        end = period.get("stoppedAt") or data.get("finishedAt")
        if start and end:
            bounds[phase] = milliseconds(start), milliseconds(end)
    result = {"schemaVersion": 1, "mode": data["mode"], "complete": data["complete"],
              "lastPhase": data["phase"], "recoveryTiming": timing,
              "liveCatchupMilliseconds": data.get("liveCatchup", {}).get("actualCatchupMilliseconds"),
              "browser": [{k: r.get(k) for k in ("phase", "client", "p95Milliseconds", "expectedSamples",
                                                  "observedSamples")} for r in data.get("browser", [])]}
    # Only include the runner's explicit, non-sensitive capacity settings.
    settings = data.get("mysqlConfiguration", {})
    result["mysqlProfile"] = data.get("mysqlProfile")
    result["calculatedAlarms"] = calculated_alarm_health(data)
    result["mysqlConfiguration"] = {key: settings[key] for key in (
        "version", "innodb_redo_log_capacity", "innodb_buffer_pool_size", "innodb_io_capacity",
        "innodb_io_capacity_max", "innodb_flush_log_at_trx_commit", "sync_binlog",
        "innodb_flush_method", "innodb_use_fdatasync", "log_bin", "max_allowed_packet", "innodb_page_size",
        "innodb_flushing_avg_loops", "innodb_adaptive_flushing", "innodb_adaptive_flushing_lwm",
        "innodb_flush_sync", "innodb_doublewrite", "innodb_max_dirty_pages_pct",
        "innodb_max_dirty_pages_pct_lwm") if key in settings}
    result["diagnostics"] = parse_logs(logs or Path(str(path) + ".diagnostics"), bounds)
    result["measurements"] = {}
    for phase, (start, end) in bounds.items():
        samples = [w for w in data["windows"] if start <= milliseconds(w["at"]) <= end]
        if phase == "recovery" and not data.get("recovery") and data.get("failureRuntime") and data.get("failureRaw"):
            samples.append({"at": data["finishedAt"], "runtime": data["failureRuntime"], "raw": data["failureRaw"]})
        stream = data.get("initial", {}).get("raw", {}).get("streamId")
        phase_data = {"milliseconds": end - start, **summarize_samples(samples, stream, start)}
        if phase == "recovery":
            phase_data["mysqlBeforeRestart"] = mysql_readings(data.get("beforeRestart", {}).get("mysql") or {})
            phase_data["windows"] = recovery_windows(phase_data["timeline"], timing)
        result["measurements"][phase] = phase_data
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("evidence", type=Path)
    parser.add_argument("--logs", type=Path, help="Directory containing scada.log and forward.log")
    args = parser.parse_args()
    print(json.dumps(summarize(args.evidence, args.logs), indent=2, ensure_ascii=False))
