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


def milliseconds(iso):
    return round(datetime.fromisoformat(iso.replace("Z", "+00:00")).timestamp() * 1000)


def distribution(samples):
    values = sorted(samples)
    n = len(values)
    return dict(count=n, mean=round(sum(values) / n, 3), maximum=values[-1],
                **{f"p{p}": values[math.ceil(n * p / 100) - 1] for p in (50, 95, 99)})


EVENT = re.compile(r"\b(OBSERVATION_TRANSPORT_TIMING|RECOVERY_(?:INPUT_TIMING|INBOX_TIMING|"
                   r"DISPATCH_(?:ENQUEUE|WAIT|SELECTED|WORKER|PERSISTED|COMPLETED)))\s+(.+)")
STAMP = re.compile(r"\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d\.\d+(?:Z|[+-]\d\d:\d\d)?")
TRANSPORT = ("oldestAckMillis", "inFlightFrames", "inFlightBytes", "peakFrames", "peakBytes",
             "pendingWrites", "pendingBytes", "pendingReceipts", "retainedCount", "retainedBytes",
             "lastWriteMicros")
COSTS = {"frames", "records", "queue_before", "queue_after", "queue_frames", "pending_frames",
         "wire_bytes", "bytes", "remaining_ms"}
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
                if kind == "OBSERVATION_TRANSPORT_TIMING":
                    try:
                        stats = json.loads(body)
                        data = {key: int(stats[key]) for key in TRANSPORT if stats.get(key) is not None}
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
        # Record checkpoint progress independently of SQL row throughput.
        # Age is a signed LSN difference, not the amount of free log space.
        sql = sample.get("mysql") or {}
        if "Innodb_redo_log_current_lsn" in sql and "Innodb_redo_log_checkpoint_lsn" in sql:
            row["redoAgeBytes"] = (int(sql["Innodb_redo_log_current_lsn"])
                                   - int(sql["Innodb_redo_log_checkpoint_lsn"]))
        for key, field in (("Innodb_buffer_pool_pages_flushed", "pagesFlushed"),
                           ("Innodb_data_fsyncs", "dataFsyncs"),
                           ("Innodb_data_written", "dataBytesWritten"),
                           ("Innodb_os_log_written", "redoBytesWritten")):
            if key in sql:
                row[field] = int(sql[key])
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
    result["mysqlConfiguration"] = {key: settings[key] for key in (
        "version", "innodb_redo_log_capacity", "innodb_buffer_pool_size", "innodb_io_capacity",
        "innodb_io_capacity_max", "innodb_flush_log_at_trx_commit", "sync_binlog",
        "innodb_flush_method", "innodb_use_fdatasync") if key in settings}
    result["diagnostics"] = parse_logs(logs or Path(str(path) + ".diagnostics"), bounds)
    result["measurements"] = {}
    for phase, (start, end) in bounds.items():
        samples = [w for w in data["windows"] if start <= milliseconds(w["at"]) <= end]
        if phase == "recovery" and not data.get("recovery") and data.get("failureRuntime") and data.get("failureRaw"):
            samples.append({"at": data["finishedAt"], "runtime": data["failureRuntime"], "raw": data["failureRaw"]})
        stream = data.get("initial", {}).get("raw", {}).get("streamId")
        result["measurements"][phase] = {"milliseconds": end - start, **summarize_samples(samples, stream, start)}
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("evidence", type=Path)
    parser.add_argument("--logs", type=Path, help="Directory containing scada.log and forward.log")
    args = parser.parse_args()
    print(json.dumps(summarize(args.evidence, args.logs), indent=2, ensure_ascii=False))
