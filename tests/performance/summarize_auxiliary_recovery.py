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


EVENT = re.compile(r"\b(POINT_SET_TIMING|SESSION_READ_STALL|OBSERVATION_PENDING_REJECTED|OBSERVATION_REPLAY_PACING|OBSERVATION_TRANSPORT_TIMING|CALCULATION_HISTORY_TIMING|"
                   r"ALARM_PIPELINE_TIMING|CALCULATED_ALARM_TIMING|POINT_ACK_PRESSURE|POINT_ACK_RELEASE|"
                   r"EVENT_HISTORY_APPEND_TIMING|ALARM_EVENT_RECOVERY_TIMING|EVENT_INBOX_APPEND_TIMING|EVENT_CHECKPOINT_TIMING|"
                   r"HISTORY_(?:APPEND|PRODUCER_(?:ENQUEUE|RETIRE|BARRIER|IDLE|ADVANCE))_TIMING|"
                   r"RECOVERY_(?:INPUT_TIMING|INBOX_TIMING|CONNECTION_TIMING|INBOX_STALL|GUARD_FAILURE|"
                   r"DISPATCH_(?:ENQUEUE|WAIT|SELECTED|WORKER|PERSISTED|COMPLETED)))\s+(.+)")
STAMP = re.compile(r"\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d\.\d+(?:Z|[+-]\d\d:\d\d)?")
POINT_SET = ("receiveToDirtyMillis", "waitMillis", "sessionMicros", "scopeMicros",
             "snapshotMicros", "enqueueMicros", "totalMicros")
TRANSPORT = ("oldestAckMillis", "inFlightFrames", "inFlightBytes", "peakFrames", "peakBytes",
             "pendingWrites", "pendingBytes", "pendingReceipts", "retainedCount", "retainedBytes",
             "peakPendingWrites", "peakPendingBytes", "lastQueueWaitMicros", "maximumQueueWaitMicros",
             "lastCommitMicros", "maximumCommitMicros", "lastWriteMicros", "maximumWriteMicros",
             "lastInsertMicros", "lastReceiptMicros", "lastReadMicros", "groupedCommits", "backlogCommits",
             "peakCommitRows",
             "walCheckpointRuns", "walCheckpointIncomplete", "walCheckpointFailures", "maximumWalCheckpointMicros")
SESSION_PARTS = ("sessionQueueMicros", "sessionBackendMicros", "sessionDispatchMicros")
PENDING_NOTIFICATIONS = ("pendingUpdates", "pendingPoints", "pendingSpanMillis")
FRESH_SAMPLE_TIMING = ("newSamples", "maxSampleAgeMillis", "recheck")
WRITER_PHASES = ("idle", "prepare", "insert", "receipt", "commit", "read", "notify", "checkpoint")
REJECTION_FIELDS = ("pendingWrites", "pendingBytes", "incomingWrites", "incomingBytes",
                    "maximumPendingWrites", "maximumPendingBytes", "writerPhaseMicros")
HISTORY = ("connectionsOpened", "acceptedRecords", "committedRecords", "inputRecords", "filteredRecords",
           "retiredRecords", "metadataPointIds", "metadataRevisions", "succeeded",
           "admissionOnly", "reusedPendingBatch", "advancedAtRetirement")
COSTS = {"frames", "records", "queue_before", "queue_after", "queue_frames", "pending_frames",
         "wire_bytes", "canonical_bytes", "stored_bytes", "bytes", "remaining_ms", "queue_jobs", "peak_jobs", "peak_bytes", "peak_updates",
         "updates", "success", "cache_hit", "insert_statements"}
FIELDS = re.compile(r"\b([a-zA-Z0-9_]+)\s+([0-9]+)\b")
GUARD_EVENTS = {"EVENT_HISTORY_APPEND_TIMING", "ALARM_EVENT_RECOVERY_TIMING",
                "EVENT_INBOX_APPEND_TIMING", "EVENT_CHECKPOINT_TIMING"}
