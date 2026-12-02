"""Offline recovery benchmark using archived, formally committed loopback test data."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import socket
import subprocess
import tempfile
import time
from fixture_archive import inspect

BASE = Path(__file__).resolve().parent
ARCHIVE_PREFIX = "/tmp/powercommscada_integration_mysql_runtime_bundle-"
ARCHIVES = {
    "aodbse": "70a02fecad4e7791c3f28dcba35aa9f2c1632cb7484d547c210c59983bd4eee2",
    "xOFOCf": "c976de2e8424c68baeb6b502629fa89f8b2fb9ca6aade9c6d48eb1cc97617850",
    "LzCBjZ": "93b6286c997dc49687c4441ead8dc5c5e0406f183b00d5252cef9864cf48d44f",
}
NODE = "formal-node-200000-gi"
PUBLISH = "formal-batch-200000-gi"
OWNER = "formal-test"


def check(ok, message):
    if not ok:
        raise ValueError(message)


def inspect_archive(archive, expected, original, exhaustive=False):
    check(not (archive / "forwarder.lock").exists(), "active node cannot be used directly; export its committed fixture first")
    _, _, ports = inspect(archive, expected, original, exhaustive)
    ordered, output = ports["inputs"], ports["output"]
    # Probe exclusive local listener availability before copying any test data.
    for port in [*ordered, output]:
        with socket.socket() as probe:
            probe.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
            try:
                probe.bind(("127.0.0.1", port))
                probe.listen()
            except OSError as exc:
                raise ValueError(f"loopback port {port} busy") from exc
    return archive, {"inputs": ordered, "output": output}


def process_rss(pid):
    try:
        fields = (Path("/proc") / str(pid) / "status").read_text().splitlines()
    except (FileNotFoundError, ProcessLookupError):
        return {}
    return {key: int(value.split()[0]) for line in fields if ":" in line
            for key, value in [line.split(":", 1)] if key in ("VmRSS", "VmHWM")}


def monitor_fixture(command, env, folder):
    with (folder / "fixture.log").open("w") as log, subprocess.Popen(command, env=env, stdout=log, stderr=subprocess.STDOUT) as proc, (folder / "resources.jsonl").open("w") as output:
        while proc.poll() is None:
            try:
                children = (Path("/proc") / str(proc.pid) / "task" / str(proc.pid) / "children").read_text().split()
            except (FileNotFoundError, ProcessLookupError):
                children = []
            sample = {"monoUs": time.monotonic_ns() // 1000, "fixture": process_rss(proc.pid),
                      "children": {pid: process_rss(pid) for pid in children}}
            output.write(json.dumps(sample) + "\n")
            output.flush()
            try:
                proc.wait(timeout=1)
            except subprocess.TimeoutExpired:
                pass
        if proc.returncode:
            raise subprocess.CalledProcessError(proc.returncode, command)


def run_one(archive, ports, mode, folder, forward, fixture, observed=False):
    data = folder / "node-data"
    data.mkdir(mode=0o700, parents=True)
    # Preserve the archived node's queue content, applied pointer, and its original bundle files.
    # Its absolute authority path is registered for this new, stopped test copy by the public migration CLI.
    for name in ("events.db", "protocol-authority-1.db", "observations-authority-1.db", "forwarding-authority-1.db"):
        check(all(not (archive / (name + ending)).exists() for ending in ("-wal", "-shm", "-journal")),
              "archive has an open or uncheckpointed SQLite queue")
        if (archive / name).exists(): shutil.copy2(archive / name, data / name)
    shutil.copy2(archive / "applied.json", data / "applied.json")
    subprocess.run(["cp", "-a", "--reflink=auto", str(archive / "applied.json.bundles"), str(data)], check=True)
    ports_file = folder / "ports.json"
    ports_file.write_text(json.dumps(ports))
    timeline = folder / "timeline.jsonl"
    env = os.environ.copy()
    env.update(POWERCOMMSCADA_TEST_RESTART_TIMELINE=str(timeline), POWERCOMMSCADA_TEST_RESTART_POINTS="200000",
               POWERCOMM_IEC104_BATCH_INPUT="0", POWERCOMM_IEC104_BATCH_OUTPUT=str(mode),
               POWERCOMMSCADA_TEST_OBSERVED_BATCH=str(int(observed)),
               QT_LOGGING_RULES="powercomm.comm.packet.*=false",
               LD_PRELOAD="/lib/x86_64-linux-gnu/libjemalloc.so.2",
               MALLOC_CONF="background_thread:true,dirty_decay_ms:5000,muzzy_decay_ms:5000",
               POWERCOMMSCADA_TEST_TRACE_ACTIVATION_STOP="1")
    migration = [str(forward), "--authority-action", "migrate-managed", "--authority-expected-generation", "0",
                 "--authority-actor", "disposable-restart-fixture", "--authority-reason",
                 "Restore a copy of the formally committed loopback test snapshot to a fresh temporary path",
                 "--data-dir", str(data), "--managed-node-id", NODE, "--managed-authority-id", OWNER,
                 "--managed-snapshot", str(data / "applied.json")]
    with (folder / "authority-migration.log").open("w") as log:
        subprocess.run(migration, check=True, stdout=log, stderr=subprocess.STDOUT)
    meta = {"boundary": "isolated Forward + simulated IEC104 input + strict receiver",
            "archive": str(archive), "manifestSha256": json.loads((archive/"applied.json").read_bytes())["manifestSha256"],
            "queueSnapshot": (archive/"events.db").exists(),
            "batchInput": 0, "batchOutput": mode, "observedBatch": observed, "qtLoggingRules": env["QT_LOGGING_RULES"],
            "diagnosis": env.get("POWERCOMMSCADA_TEST_OUTPUT_DIAGNOSIS", "0") == "1",
            "receiverTiming": "connect at first fresh input and request GI immediately after all 200000 inputs and 80 source GIs",
            "forwardSha256": hashlib.sha256(forward.read_bytes()).hexdigest(),
            "fixtureSha256": hashlib.sha256(fixture.read_bytes()).hexdigest(), "allocator": env["LD_PRELOAD"], "mallocConf": env["MALLOC_CONF"],
            "forward": str(forward), "channels": 80, "sourcePoints": 200000,
            "sourceDirectoryWrites": False}
    (folder / "run.json").write_text(json.dumps(meta, indent=2) + "\n")
    print(f"recording mode {mode} in {folder}", flush=True)
    try:
        monitor_fixture([str(fixture), str(forward), str(data), str(ports_file)], env, folder)
        meta["exitCode"] = 0
    except subprocess.CalledProcessError as exc:
        meta["exitCode"] = exc.returncode
        raise
    finally:
        (folder / "run.json").write_text(json.dumps(meta, indent=2) + "\n")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--archive", choices=ARCHIVES)
    parser.add_argument("--archive-root", type=Path, default=Path("/tmp"))
    parser.add_argument("--fixture-source", type=Path, help="Original stopped formal node or exported fixture directory")
    parser.add_argument("--expected-manifest-sha256", help="Expected SHA-256 of the formally committed manifest for --fixture-source")
    parser.add_argument("--mode", choices=("0", "1", "both"), default="both")
    parser.add_argument("--forward", type=Path, default=BASE.parent / "powercomm-forwarderd-profile")
    parser.add_argument("--fixture", type=Path, default=BASE / "fixture")
    parser.add_argument("--inspect-only", action="store_true")
    parser.add_argument("--compare-observed", type=Path, help="Directory containing the matching default and candidate Forward binaries")
    args = parser.parse_args()
    if args.fixture_source:
        check(bool(args.expected_manifest_sha256) and not args.archive, "--fixture-source requires --expected-manifest-sha256 and no --archive")
        src=args.fixture_source.resolve(strict=True)
        original=src/"applied.json"
        if (src/"fixture-origin.json").is_file():
            origin=json.loads((src/"fixture-origin.json").read_bytes())
            original=Path(origin["originalSnapshot"])
            check(original.is_absolute() and original.name=="applied.json"
                  and origin["authoritySha256"]==hashlib.sha256((src/"authority.json").read_bytes()).hexdigest()
                  and origin["manifestSha256"]==args.expected_manifest_sha256,"invalid export provenance")
        archive,ports=inspect_archive(src,args.expected_manifest_sha256,original,True)
    else:
        check(not args.expected_manifest_sha256,"specify --fixture-source when providing its expected digest")
        for name in ([args.archive] if args.archive else ARCHIVES):
            try:
                original=Path(ARCHIVE_PREFIX+name)/"applied.json"
                archive,ports=inspect_archive(args.archive_root/original.parent.name,ARCHIVES[name],original)
                break
            except (ValueError, KeyError, OSError) as exc:
                print(f"{name}: {exc}", flush=True)
        else:
            raise SystemExit("No available archived fixture")
    print(f"loopback fixture {archive.name}, sources={len(ports['inputs'])}, outputPort={ports['output']}", flush=True)
    if args.inspect_only:
        return
    result = Path(tempfile.mkdtemp(prefix="run-", dir=BASE))
    if args.compare_observed:
        check(os.getenv("POWERCOMMSCADA_TEST_OUTPUT_DIAGNOSIS", "0")=="0", "diagnosis must be disabled for observed comparison")
        for label in ("default", "candidate"):
            forward = (args.compare_observed / ("powercomm-forwarderd-" + label)).resolve(strict=True)
            run_one(archive, ports, 0, result / label, forward, args.fixture.resolve(), observed=(label=="candidate"))
        return
    for mode in ([0, 1] if args.mode == "both" else [int(args.mode)]):
        run_one(archive, ports, mode, result / f"mode-{mode}", args.forward.resolve(), args.fixture.resolve())


if __name__ == "__main__":
    main()
