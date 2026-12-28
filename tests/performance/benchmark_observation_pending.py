#!/usr/bin/env python3
"""Compare isolated Forward pending limits using artificial SQLite writer pauses.

One executable compares the previous budgets with the product defaults. The producer runs at 4080/s in
128-row batches for 3s and 6s, stopping at the first refused batch. The separate
unpaced text sample stresses byte accounting. This is not an fsync benchmark.
"""
import argparse
import json
import os
from pathlib import Path
import subprocess
import tempfile


def check(ok, message):
    if not ok:
        raise ValueError(message)


def validate(row, scenario, variant):
    status = row["afterDrain"]
    budget = 16384 if variant == "baseline" else 32768
    check(status["maximumPendingWrites"] == budget and int(status["maximumPendingBytes"]) == 2048 * budget,
          "unexpected pending budget")
    expected = "bytes" if scenario == "bytes" else (
        "writes" if scenario == "6s" and variant == "baseline" else "")
    seconds = 0 if scenario == "bytes" else int(scenario[0])
    check(row["schemaVersion"] == 1 and row["scenario"] == scenario, "wrong benchmark response")
    check(row["temporaryDirectoryRemoved"], "temporary SQLite files remain")
    check(row["plannedRows"] == (seconds * 4080 if seconds else 16384), "wrong input size")
    check(row["pacedRowsPerSecond"] == (4080 if seconds else 0)
          and row["pauseMicros"] >= seconds * 1_000_000, "incorrect artificial pause")
    accepted, charge = row["acceptedRows"], row["acceptedChargeBytes"]
    rejected, refused_charge = row["rejectedRows"], row["rejectedChargeBytes"]
    check(accepted > 0 and charge > 0 and accepted + rejected == row["offeredRows"]
          and row["offeredRows"] + row["notOfferedRows"] == row["plannedRows"], "offer accounting")
    check(accepted == row["pendingRows"] == status["peakPendingWrites"]
          and charge == int(row["pendingBytes"]) == int(status["peakPendingBytes"]), "pending credit peak")
    check(accepted <= status["maximumPendingWrites"] and charge <= int(status["maximumPendingBytes"]),
          "pending limit exceeded")
    check(status["pendingWrites"] == 0 and int(status["pendingBytes"]) == 0, "credit leak")
    row["releasedRows"] = accepted - status["pendingWrites"]
    row["releasedChargeBytes"] = charge - int(status["pendingBytes"])
    check(accepted == row["committedRows"] == status["retainedCount"]
          and row["committedRecordBytes"] == int(status["retainedBytes"])
          and row["acceptedBatches"] == int(status["committedBatches"]), "commit accounting")
    check(row["acceptedPointsSha256"] == row["durablePointsSha256"]
          and row["initialGap"] == "captureStarted" and row["closingSequence"] == accepted + 2
          and row["closingGap"] == ("capacityExceeded" if expected else "captureStopped"),
          "invalid durable prefix or gap")
    first = row["firstPendingRejection"]
    check(first == status["firstPendingRejection"] and int(status["pendingRejections"]) == int(bool(expected)),
          "first rejection was lost or repeated")
    if expected:
        check(first.get("limit") == expected and row["failureCode"] == "OBSERVATION_PENDING_LIMIT",
              f"expected a {expected} refusal")
        check(0 < rejected <= row["batchRows"] and row["firstRejectedStoreSequence"] == accepted + 1
              and first["pendingWrites"] == accepted and int(first["pendingBytes"]) == charge
              and first["incomingWrites"] == rejected and int(first["incomingBytes"]) == refused_charge,
              "first refused batch accounting")
        check((accepted + rejected > status["maximumPendingWrites"]) == (expected == "writes")
              and (charge + refused_charge > int(status["maximumPendingBytes"])) == (expected == "bytes"),
              "wrong refusal threshold")
    else:
        check(not first and not row["failureCode"] and row["cleanMaintenanceClose"]
              and accepted == row["plannedRows"] and rejected == refused_charge == 0, "unexpected rejection")
    for metric in ("maximumQueueWaitMicros", "maximumWriteMicros", "maximumCommitMicros"):
        check(int(status[metric]) >= 0, f"invalid {metric}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--output", type=Path, help="save full JSON including queue status and SHA-256 evidence")
    args = parser.parse_args()
    root = args.build_dir.resolve() / "tests" / "forward"
    binary = root / "forward_observation_pending_benchmark"
    check(binary.is_file(), f"build {binary.name} first")
    rows = []
    for scenario in ("3s", "6s", "bytes"):
        for variant in ("baseline", "candidate"):
            with tempfile.TemporaryDirectory(prefix="forward-pending-run-") as temp:
                result = subprocess.run([str(binary), scenario, variant], check=True, stdout=subprocess.PIPE,
                                        timeout=90, env={**os.environ, "TMPDIR": temp})
                check(not any(Path(temp).iterdir()), "benchmark left temporary files")
            row = json.loads(result.stdout)
            row["variant"] = variant
            validate(row, scenario, variant)
            rows.append(row)
            status = row["afterDrain"]
            print(f"{variant:7} {scenario:5} accepted={row['acceptedRows']}/{row['plannedRows']} "
                  f"committed={row['committedRows']} peakBytes={status['peakPendingBytes']} "
                  f"firstRefusal={row['firstPendingRejection'].get('limit', 'none')} "
                  f"gap={row['closingGap']} drainMs={row['drainMicros']/1000:.1f}", flush=True)
    check(rows[0]["acceptedPointsSha256"] == rows[1]["acceptedPointsSha256"], "3s input mismatch")
    check(rows[0]["afterDrain"]["maximumPendingWrites"] < rows[1]["afterDrain"]["maximumPendingWrites"]
          and int(rows[0]["afterDrain"]["maximumPendingBytes"]) < int(rows[1]["afterDrain"]["maximumPendingBytes"]),
          "pending limits do not distinguish the variants")
    report = {"schemaVersion": 1, "scope": "artificial writer pauses and unpaced byte saturation", "runs": rows}
    if args.output:
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    else:
        print(json.dumps(report))


if __name__ == "__main__":
    main()