STALL_FIELDS = {
    "SESSION_READ_STALL": ("parallel", "activity", "queue_us", "backend_us"),
    "POINT_ACK_PRESSURE": ("alarm", "physical", "calculated"),
    "POINT_ACK_RELEASE": ("held_ms", "requested", "preview_batches", "preview_updates"),
    "RECOVERY_INBOX_STALL": ("success", "records", "before_guard_us", "guard_wait_us", "write_us", "commit_us", "total_us"),
    "RECOVERY_GUARD_FAILURE": ("guard_wait_us",),
}
INSERT_PHASES = ("decode_us", "bootstrap_us", "begin_us", "baseline_us", "stream_wait_us",
                 "load_us", "stage_us", "prepare_bind_us", "execute_us", "insert_statements",
                 "insert_prepares", "max_execute_us", "max_execute_index", "max_execute_rows",
                 "max_execute_at_ms", "head_us")


def unsigned_counter(value):
    if isinstance(value, str) and re.fullmatch(r"0|[1-9][0-9]{0,19}", value):
        value = int(value)
    if type(value) is not int or not 0 <= value < 2**64:
        raise ValueError("invalid numeric counter")
    return value


def stall_record(kind, body):
    # Normal runs do not enable ISO log prefixes. Read the event's own UTC
    # timestamp even in a diagnostic run and retain no free-form text.
    fields = {}
    words = body.split()
    for key, value in zip(words[::2], words[1::2]):
        if key in fields:
            raise ValueError("duplicate field")
        fields[key] = value
    at = unsigned_counter(fields.get("at_ms"))
    if not 0 < at < 2**53:
        raise ValueError("invalid event time")
    data = {}
    for key in STALL_FIELDS[kind]:
        value = fields.get(key)
        if key in ("requested", "alarm", "physical", "calculated"):
            value = {"true": 1, "false": 0}.get(value, value)
        number = unsigned_counter(value)
        if key in ("success", "requested", "alarm", "physical", "calculated", "parallel", "activity") and number > 1:
            raise ValueError("invalid flag")
        # Slow groups are a subset of inbox traffic, never a throughput sample.
        data["groupRows" if key == "records" else key] = number
    if "commit_us" in data and data["commit_us"] > data["total_us"]:
        raise ValueError("invalid commit interval")
    if kind == "RECOVERY_INBOX_STALL" and "max_execute_us" in fields:
        # Legacy evidence only timed the entire locked interval.
        data.update({k: unsigned_counter(fields.get(k)) for k in INSERT_PHASES})
        if (data["max_execute_us"] > data["execute_us"] or data["execute_us"] > data["write_us"]
                or data["max_execute_index"] > data["insert_statements"]
                or data["insert_prepares"] > data["insert_statements"]
                or data["max_execute_rows"] > min(512, data["groupRows"])
                or data["max_execute_at_ms"] >= 2**53
                or any(bool(data[k]) != bool(data["insert_statements"])
                       for k in ("max_execute_rows", "max_execute_index", "max_execute_at_ms"))):
            raise ValueError("invalid INSERT timing")
    if kind == "RECOVERY_GUARD_FAILURE":
        code = re.fullmatch(r'"?HISTORY_RETENTION_GUARD_(?:LOCK|INSERT|PROBE)_MYSQL_([0-9]{1,5})"?',
                            fields.get("stage", ""))
        if code:
            data["mysqlError"] = int(code[1])
    return at, data


def pending_rejection(stats):
    if (not isinstance(stats, dict) or type(stats.get("schemaVersion")) is not int
            or stats["schemaVersion"] != 1 or stats.get("limit") not in ("writes", "bytes", "both")
            or stats.get("writerPhase") not in WRITER_PHASES):
        raise ValueError("invalid queue rejection")
    values = {}
    for key in REJECTION_FIELDS:
        value = stats.get(key)
        expected = int if key.endswith("Writes") else str
        if type(value) is not expected:
            raise ValueError("invalid queue counter type")
        values[key] = unsigned_counter(value)
        if key.startswith(("incoming", "maximum")) and not values[key]:
            raise ValueError("empty queue charge or limit")
    for unit in ("Writes", "Bytes"):
        pending, maximum = values["pending" + unit], values["maximumPending" + unit]
        exceeded = pending + values["incoming" + unit] > maximum
        if pending > maximum or exceeded != (stats["limit"] in (unit.lower(), "both")):
            raise ValueError("inconsistent queue rejection")
    return values


def parse_logs(directory, bounds):
    samples = defaultdict(lambda: defaultdict(list))
    bad = Counter()
    limits, writer_phases = Counter(), Counter()
    stalls = {}
    def retain_stall(kind, phase, at, data):
        group = stalls.setdefault(kind, {"count": 0, "omitted": 0, "events": []})
        group["count"] += 1
        if len(group["events"]) < 256:
            group["events"].append(dict(phase=phase, at_ms=at, **data))
        else:
            group["omitted"] += 1

    first = last = None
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
                if kind in ("OBSERVATION_PENDING_REJECTED", "OBSERVATION_REPLAY_PACING") and name != "forward.log":
                    continue
                if name != "scada.log" and (kind == "POINT_SET_TIMING" or kind in STALL_FIELDS or kind in GUARD_EVENTS):
                    continue
                stamp = STAMP.search(line, 0, match.start())
                if kind in STALL_FIELDS or stamp:
                    try:
                        if kind in STALL_FIELDS:
                            at, data = stall_record(kind, body)
                        else:
                            at = milliseconds(stamp.group())
                    except (ValueError, OverflowError, OSError):
                        bad[kind] += 1
                        continue
                    phase = next((phase for phase, (a, b) in bounds.items() if a <= at <= b),
                                 "outsideMeasurement")
                else:
                    phase = "afterStopUntimed" if after_stop else "beforeStopUntimed"
                if kind in STALL_FIELDS:
                    retain_stall(kind, phase, at, data)
                elif kind == "OBSERVATION_REPLAY_PACING":
                    try:
                        words = body.split()
                        fields = dict(zip(words[::2], words[1::2]))
                        data = {k: unsigned_counter(fields.get(k))
                                for k in ("active", "unsent", "receipt_ms", "delayed_reads")}
                        if data["active"] > 1:
                            raise ValueError("invalid replay pacing flag")
                        if "interval_ms" in fields or "unconfirmed" in fields:
                            data.update({key: unsigned_counter(fields.get(key))
                                         for key in ("interval_ms", "unconfirmed")})
                            intervals = (220, 235, 250) if data["active"] else (0,)
                            if data["interval_ms"] not in intervals or data["unconfirmed"] < data["unsent"]:
                                raise ValueError("invalid replay pacing interval")
                    except ValueError:
                        bad[kind] += 1
                        continue
                elif kind in GUARD_EVENTS:
                    try:
                        fields = dict(FIELDS.findall(body))
                        data = {k: unsigned_counter(fields.get(k)) for k in ("guard_wait_us", "guard_hold_us")}
                    except ValueError:
                        bad[kind] += 1
                        continue
                elif kind in ("OBSERVATION_PENDING_REJECTED", "OBSERVATION_TRANSPORT_TIMING",
                            "CALCULATION_HISTORY_TIMING", "POINT_SET_TIMING"):
                    try:
                        stats = json.loads(body)
                        if kind == "OBSERVATION_PENDING_REJECTED":
                            data = pending_rejection(stats)
                            # Keep correlated values for the first and last rejections only.
                            # Never copy the original message or arbitrary JSON fields.
                            limits[stats["limit"]] += 1
                            writer_phases[stats["writerPhase"]] += 1
                            last = dict(phase=phase, limit=stats["limit"], writerPhase=stats["writerPhase"], **data)
                            if first is None:
                                first = last
                        elif kind == "POINT_SET_TIMING":
                            if not isinstance(stats, dict) or unsigned_counter(stats.get("schemaVersion")) != 1:
                                raise ValueError("invalid point-set timing")
                            data = {key: unsigned_counter(stats.get(key)) for key in POINT_SET
                                    if key != "receiveToDirtyMillis" or key in stats}
                            if sum(data[k] for k in POINT_SET[2:-1]) != data["totalMicros"]:
                                raise ValueError("inconsistent point-set timing")
                            if any(key in stats for key in SESSION_PARTS):
                                parts = {key: unsigned_counter(stats.get(key)) for key in SESSION_PARTS}
                                if sum(parts.values()) != data["sessionMicros"]:
                                    raise ValueError("inconsistent session timing")
                                data.update(parts)
                            if any(key in stats for key in FRESH_SAMPLE_TIMING):
                                fresh = {key: unsigned_counter(stats.get(key)) for key in FRESH_SAMPLE_TIMING}
                                if (fresh["newSamples"] > 32 or fresh["maxSampleAgeMillis"] > 60000
                                        or (not fresh["newSamples"] and fresh["maxSampleAgeMillis"])
                                        or fresh["recheck"] > 1):
                                    raise ValueError("invalid receipt age")
                                data.update(fresh)
                            stale = data.get("maxSampleAgeMillis", 0) >= 500
                            if stale or "at_ms" in stats or any(key in stats for key in PENDING_NOTIFICATIONS):
                                at = unsigned_counter(stats.get("at_ms"))
                                pending = {key: unsigned_counter(stats.get(key)) for key in PENDING_NOTIFICATIONS}
                                updates, points, span = (pending[key] for key in PENDING_NOTIFICATIONS)
                                if (not 0 < at < 2**53 or points > min(32, updates)
                                        or bool(points) != bool(updates) or (updates < 2 and span)
                                        or span > (data["sessionMicros"] + 999) // 1000
                                        or (not stale and data["waitMillis"] * 1000 + data["totalMicros"] < 500000)):
                                    raise ValueError("inconsistent point-set wait")
                                phase = next((name for name, (a, b) in bounds.items() if a <= at <= b),
                                             "outsideMeasurement")
                                data.update(pending)
                                retain_stall(kind, phase, at, data)
                        elif kind == "OBSERVATION_TRANSPORT_TIMING":
                            data = {key: unsigned_counter(stats[key]) for key in TRANSPORT if stats.get(key) is not None}
                        else:
                            keys = (*HISTORY, *(key for key in stats if key.endswith("Micros")))
                            data = {key: int(stats[key]) for key in keys if stats.get(key) is not None}
                    except (ValueError, TypeError, AttributeError, OverflowError, RecursionError):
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
    diagnostics = {"phases": result, "unparsedRecords": dict(bad)}
    if stalls:
        diagnostics["stalls"] = stalls
    if first is not None:
        diagnostics["pendingRejections"] = {"count": sum(limits.values()), "byLimit": dict(limits),
                                            "byWriterPhase": dict(writer_phases), "first": first, "last": last}
    return diagnostics


# Keep raw cumulative values as integers. In particular two LSNs or file
# timer readings may be very close together even when both exceed 2**53.
MYSQL_COUNTERS = {
    "Com_commit": "explicitCommits",
    "Innodb_log_writes": "logWrites",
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
    "Innodb_data_file_misc_count": "dataFileMisc",
    "Innodb_data_file_misc_picoseconds": "dataFileMiscPs",
    "Innodb_redo_file_misc_count": "redoFileMisc",
    "Innodb_redo_file_misc_picoseconds": "redoFileMiscPs",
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
                  "explicitCommits", "logWrites",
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
        misc = delta(kind + "FileMisc")
        elapsed_ps = delta(kind + "FileMiscPs")
        result[kind + "FileMisc"] = misc
        result[kind + "FileMeanMiscUs"] = (round(elapsed_ps / (misc * 1_000_000), 3)
                                          if misc and elapsed_ps is not None else None)
    return result


def recovery_windows(rows, timing):
    # A late failure sample has no matching MySQL counters. It can establish
    # the last known lag, but must not be paired with an earlier LSN.
    usable = [r for r in rows if "centerNext" in r and "checkpointLsn" in r and "currentLsn" in r]
    first, both = timing.get("firstCurrentMilliseconds"), timing.get("bothCurrentMilliseconds")
    boundary = timing.get("businessBoundaryObservedMilliseconds")
    return {
        "observed": interval(usable),
        "waitingForCurrent": interval([r for r in usable if first is None or r["elapsedMilliseconds"] <= first]),
        "afterBothCurrent": interval([r for r in usable if both is not None and r["elapsedMilliseconds"] >= both]),
        "bothUntilBoundaryObserved": interval([r for r in usable if both is not None and boundary is not None
                                               and both <= r["elapsedMilliseconds"] < boundary]),
        "afterBoundaryObserved": interval([r for r in usable if boundary is not None and r["elapsedMilliseconds"] >= boundary]),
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


def browser_number(value):
    return type(value) is int and 0 <= value <= 2**53 - 1


def browser_histograms(source, names):
    result = {}
    for key in names:
        stats = source.get(key)
        if not isinstance(stats, dict):
            continue
        counts = ("count", "negative", "aboveRange")
        times = ("maximumMilliseconds", "p50Milliseconds", "p95Milliseconds", "p99Milliseconds")
        if (all(browser_number(stats.get(k)) for k in counts)
                and all(k in stats and (stats[k] is None or browser_number(stats[k])) for k in times)):
            result[key] = {k: stats[k] for k in counts + times}
            for extra in ("overOneSecond", "peakAtMilliseconds"):
                if browser_number(stats.get(extra)):
                    result[key][extra] = stats[extra]
    return result


def browser_delivery(delivery):
    """Only expose aggregate observer counts and bounded histogram results."""
    if not isinstance(delivery, dict) or type(delivery.get("schemaVersion")) is not int or delivery["schemaVersion"] != 1:
        return None

    fields = ("schemaVersion", "pointStateFrames", "framesWithoutNewSamples", "frameSamples",
              "repeatedFrameReads", "olderFrameReads", "unavailableFrameTimes", "matchedSamples",
              "unmatchedDomSamples", "supersededBeforeDom", "lateFrameSamples", "evictedFrameSamples",
              "pendingAtEnd", "observerErrors", "expectedFrameSampleShortfall", "omittedSlowFrames", "omittedFreshGaps")
    result = {key: delivery[key] for key in fields if browser_number(delivery.get(key))}
    result.update(browser_histograms(delivery, ("forwardToFrame", "matchedForwardToFrame", "frameToDom")))
    frames = delivery.get("slowFrames")
    if isinstance(frames, list):
        keys = ("arrivedAt", "maximumMilliseconds", "slowSamples")
        result["slowFrames"] = [{k: frame[k] for k in keys} for frame in frames[:128]
                                if isinstance(frame, dict) and all(browser_number(frame.get(k)) for k in keys)
                                and frame["slowSamples"] and frame["arrivedAt"] >= frame["maximumMilliseconds"] >= 500]
        if len(frames) > 128:
            result["omittedSlowFrames"] = result.get("omittedSlowFrames", 0) + len(frames) - 128
    gaps = delivery.get("freshGaps")
    if isinstance(gaps, list):
        keys = ("arrivedAt", "arrivalGapMs", "receivedGapMs", "gapSamples")
        result["freshGaps"] = [{k: gap[k] for k in keys} for gap in gaps[:128]
                               if isinstance(gap, dict) and all(browser_number(gap.get(k)) for k in keys)
                               and 0 < gap["gapSamples"] <= 32 and gap["arrivedAt"] >= gap["arrivalGapMs"]
                               and max(gap["arrivalGapMs"], gap["receivedGapMs"]) >= 1500]
        if len(gaps) > 128:
            result["omittedFreshGaps"] = result.get("omittedFreshGaps", 0) + len(gaps) - 128
    return result


def annotate_slow_frames(rows, stalls):
    """Time overlap only, using the retained subset of both bounded timelines."""
    spans = defaultdict(list)
    for kind, key, label, scale in (
            ("POINT_SET_TIMING", "totalMicros", "pointSetRead", 1000),
            ("POINT_ACK_RELEASE", "held_ms", "pointAckHold", 1),
            ("RECOVERY_INBOX_STALL", "total_us", "inboxTransaction", 1000),
            ("RECOVERY_INBOX_STALL", "commit_us", "inboxCommit", 1000),
            ("RECOVERY_GUARD_FAILURE", "guard_wait_us", "failedGuardWait", 1000)):
        for event in stalls.get(kind, {}).get("events", []):
            end = event["at_ms"]
            spans[label].append((end - (event[key] + scale - 1) // scale, end))
    for event in stalls.get("POINT_SET_TIMING", {}).get("events", []):
        if event.get("maxSampleAgeMillis", 0) >= 500:
            end = event["at_ms"]
            spans["sampleToEnqueue"].append((end - event["maxSampleAgeMillis"], end))
    for event in stalls.get("RECOVERY_INBOX_STALL", {}).get("events", []):
        if event.get("max_execute_at_ms"):
            end = event["max_execute_at_ms"]
            spans["longestInsert"].append((end - (event["max_execute_us"] + 999) // 1000, end))
    for event in stalls.get("SESSION_READ_STALL", {}).get("events", []):
        end = event["at_ms"]
        start = end - (event["backend_us"] + 999) // 1000
        spans["renewal" if event["activity"] else "sessionRead"].append((start, end))
        if event["queue_us"] >= 1000:
            spans["sessionQueue"].append((start - (event["queue_us"] + 999) // 1000, start))
    for row in rows:
        for name, field in (("slowFrames", "maximumMilliseconds"), ("freshGaps", "arrivalGapMs")):
            for frame in (row.get("delivery") or {}).get(name, []):
                end = frame["arrivedAt"]
                start = end - frame[field]
                frame["sampledOverlap"] = [label for label, windows in spans.items()
                                           if any(a <= end and b >= start for a, b in windows)]


def add_browser_handoff(result, delivery, evidence):
    """Expose only bounded counters. A changed stream alone cannot prove business handoff."""
    raw = delivery.get("handoff")
    if (result.get("phase") != "recovery" or not isinstance(raw, dict)
            or type(raw.get("schemaVersion")) is not int or raw["schemaVersion"] != 1):
        return
    fields = ("startedMilliseconds", "lastInitialMilliseconds", "firstChangedMilliseconds",
              "unexpectedStreamFrames", "untrustedFrames")
    handoff = result["handoff"] = {k: raw[k] for k in fields if browser_number(raw.get(k))}
    if type(raw.get("changedBeforeWindow")) is bool:
        handoff["changedBeforeWindow"] = raw["changedBeforeWindow"]
    metrics = ("frames", "freshFrames", "firstFrameMilliseconds", "lastFrameMilliseconds",
               "firstFreshMilliseconds", "lastFreshMilliseconds", "maximumFreshGapMilliseconds",
               "firstDomMilliseconds", "lastDomMilliseconds")
    for name in ("initial", "opening", "later"):
        stage = raw.get(name)
        if isinstance(stage, dict) and browser_number(stage.get("frames")) and stage["frames"]:
            part = handoff[name] = {k: stage[k] for k in metrics if browser_number(stage.get(k))}
            part.update(browser_histograms(stage, ("forwardToFrame", "frameToDom", "forwardToDom")))

    clients = (evidence.get("recoveryTiming") or {}).get("clients") or []
    client = next((c for c in clients if isinstance(c, dict) and c.get("client") == result.get("client")), {})
    boundary = (evidence.get("liveCatchup") or {}).get("businessBoundary") or {}
    initial, changed = raw.get("initialStreamId"), raw.get("changedStreamId")
    business = boundary.get("pointStreamId")
    if raw.get("multipleChangesBeforeWindow") or raw.get("unexpectedStreamFrames"):
        handoff["status"] = "unexpectedStream"
    elif not any(k in handoff for k in ("initial", "opening", "later")):
        handoff["status"] = "noFrames"
    elif (not initial or initial != client.get("pointStreamId") or not business
          or business != client.get("businessStreamId")):
        handoff["status"] = "unverified"
    elif not changed:
        handoff["status"] = "businessOnly" if business == initial else "notObserved"
    elif (changed != business or changed == initial or "firstChangedMilliseconds" not in handoff
          or not ("opening" in handoff or "later" in handoff)):
        handoff["status"] = "unverified"
    else:
        handoff["status"] = "switched"
        handoff["firstBusinessMilliseconds"] = first = handoff["firstChangedMilliseconds"]
        if "lastInitialMilliseconds" in handoff:
            handoff["frameGapMilliseconds"] = first - handoff["lastInitialMilliseconds"]
        for kind in ("Fresh", "Dom"):
            prior = handoff.get("initial", {}).get("last" + kind + "Milliseconds")
            next_at = next((handoff[k]["first" + kind + "Milliseconds"] for k in ("opening", "later")
                            if "first" + kind + "Milliseconds" in handoff.get(k, {})), None)
            if prior is not None and next_at is not None:
                handoff[kind.lower() + "GapMilliseconds"] = next_at - prior


def browser_measurement(row, limit, evidence=None):
    # Missing DOM samples occupy the slow tail. A null p95 must not become
    # zero or be recomputed from just the changes that were visible.
    fields = ("phase", "client", "p95Milliseconds", "expectedSamples", "observedSamples",
              "missingSamples", "maximumMilliseconds")
    result = {key: row.get(key) for key in fields}
    delivery = browser_delivery(row.get("delivery"))
    if delivery:
        result["delivery"] = delivery
        add_browser_handoff(result, row["delivery"], evidence or {})
    samples = row.get("latenciesMilliseconds")
    if (isinstance(samples, list) and len(samples) == row.get("observedSamples")
            and all(type(x) in (int, float) and math.isfinite(x) for x in samples)):
        if type(limit) is int and limit > 0:
            result["limitMilliseconds"] = limit
            result["observedOverLimit"] = sum(x > limit for x in samples)
        result["observedOverOneSecond"] = sum(x > 1000 for x in samples)
        if browser_number(row.get("expectedSamples")):
            rank = math.ceil(.99 * max(row["expectedSamples"], len(samples)))
            result["p99Milliseconds"] = sorted(samples)[rank - 1] if 0 < rank <= len(samples) else None
    generations = (row.get("socket") or {}).get("generations")
    if isinstance(generations, list) and generations:
        counters = {}
        for key in ("resyncRequired", "invalidFrames", "socketErrors"):
            if all(isinstance(g, dict) and type(g.get(key)) is int and g[key] >= 0 for g in generations):
                counters[key] = sum(g[key] for g in generations)
        if counters:
            result["socketTotals"] = counters
    return result


def interrupted_delivery(data):
    """Keep last observer counters when a health check ends a live window early."""
    phase = {"online mixed steady load": "online",
             "continued live load and durable backlog drain": "recovery"}.get(data.get("phase"))
    if not phase or data.get("complete") or not data.get("failure") or data.get("mode") == "overflow":
        return []
    done = {row["client"] for row in data.get("browser", []) if row.get("phase") == phase}
    result = []
    for reader in data.get("readerSockets", []):
        client = reader.get("client")
        if type(client) is not int or client not in (0, 1) or client in done or reader.get("captureFailure"):
            continue
        dom = (reader.get("latestObservation") or {}).get("dom") or {}
        elapsed = dom.get("elapsedMilliseconds")
        delivery = browser_delivery(dom.get("delivery"))
        if type(elapsed) is int and elapsed >= 0 and delivery:
            # No complete sampling window, so never infer a shortfall or a pass.
            delivery.pop("expectedFrameSampleShortfall", None)
            result.append({"client": client, "phase": phase, "elapsedMilliseconds": elapsed,
                           "delivery": delivery})
            add_browser_handoff(result[-1], dom["delivery"], data)
            done.add(client)
    return result


def pipeline_pressure(data):
    """Separate current queue levels from lifetime failures at each restart."""
    phases = {"online mixed steady load": "online", "before outage": "beforeOutage",
              "waiting for fresh recovery baseline": "waitingForBaseline", "live recovery": "recovery"}
    snapshots = [(phases[w["phase"]], w.get("health")) for w in data.get("windows", [])
                 if w.get("phase") in phases]
    snapshots.extend((key, data.get(key)) for key in ("failureHealth", "finalHealth"))
    journals = ("forward-connection-journal", "network-log", "runtime-audit", "performance-log")
    fields = {
        "calculation-history": ("accepted", "committed", "failedCycles", "rejected", "ramPending",
                                "durablePending", "oldestPendingMilliseconds"),
        "history-batches": ("failures", "rejected", "pendingBatches", "pendingUpdates"),
        **{name: ("failed", "rejected", "memoryPending", "durablePending") for name in journals},
    }
    groups = {}
    for phase, snapshot in snapshots:
        for check in (snapshot or {}).get("checks", []):
            name = check.get("name")
            if name not in fields:
                continue
            group = groups.setdefault(phase, {}).setdefault(name, {"samples": 0, "nonOk": 0,
                                                                  "unparsed": 0, "maximum": {}})
            group["samples"] += 1
            group["nonOk"] += int(check.get("status") != "ok")
            detail = check.get("detail")
            try:
                if not isinstance(detail, str):
                    raise ValueError
                if name == "calculation-history":
                    counters = json.loads(detail.partition("; stats=")[2])
                else:
                    counters = dict(re.findall(r"(?:^|; )([a-zA-Z]+)=([0-9]+)(?=;|$)", detail))
                values = {key: unsigned_counter(counters[key]) for key in fields[name]}
                if name in journals:
                    values.update({key: unsigned_counter(counters[key]) for key in
                                   ("committed", "retries", "conflicts", "oldestPendingMs", "storageError",
                                    "deliveryBlocked") if key in counters})
            except (TypeError, ValueError, KeyError, RecursionError):
                group["unparsed"] += 1
                continue
            for key, value in values.items():
                group["maximum"][key] = max(value, group["maximum"].get(key, 0))
    return groups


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
    browser_limit = data.get("targets", {}).get("limits", {}).get("browserP95Milliseconds")
    result = {"schemaVersion": 1, "mode": data["mode"], "complete": data["complete"],
              "lastPhase": data["phase"], "recoveryTiming": timing,
              "liveCatchupMilliseconds": data.get("liveCatchup", {}).get("actualCatchupMilliseconds"),
              "browser": [browser_measurement(r, browser_limit, data) for r in data.get("browser", [])]}
    interrupted = interrupted_delivery(data)
    if interrupted:
        result["interruptedBrowser"] = interrupted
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
    annotate_slow_frames(result["browser"] + interrupted, result["diagnostics"].get("stalls", {}))
    pressure = pipeline_pressure(data)
    if pressure:
        result["diagnostics"]["pipelinePressure"] = pressure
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
