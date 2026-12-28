#!/usr/bin/env python3
"""Run real MySQL repositories and the browser/Forward loop in disposable databases.

Linux development acceptance only. Uses installed MySQL 8 binaries, never a
running system database. All listeners bind loopback; temporary data is deleted
after the processes stop. Dependencies and commands are documented in README.md.
"""

# Explicit test support paths; no production import depends on these modules.
import sys
from pathlib import Path
_test_root = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(_test_root / "tests/support"))
sys.path.insert(0, str(_test_root / "tests/acceptance"))
import argparse
from datetime import datetime
import json
import math
import os
from pathlib import Path
import re
import shutil
import secrets
import signal
import socket
import subprocess
import sys
import tempfile
import time

from installed_runtime import product_environment, resolve_product_executable, validate_product_overrides


def complete_arguments(args):
    """Keep thin scenario wrappers compatible with the common runner's flags."""
    defaults = vars(create_parser().parse_args(["--build-dir", str(args.build_dir)]))
    defaults.update(vars(args))
    return argparse.Namespace(**defaults)


def required_capture_participants(args, environ):
    """Require the populated streams actually exercised by each browser scene.

    Calculation publication exits through its own analog-only scenario before
    the common SOE flow. LOOP_EVENTS also enables the fixture's transport and
    must not be mistaken for evidence that this scenario produced SOE rows.
    """
    args = complete_arguments(args)
    required = {"project.metadata", "project.revisions", "project.channels", "project.logicalPoints",
                "identity.accounts", "identity.authorization", "realtime.pointCheckpoints"}
    if args.screens or args.cad:
        required.add("screens.scenes")
    if args.equipment or args.project_templates or args.calculations or args.equipment_scope:
        required.add("equipment.directory")
    if args.project_templates:
        required.update({"equipment.operations", "alarm.rules"})
    if args.equipment_scope:
        required.update({"equipment.pointAssignments", "equipment.scopeSecurity",
                         "equipment.scopePlans", "equipment.scopeOperations"})
    if args.calculations:
        required.update({"history.samples", "history.calculatedSamples",
                         "project.calculationConfiguration", "project.calculationOperations",
                         "project.forwardingConfiguration", "project.forwardingOperations",
                         "project.nodeRuntimeArtifacts", "project.publicationTasks",
                         "project.publicationBatches", "project.publicationBatchNodes",
                         "project.publicationBatchOperations", "equipment.operations",
                         "alarm.rules", "alarm.runtimeStates", "alarm.transitions"})
    else:
        required.add("history.eventSamples" if environ.get("POWERCOMMSCADA_LOOP_EVENTS") == "1"
                     else "history.samples")
        if args.forwarding:
            required.update({"project.forwardingConfiguration", "event.inputs", "event.inputStreamCheckpoints"})
        if args.alarms:
            required.update({"alarm.rules", "alarm.runtimeStates", "alarm.transitions",
                             "alarm.recoveryAnchors", "alarm.recoveryCheckpoints"})
        if args.observation_mono:
            required.update({"alarm.rules", "alarm.runtimeStates", "alarm.transitions",
                             "alarm.observationMonoHeads", "alarm.observationMonoBoundaries",
                             "alarm.recoveryAnchors", "alarm.recoveryObservationBoundaries",
                             "alarm.recoveryObservationStreams", "alarm.recoveryObservations",
                             "alarm.recoveryObservationOperations", "alarm.recoveryObservationInstallations"})
        if args.history_governance:
            required.update({"history.retention", "history.retentionTasks"})
    if args.control:
        required.add("control.commands")
    return required


def validate_populated_capture(counts, args, environ):
    missing = sorted(participant for participant in required_capture_participants(args, environ)
                     if counts.get(participant, 0) <= 0)
    if missing:
        raise RuntimeError("Expected populated participant was missing from full capture: " + ", ".join(missing))


def warm_disposable_password_authentication(mysql, port, username, password):
    """Prime caching_sha2 through native RSA on the owned non-TLS fault daemon."""
    result = subprocess.run([mysql, "--no-defaults", "--protocol=TCP", "--host=127.0.0.1",
                             f"--port={port}", f"--user={username}", "--ssl-mode=DISABLED",
                             "--get-server-public-key", "--execute=SELECT 1"],
                            env={**os.environ, "MYSQL_PWD": password},
                            stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True, timeout=10)
    if result.returncode:
        match = re.search(r"ERROR\s+(\d+)", result.stderr or "")
        code = int(match.group(1)) if match else 0
        raise RuntimeError(f"Disposable MySQL password authentication failed (nativeErrorCode={code})")


def stop_disposable_mysql(server, client, client_env):
    """Always reap our own child, even if the graceful shutdown client hangs."""
    if server.poll() is not None:
        return
    deadline = time.monotonic() + 90
    try:
        # Some AppArmor profiles only permit shutdown over the private socket.
        # Slow initialization can outlive the startup probe. If that probe
        # failed, the first SHUTDOWN can also precede socket readiness.
        while server.poll() is None:
            result = subprocess.run(client + ["-e", "SHUTDOWN"], env=client_env,
                                    stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=10)
            if result.returncode == 0 or deadline - time.monotonic() < 15:
                break
            try:
                server.wait(timeout=1)
                return
            except subprocess.TimeoutExpired:
                continue
    finally:
        try:
            server.wait(timeout=max(0, deadline - time.monotonic()))
        except (subprocess.TimeoutExpired, KeyboardInterrupt) as error:
            if server.poll() is None:
                server.kill()
                server.wait(timeout=10)
            if isinstance(error, KeyboardInterrupt):
                raise


def cleanup_disposable_runtime(root, server, evidence_path=None):
    """Never remove an active datadir or report cleanup merely from exit code 0."""
    stopped = server is None or server.poll() is not None
    deleted = False
    try:
        if stopped:
            try:
                shutil.rmtree(root)
                deleted = not root.exists()
            except OSError:
                print("Disposable runtime directory could not be removed; cleanup remains incomplete", flush=True)
        else:
            print(f"MySQL PID {server.pid} is still running; preserved {root}", flush=True)
    finally:
        if evidence_path is not None:
            with evidence_path.open("x") as output:
                os.fchmod(output.fileno(), 0o600)
                json.dump({"schemaVersion": 1, "mysqlStopped": stopped,
                           "ephemeralDataAndSecretsDeleted": deleted,
                           "cleanupCompleted": stopped and deleted}, output, indent=2)
                output.write("\n")
    return stopped and deleted


def mixed_environment(environ):
    """Select the mixed scenario from its flags, never stale shell switches."""
    excluded = ("POWERCOMMSCADA_LOOP_", "POWERCOMMSCADA_CONTROL_",
                "POWERCOMMSCADA_AUTOMATIC_", "POWERCOMMSCADA_SCOPE_COMMIT_")
    return {key: value for key, value in environ.items()
            if not key.startswith(excluded) and key != "POWERCOMMSCADA_TEST_OFFLINE_REPLACEMENT"}


def run_mixed_browser(command, env, timeout):
    """Give this owned Node session time to clean its native children on cancel."""
    child = subprocess.Popen(command, env=env, start_new_session=True)
    try:
        code = child.wait(timeout=timeout)
    except BaseException:
        # SIGTERM reaches Node alone first: its mixed-only handler closes the
        # browser and asks the fixture to stop products and delete its secrets.
        if child.poll() is None:
            try:
                child.send_signal(signal.SIGTERM)
            except ProcessLookupError:
                pass
        try:
            child.wait(timeout=45)
        except (subprocess.TimeoutExpired, KeyboardInterrupt):
            # This PGID is exactly the session created above, never a host or
            # database group. Escalation is limited to its remaining children.
            try:
                os.killpg(child.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
            child.wait(timeout=10)
        raise
    if code:
        raise subprocess.CalledProcessError(code, command)


def validate_recovery_timing(evidence, targets, caught_up, completed):
    """Both browser snapshots are mandatory; the 60 s objective is reported separately."""
    timing = evidence.get("recoveryTiming")
    if not isinstance(timing, dict):
        raise RuntimeError("Missing auxiliary recovery timing")
    revision = evidence.get("initial", {}).get("point", {}).get("configRevision")
    clients = timing.get("clients")
    if not revision or not isinstance(clients, list) or len(clients) != targets["browserClients"]:
        raise RuntimeError("Missing recovery clients or published revision")
    first = timing.get("firstCurrentMilliseconds")
    http = timing.get("httpReadyMilliseconds")
    if type(first) is not int or type(http) is not int or not 0 <= http <= first:
        raise RuntimeError("Invalid recovery timing for HTTP and first current reading")
    try:
        started = datetime.strptime(timing["startedAt"], "%Y-%m-%dT%H:%M:%S.%f%z")
    except (KeyError, TypeError, ValueError) as error:
        raise RuntimeError("Missing recovery start time") from error
    started_ms = round(started.timestamp() * 1000)
    readers = evidence.get("readerSockets")
    if not isinstance(readers, list) or len(readers) != len(clients):
        raise RuntimeError("Missing recovery socket evidence")
    times = []
    for index, client in enumerate(clients):
        if not isinstance(client, dict) or client.get("client") != index \
                or type(client.get("socketId")) is not int or client["socketId"] < 1 \
                or client.get("points") != targets["subscribedPointsPerClient"] \
                or client.get("activeRevisionId") != revision \
                or type(client.get("currentMilliseconds")) is not int \
                or not first <= client["currentMilliseconds"] <= caught_up:
            raise RuntimeError("Invalid recovery client snapshot")
        reader = readers[index]
        try:
            sockets = reader["renderStart"]["transport"]["sockets"]
            matches = [item for item in sockets if item["id"] == client["socketId"]]
            socket, = matches
            if reader["client"] != index or socket["activeRevisionId"] != revision \
                    or len(socket["references"]) != client["points"] or socket["closedAt"] is not None \
                    or not client.get("pointStreamId") or socket["firstCurrentStreamId"] != client["pointStreamId"] \
                    or socket["invalidFrames"] or socket["resyncRequired"] or not socket["catalogId"] \
                    or not started_ms <= socket["createdAt"] <= socket["firstCurrentAt"] \
                    or socket["firstCurrentAt"] != started_ms + client["currentMilliseconds"]:
                raise ValueError()
        except (KeyError, TypeError, ValueError) as error:
            raise RuntimeError("Inconsistent recovery socket evidence") from error
        times.append(client["currentMilliseconds"])
    both = max(times)
    if timing.get("bothCurrentMilliseconds") != both or timing.get("targetMilliseconds") != 60000 \
            or timing.get("targetMet") is not (both <= 60000) \
            or timing.get("completedMilliseconds") != completed or caught_up > completed \
            or both + 30000 > completed:
        raise RuntimeError("Inconsistent dual-client recovery timing or observation interval")
    validate_business_handoff(evidence, targets, caught_up)


def validate_business_handoff(evidence, targets, caught_up):
    """Display may lead catch-up. Require a matching new durable boundary before success."""
    timing = evidence["recoveryTiming"]
    catchup = evidence["liveCatchup"]
    frontier = int(catchup["offlineFrontier"])
    raw = evidence["initial"].get("raw", {})
    previous = evidence["beforeOutage"].get("point", {}).get("streamId")
    if not previous or not timing.get("firstCurrentStreamId") or timing["firstCurrentStreamId"] == previous \
            or any(client["pointStreamId"] == previous for client in timing["clients"]):
        raise RuntimeError("Recovery must use fresh point streams")

    def counter(value):
        if not isinstance(value, str) or not re.fullmatch(r"0|[1-9][0-9]{0,19}", value):
            raise ValueError()
        return int(value)

    for name in ("firstCurrent", "bothCurrent"):
        try:
            sample = timing[name + "Backlog"]
            start, end = sample["startedMilliseconds"], sample["sampledMilliseconds"]
            if type(start) is not int or type(end) is not int \
                    or not timing[name + "Milliseconds"] <= start <= end <= caught_up \
                    or sample["streamId"] != raw["streamId"] or counter(sample["offlineFrontier"]) != frontier \
                    or counter(sample["nextSequence"]) < frontier \
                    or counter(sample["nextSequence"]) - counter(sample["ackNextSequence"]) != counter(sample["pendingSequenceSpan"]) \
                    or max(0, frontier - counter(sample["rawNextSequence"])) != counter(sample["offlineRemaining"]):
                raise ValueError()
        except (KeyError, TypeError, ValueError) as error:
            raise RuntimeError("Inconsistent backlog evidence for " + name) from error
    try:
        boundary = catchup["businessBoundary"]
        point = evidence["liveRecoveryEnd"]["point"]
        observed = timing["businessBoundaryObservedMilliseconds"]
        if type(observed) is not int or not timing["bothCurrentMilliseconds"] <= observed <= caught_up \
                or not boundary["boundaryId"] or boundary["rawPrefixPersisted"] is not True \
                or boundary["captureClosed"] is not False or boundary["checkpointCount"] != targets["alarmRules"] \
                or not frontier <= counter(boundary["nextSequence"]) <= counter(boundary["receivedNextSequence"]) \
                or any(boundary[key] != raw[key] for key in ("streamId", "captureId", "monotonicEpoch")) \
                or boundary["configRevision"] != evidence["initial"]["point"]["configRevision"] \
                or point["availability"] != "current" or boundary["pointStreamId"] != point["streamId"] \
                or point["streamId"] == previous or not point["streamId"] \
                or any(boundary[key] != point[key] for key in ("sessionEpoch", "instanceId", "configRevision")) \
                or any(client["businessStreamId"] != point["streamId"] for client in timing["clients"]):
            raise ValueError()
    except (KeyError, TypeError, ValueError) as error:
        raise RuntimeError("Unproven recovery business boundary or browser handoff") from error


def validate_auxiliary_mixed_evidence(filename, mode, targets):
    """Require the selected frozen workload and real durations after exit 0."""
    path = Path(filename)
    try:
        cleanup = json.loads(Path(str(path) + ".runtime-cleanup.json").read_text())
        evidence = json.loads(path.read_text())
    except (OSError, ValueError) as error:
        raise RuntimeError("Auxiliary mixed success requires readable result and runtime cleanup evidence") from error
    if not isinstance(cleanup, dict) or cleanup.get("schemaVersion") != 1 \
            or cleanup.get("interrupted") is not False \
            or any(cleanup.get(field) is not True for field in (
                "browserClosed", "fixtureStopped", "fixtureExitedNormally",
                "fixtureFilesDeleted", "cleanupCompleted")):
        raise RuntimeError("Auxiliary mixed runtime cleanup was not proven complete")
    if not isinstance(evidence, dict) or evidence.get("schemaVersion") != 1 \
            or evidence.get("scope") != "auxiliary-mixed-real-chain" \
            or evidence.get("complete") is not True or "failure" in evidence:
        raise RuntimeError("Auxiliary mixed result is not complete")
    if evidence.get("mode") != mode or evidence.get("qualified") is not (mode == "qualified"):
        raise RuntimeError("Auxiliary mixed result mode or qualification does not match this run")
    profile = targets["modes"][mode]
    if evidence.get("targets") != targets or evidence.get("profile") != profile:
        raise RuntimeError("Auxiliary mixed result does not match the frozen workload profile")
    durations = evidence.get("durations")
    if not isinstance(durations, dict):
        raise RuntimeError("Auxiliary mixed result lacks measured phase durations")
    for phase in ("online", "offline"):
        measured = durations.get(phase + "Milliseconds")
        if isinstance(measured, bool) or not isinstance(measured, (int, float)) \
                or not math.isfinite(measured) or measured < profile[phase + "Seconds"] * 1000:
            raise RuntimeError("Auxiliary mixed measured " + phase + " phase was shorter than its frozen target")
    recovery = durations.get("recoveryMilliseconds")
    if isinstance(recovery, bool) or not isinstance(recovery, (int, float)) \
            or not math.isfinite(recovery) or recovery < 0:
        raise RuntimeError("Auxiliary mixed recovery duration is invalid")
    if mode != "overflow":
        catchup = evidence.get("liveCatchup")
        if not isinstance(catchup, dict) or catchup.get("offlinePrefixPersisted") is not True \
                or catchup.get("sourceRunning") is not True \
                or catchup.get("pendingMaximum") != 32768 \
                or type(catchup.get("steadySamples")) is not int or catchup["steadySamples"] < 3:
            raise RuntimeError("Auxiliary mixed catch-up during continuing source traffic was not proven")
        pending = catchup.get("pendingSequenceSpan")
        frontier = catchup.get("offlineFrontier")
        if not isinstance(pending, str) or not re.fullmatch(r"[0-9]+", pending) or int(pending) > 32768 \
                or not isinstance(frontier, str) or not re.fullmatch(r"[1-9][0-9]*", frontier):
            raise RuntimeError("Auxiliary mixed live backlog or offline frontier is invalid")
        caught_up = catchup.get("actualCatchupMilliseconds")
        budget = profile["recoverySeconds"] * 1000
        if isinstance(caught_up, bool) or not isinstance(caught_up, (int, float)) \
                or not math.isfinite(caught_up) or caught_up < 0 or caught_up > budget or recovery > budget:
            raise RuntimeError("Auxiliary mixed recovery exceeded its frozen time budget")
        validate_recovery_timing(evidence, targets, caught_up, recovery)
        from auxiliary_health import calculated_alarm_health
        if not calculated_alarm_health(evidence)["healthy"]:
            raise RuntimeError("Auxiliary mixed calculated alarm health is missing or degraded")
        source = evidence.get("source")
        raw = evidence.get("rawConservation")
        if (not isinstance(source, dict) or not isinstance(raw, dict)
                or not isinstance(source.get("completed"), str)
                or not re.fullmatch(r"[1-9][0-9]*", source["completed"])
                or raw.get("count") != source["completed"]):
            raise RuntimeError("Auxiliary mixed raw count does not match completed source observations")
    elif not isinstance(evidence.get("overflow"), dict) \
            or not isinstance(evidence["overflow"].get("tail"), dict) \
            or evidence["overflow"]["tail"].get("kind") != "gap" \
            or evidence["overflow"]["tail"].get("reason") != "capacityExceeded":
        raise RuntimeError("Auxiliary mixed overflow requires an explicit durable capacity gap")
    return evidence


# Deliberately fixed, disposable-server-only options. Compare each group
# against --no-defaults. Never apply a setting to a running server.
_BUFFER = ("--innodb-buffer-pool-size=536870912",)
_REDO = ("--innodb-redo-log-capacity=268435456",)
_IO = ("--innodb-io-capacity=2000", "--innodb-io-capacity-max=4000")
_FLUSH = ("--innodb-max-dirty-pages-pct=25", "--innodb-max-dirty-pages-pct-lwm=15",
          "--innodb-flushing-avg-loops=5")
_ODIRECT = ("--innodb-flush-method=O_DIRECT",)
_FDATASYNC = ("--innodb-use-fdatasync=ON",)
_DIRECT = _ODIRECT + _FDATASYNC
_DURABLE = ("--innodb-flush-log-at-trx-commit=1", "--sync-binlog=1")
_CAPACITY = _BUFFER + _REDO + _IO + _FLUSH + _DIRECT
_MANAGED_COMMON = ("--skip-log-bin", "--max-allowed-packet=268435456")
_MANAGED = ("--innodb-buffer-pool-size=67108864",) + _MANAGED_COMMON
MYSQL_RECOVERY_PROFILES = {
    "stock": (), "redo": _REDO, "io": _IO, "buffer": _BUFFER, "flush": _FLUSH,
    "odirect": _ODIRECT, "fdatasync": _FDATASYNC, "direct": _DIRECT, "redo-io": _REDO + _IO,
    "buffer-redo": _BUFFER + _REDO,
    "managed": _MANAGED, "managed-capacity": _MANAGED_COMMON + _CAPACITY,
    "managed-redo": _MANAGED + _REDO, "managed-io": _MANAGED + _IO,
    "managed-redo-io": _MANAGED + _REDO + _IO,
}


def mysql_profile_options(args):
    if getattr(args, "auxiliary_pressure_probe", False) and (
            args.mysql_recovery_profile != "managed" or args.auxiliary_mixed != "smoke"):
        raise RuntimeError("The pressure probe is restricted to disposable managed smoke tests")
    if args.mysql_recovery_profile:
        if not args.auxiliary_mixed or args.mysql_capacity_profile:
            raise RuntimeError("Recovery profiles require a separate disposable auxiliary mixed run")
        return [*MYSQL_RECOVERY_PROFILES[args.mysql_recovery_profile], *_DURABLE]
    if args.mysql_capacity_profile:
        if not (args.auxiliary_rtdb_points or args.auxiliary_mixed or args.partition_history):
            raise RuntimeError("The diagnostic capacity profile requires an explicit auxiliary or partition-history scene")
        return [*_CAPACITY, *_DURABLE]
    return []


def expected_mysql_settings(options):
    """Map fixed test-only mysqld options to their performance_schema names."""
    expected = {}
    for option in options:
        if option == "--skip-log-bin":
            expected["log_bin"] = "OFF"
            continue
        name, value = option.removeprefix("--").split("=", 1)
        expected[name.replace("-", "_")] = value
    return expected


def run(args):
    args = complete_arguments(args)
    if not 1 <= args.auxiliary_rtdb_seconds <= 1800:
        raise RuntimeError("auxiliary RTDB duration must be 1..1800 seconds")
    if args.patrol_linkage:
        incompatible = ("auxiliary_mixed", "auxiliary_rtdb_points", "calculations", "central_loop", "collector",
                        "control", "events", "forward_extended", "forwarding", "partition_browser", "partition_history",
                        "quick_forward_dangtian", "quick_patrol_forward", "reference_workbooks", "package_capture")
        if any(getattr(args, name) for name in incompatible):
            raise RuntimeError("Run the patrol-linkage scenario in a separate disposable instance")
        evidence = Path(args.patrol_linkage).resolve()
        if evidence.exists() or not evidence.parent.is_dir():
            raise RuntimeError("--patrol-linkage requires a new evidence file in an existing directory")
        args.only_browser = True
    mixed_profile = None
    if args.auxiliary_mixed:
        incompatible = ("auxiliary_rtdb_points", "screens", "cad", "package_capture", "control",
                        "equipment", "project_templates", "calculations", "observation_mono",
                        "history_governance", "equipment_scope", "forwarding", "alarms", "reconcile", "events",
                        "central_loop", "collector", "forward_extended", "partition_browser", "partition_history",
                        "quick_forward_dangtian", "quick_patrol_forward", "reference_workbooks")
        if any(getattr(args, name) for name in incompatible):
            raise RuntimeError("The auxiliary mixed workload runs as a separate isolated scenario")
        targets = json.loads((Path(__file__).resolve().parents[1] / "performance/auxiliary-mixed-targets.json").read_text())
        mixed_profile = targets["modes"][args.auxiliary_mixed]
        evidence_path = Path(args.auxiliary_mixed_evidence)
        cleanup_path = Path(str(evidence_path) + ".runtime-cleanup.json")
        if any(path.exists() or path.is_symlink() for path in (evidence_path, cleanup_path)):
            raise RuntimeError("Auxiliary mixed evidence already exists; use a new output path")
    capacity_options = mysql_profile_options(args)
    if (args.forward_80 or args.forward_80_output or args.partition_output) and not args.partition_history:
        raise RuntimeError("The forward80/output scene requires --partition-history")
    validate_product_overrides()
    cleanup_evidence = os.environ.get("POWERCOMM_TEST_CLEANUP_EVIDENCE")
    if cleanup_evidence is not None:
        cleanup_evidence = Path(cleanup_evidence)
        if not cleanup_evidence.is_absolute() or cleanup_evidence.exists() or cleanup_evidence.is_symlink() or not cleanup_evidence.parent.is_dir():
            raise RuntimeError("POWERCOMM_TEST_CLEANUP_EVIDENCE requires a new absolute file in an existing private directory")
    installed_migration = "POWERCOMM_TEST_MIGRATE_EXECUTABLE" in os.environ
    browser_database = "powercommscada" if installed_migration else "powercommscada_loop_browser"
    cad_enabled = getattr(args, "cad", False)
    capture_enabled = getattr(args, "package_capture", False)
    scope_enabled = getattr(args, "equipment_scope", False)
    commit_fault = getattr(args, "scope_commit_fault", None)
    if commit_fault and (not scope_enabled or args.reconcile):
        raise RuntimeError("COMMIT fault requires --equipment-scope and a separate run without --reconcile")
    if scope_enabled:
        args.equipment = True
        args.forwarding = True
    if getattr(args, "project_templates", False):
        args.equipment = True
    if getattr(args, "calculations", False):
        args.equipment = True
        args.forwarding = True
    build = Path(args.build_dir).resolve()
    probe = build / "tests/integration/powercommscada_integration_mysql_probe"
    fixture = build / "tests/integration/powercommscada_minimal_loop_fixture"
    capture = resolve_product_executable("capture", build / "server/tools/package-capture/powercommscada-package-capture")
    if not fixture.is_file() or (not args.only_browser and not probe.is_file()):
        raise RuntimeError("Build the MySQL probe and minimal-loop fixture targets first")
    if capture_enabled and not capture.is_file():
        raise RuntimeError("Build powercommscada-package-capture first")
    for tool in (args.mysqld, args.mysql, args.node, "openssl"):
        if not shutil.which(tool):
            raise RuntimeError(f"Required executable is unavailable: {tool}")
    version = subprocess.check_output([args.mysqld, "--version"], text=True)
    if "Ver 8." not in version or "MariaDB" in version:
        raise RuntimeError("This acceptance requires MySQL 8; compatible databases are not substitutes")
    print(version.strip(), flush=True)
    root = Path(tempfile.mkdtemp(prefix="powercommscada-loop-"))
    server = None
    commit_proxy = None
    try:
        data = root / "data"
        data.mkdir()
        with (root / "initialize.log").open("w") as output:
            subprocess.run([args.mysqld, "--no-defaults", "--initialize-insecure",
                            f"--datadir={data}"], check=True, stdout=output,
                           stderr=subprocess.STDOUT, timeout=180)
        with socket.socket() as reservation:
            reservation.bind(("127.0.0.1", 0))
            port = reservation.getsockname()[1]
        if args.reference_workbooks:
            # This private test database must permit the generated engineering
            # input, which can be larger than MySQL's default packet budget.
            capacity_options.append("--max-allowed-packet=268435456")
        if capacity_options: print("Disposable MySQL diagnostic profile: "+" ".join(capacity_options),flush=True)
        client_env = {key: value for key, value in os.environ.items() if not key.startswith("MYSQL")}
        client_env["MYSQL_TEST_LOGIN_FILE"] = str(root / "no-login-file")
        client = [args.mysql, "--no-defaults", "--protocol=SOCKET", "--host=localhost",
                  f"--socket={root}/mysql.sock", "-uroot"]
        server = subprocess.Popen([
            args.mysqld, "--no-defaults", f"--datadir={data}",
            "--bind-address=127.0.0.1", f"--port={port}", "--mysqlx=0",
            f"--socket={root}/mysql.sock", f"--pid-file={root}/mysql.pid",
            f"--log-error={root}/mysql.log", *capacity_options, *(["--skip-ssl"] if commit_fault else [])], stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL)
        try:
            for _ in range(150):
                if server.poll() is not None:
                    raise RuntimeError("Disposable MySQL exited during startup")
                if subprocess.run(client + ["-e", "SELECT 1"], env=client_env,
                                  stdout=subprocess.DEVNULL,
                                  stderr=subprocess.DEVNULL, timeout=5).returncode == 0:
                    break
                time.sleep(0.2)
            else:
                raise RuntimeError("Disposable MySQL startup timed out")
            subprocess.run(client + ["-e", "CREATE DATABASE powercommscada_probe "
                "CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_ai_ci; "
                "CREATE DATABASE powercommscada_events_acceptance CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_ai_ci; "
                "CREATE DATABASE powercommscada_loop_browser "
                "CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_ai_ci;"], env=client_env, check=True, timeout=10)
            browser_password = None
            if installed_migration:
                # The packaged migrator deliberately uses the product's fixed
                # database/user names. They remain confined to this new daemon.
                browser_password = secrets.token_hex(24)
                subprocess.run(client, env=client_env, input=(
                    "CREATE DATABASE powercommscada CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_ai_ci;\n"
                    "CREATE USER 'powercommscada_app'@'127.0.0.1' IDENTIFIED BY '" + browser_password + "';\n"
                    "GRANT ALL ON powercommscada.* TO 'powercommscada_app'@'127.0.0.1';\n"),
                    text=True, check=True, stdout=subprocess.DEVNULL, timeout=10)
                if commit_fault:
                    # The COMMIT-loss proxy requires this isolated daemon to
                    # disable TLS. Warm its default caching_sha2 account through
                    # native RSA before the unchanged Qt empty-database guard
                    # and packaged migrator connect using fast authentication.
                    warm_disposable_password_authentication(args.mysql, port, "powercommscada_app", browser_password)
            env = {key: value for key, value in os.environ.items()
                   if not key.startswith("POWERCOMMSCADA_TEST_ADMIN_MYSQL_")}
            if mixed_profile or args.patrol_linkage:
                env = mixed_environment(env)
                env["MYSQL_TEST_LOGIN_FILE"] = client_env["MYSQL_TEST_LOGIN_FILE"]
            # Do not inherit an unrelated database password from the host.
            env.pop("POWERCOMMSCADA_TEST_MYSQL_PASSWORD", None)
            env.update(POWERCOMMSCADA_TEST_MYSQL_HOST="127.0.0.1",
                       POWERCOMMSCADA_TEST_MYSQL_PORT=str(port),
                       POWERCOMMSCADA_TEST_MYSQL_USERNAME="root",
                       POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION="1",
                       POWERCOMMSCADA_REQUIRE_QMYSQL="1",
                       POWERCOMMSCADA_REQUIRE_MINIMAL_LOOP="1")
            if args.browser:
                env["POWERCOMMSCADA_TEST_BROWSER"] = str(Path(args.browser).resolve())
            if not args.only_browser:
                env["POWERCOMMSCADA_TEST_MYSQL_DATABASE"] = "powercommscada_probe"
                subprocess.run([str(probe)], env=env, check=True, timeout=120)
            if args.collector:
                if not 2 <= args.collector_seconds <= 1800:
                    raise RuntimeError("collector duration must be 2..1800 seconds")
                env["POWERCOMMSCADA_LOOP_COLLECTOR"]="1"
                env["POWERCOMMSCADA_LOOP_RTDB_POINTS"]="288"
                env["POWERCOMMSCADA_LOOP_COLLECTOR_SECONDS"]=str(args.collector_seconds)
                env["POWERCOMMSCADA_LOOP_LIFETIME_MS"]=str((args.collector_seconds+600)*1000)
            if args.screens or cad_enabled:
                env["POWERCOMMSCADA_LOOP_SCREENS"] = "1"
            if cad_enabled:
                env["POWERCOMMSCADA_LOOP_CAD"] = "1"
            if args.equipment:
                env["POWERCOMMSCADA_LOOP_EQUIPMENT"] = "1"
            if getattr(args, "project_templates", False):
                env["POWERCOMMSCADA_LOOP_PROJECT_TEMPLATES"] = "1"
            if getattr(args, "calculations", False):
                env["POWERCOMMSCADA_LOOP_CALCULATIONS"] = "1"
                env["POWERCOMMSCADA_LOOP_LIFETIME_MS"] = "360000"
            if args.observation_mono:
                env["POWERCOMMSCADA_LOOP_OBSERVATION_MONO"] = "1"
                env["POWERCOMMSCADA_LOOP_LIFETIME_MS"] = "360000"
            if args.history_governance:
                env["POWERCOMMSCADA_LOOP_HISTORY_GOVERNANCE"] = "1"
                env["POWERCOMMSCADA_LOOP_LIFETIME_MS"] = "360000"
            if scope_enabled:
                env["POWERCOMMSCADA_LOOP_EQUIPMENT_SCOPE"] = "1"
            if commit_fault:
                from mysql_commit_proxy import ScopeCommitProxy
                destination = Path(args.scope_commit_evidence).resolve()
                if destination.exists():
                    raise RuntimeError("COMMIT fault evidence already exists; use a new output path")
                commit_proxy = ScopeCommitProxy(port, commit_fault, destination, installation=1)
                env.update(POWERCOMMSCADA_SCOPE_COMMIT_FAULT=commit_fault,
                           POWERCOMMSCADA_SCOPE_COMMIT_PROXY_PORT=str(commit_proxy.port),
                           POWERCOMMSCADA_SCOPE_COMMIT_EVIDENCE=str(destination))
            if args.control:
                env["POWERCOMMSCADA_CONTROL_SIMULATION"] = "1"
            if args.forward_80 or args.forward_80_output:
                env["POWERCOMMSCADA_FORWARD_80"] = "1"
            if args.partition_output or args.forward_80_output:
                env["POWERCOMMSCADA_PARTITION_OUTPUT"] = "1"
            if args.forward_80_output:
                env["POWERCOMMSCADA_FORWARD_80_OUTPUT"] = "1"
            if args.forwarding:
                env["POWERCOMMSCADA_LOOP_FORWARDING"] = "1"
                env["POWERCOMMSCADA_LOOP_EVENTS"] = "1"
            if args.alarms:
                env["POWERCOMMSCADA_LOOP_ALARMS"] = "1"
            if args.reconcile:
                env["POWERCOMMSCADA_LOOP_RECONCILE"] = "1"
            if args.events:
                env["POWERCOMMSCADA_LOOP_EVENTS"] = "1"
                env["POWERCOMMSCADA_TEST_MYSQL_DATABASE"] = "powercommscada_events_acceptance"
                subprocess.run([str(build / "tests/integration/powercommscada_integration_forward_event_delivery")],
                               env=env,check=True,timeout=120)
            env["POWERCOMMSCADA_TEST_MYSQL_DATABASE"] = browser_database
            if installed_migration:
                env.update(POWERCOMMSCADA_TEST_MYSQL_USERNAME="powercommscada_app",
                           POWERCOMMSCADA_TEST_MYSQL_PASSWORD=browser_password)
            # Fault setup is a separate test-only administrator connection to
            # this daemon's private socket. Never elevate the product account.
            env.update(POWERCOMMSCADA_TEST_ADMIN_MYSQL_SOCKET=str(root / "mysql.sock"),
                       POWERCOMMSCADA_TEST_ADMIN_MYSQL_USERNAME="root",
                       POWERCOMMSCADA_TEST_ADMIN_MYSQL_PASSWORD="")
            if args.auxiliary_rtdb_points:
                env["POWERCOMMSCADA_LOOP_MYSQL_CLIENT"] = args.mysql
                env["POWERCOMMSCADA_LOOP_RTDB_POINTS"] = str(args.auxiliary_rtdb_points)
                env["POWERCOMMSCADA_LOOP_RTDB_SECONDS"] = str(args.auxiliary_rtdb_seconds)
                env["POWERCOMMSCADA_LOOP_LIFETIME_MS"] = str((args.auxiliary_rtdb_seconds + 900) * 1000)
                env["POWERCOMMSCADA_LOOP_RTDB_EVIDENCE"] = str(Path(args.auxiliary_rtdb_evidence).resolve())
            if mixed_profile:
                mixed_seconds = sum(mixed_profile.values()) + 60
                # Diagnostic runs can partition both processes' full logs at
                # the same wall-clock boundaries as the browser evidence.
                if "Timing" in env.get("QT_LOGGING_RULES", ""):
                    env.setdefault("QT_MESSAGE_PATTERN", "%{time yyyy-MM-ddTHH:mm:ss.zzzttt} %{category}: %{message}")
                if args.mysql_recovery_profile or args.mysql_capacity_profile:
                    env["POWERCOMMSCADA_LOOP_MYSQL_PROFILE"] = args.mysql_recovery_profile or "capacity"
                    env["POWERCOMMSCADA_LOOP_MYSQL_EXPECTED"] = json.dumps(expected_mysql_settings(capacity_options))
                if args.auxiliary_pressure_probe:
                    env["POWERCOMMSCADA_LOOP_AUX_PRESSURE_PROBE"] = "1"
                env.update(POWERCOMMSCADA_LOOP_AUX_MIXED="1", POWERCOMMSCADA_LOOP_AUX_MODE=args.auxiliary_mixed,
                           POWERCOMMSCADA_LOOP_MYSQL_CLIENT=args.mysql, POWERCOMMSCADA_LOOP_RTDB_POINTS="4096",
                           POWERCOMMSCADA_LOOP_RTDB_SECONDS=str(mixed_seconds),
                           POWERCOMMSCADA_LOOP_LIFETIME_MS=str((mixed_seconds + 1800) * 1000),
                           POWERCOMMSCADA_LOOP_RTDB_EVIDENCE=str(Path(args.auxiliary_mixed_evidence).resolve()))
            if args.reference_workbooks:
                env["POWERCOMMSCADA_REFERENCE_WORKBOOKS"] = str(Path(args.reference_workbooks).resolve(strict=True))
                env["POWERCOMMSCADA_REFERENCE_MYSQL_LOG"] = str(root / "mysql.log")
            script = Path(__file__).resolve().parents[1] / ("e2e/forward_reference_workbooks.cjs" if args.reference_workbooks else "e2e/forward_extended.cjs" if getattr(args, "forward_extended", False) else "e2e/partition_history.cjs" if getattr(args, "partition_history", False) else "e2e/partition_browser.cjs" if getattr(args, "partition_browser", False) else "e2e/central_loop.cjs" if getattr(args, "central_loop", False) else "e2e/quick_patrol_forward.cjs" if getattr(args, "quick_patrol_forward", False) else "e2e/quick_forward_dangtian.cjs" if getattr(args, "quick_forward_dangtian", False) else "e2e/minimal_loop.cjs")
            if env.get("POWERCOMMSCADA_TEST_OFFLINE_REPLACEMENT") == "1":
                script = Path(__file__).resolve().parents[1] / "e2e/offline_replacement.cjs"
            if args.patrol_linkage:
                script = Path(__file__).resolve().parents[1] / "e2e/patrol_linkage.cjs"
                env["POWERCOMMSCADA_LOOP_PATROL_LINKAGE_EVIDENCE"] = str(evidence)
            browser_command = [args.node, str(script), str(fixture)]
            if mixed_profile:
                run_mixed_browser(browser_command, env, mixed_seconds + 1800)
                validate_auxiliary_mixed_evidence(args.auxiliary_mixed_evidence, args.auxiliary_mixed, targets)
            elif args.patrol_linkage:
                run_mixed_browser(browser_command, env, 240)
            else:
                subprocess.run(browser_command, env=env, check=True,
                               timeout=1800 if args.reference_workbooks else 2400 + int(os.environ.get("POWERCOMMSCADA_PARTITION_SECONDS", "0")) if getattr(args, "partition_history", False) else 900 if getattr(args, "partition_browser", False) or getattr(args, "forward_extended", False) else 420 if getattr(args, "central_loop", False) else args.collector_seconds + 900 if args.collector else args.auxiliary_rtdb_seconds + 900 if args.auxiliary_rtdb_points else 360 if getattr(args, "calculations", False) or args.observation_mono or args.history_governance else 300 if scope_enabled or getattr(args, "project_templates", False) else 180)
            if commit_fault:
                result = json.loads(Path(args.scope_commit_evidence).read_text())
                if not result.get("faultFired") or result.get("acknowledgementDelivered"):
                    raise RuntimeError("Selected scope COMMIT fault did not fire")
                if result.get("serverCommitAcknowledged") != (commit_fault == "after_commit"):
                    raise RuntimeError("COMMIT fault did not prove the selected transaction outcome")
            if capture_enabled:
                # This new account is confined to the disposable database and
                # has no write privilege. Neither secret appears in argv/logs.
                password = secrets.token_hex(24)
                subprocess.run(client, env=client_env, input=(
                    "CREATE USER 'capture_reader'@'127.0.0.1' IDENTIFIED BY '" + password + "';\n"
                    "GRANT SELECT ON " + browser_database + ".* TO 'capture_reader'@'127.0.0.1';\n"),
                    text=True, check=True, stdout=subprocess.DEVNULL, timeout=10)
                if commit_fault:
                    # The classic-protocol fault fixture disables TLS only for
                    # this disposable MySQL. Warm the caching_sha2_password
                    # cache through its native RSA authentication path so the
                    # capture SDK can use normal fast authentication. The
                    # password is confined to this child environment, not argv.
                    subprocess.run([args.mysql, "--no-defaults", "--protocol=TCP",
                        "--host=127.0.0.1", f"--port={port}", "--user=capture_reader",
                        "--get-server-public-key", "--execute=SELECT 1"],
                        env={**env, "MYSQL_PWD": password}, check=True,
                        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=10)
                capture_env = {key: value for key, value in env.items()
                               if not key.startswith(("POWERCOMMSCADA_CAPTURE_", "POWERCOMMSCADA_TEST_ADMIN_MYSQL_"))}
                capture_env.update(POWERCOMMSCADA_CAPTURE_KEY=secrets.token_hex(32),
                                   POWERCOMMSCADA_CAPTURE_DB_PASSWORD=password)
                capture_env = product_environment("capture", capture, capture_env)
                artifact = root / "instance.pcspkg"
                command = [str(capture), "export", "--port", str(port),
                    "--database", browser_database, "--username", "capture_reader",
                    "--output", str(artifact), "--source-deployment", "loop-source",
                    "--source-identity-domain", "loop-identity", "--key-reference", "test:ephemeral-key"]
                output = subprocess.check_output(command, env=capture_env, text=True, timeout=120)
                exported = json.loads(output)
                verified = json.loads(subprocess.check_output([str(capture), "verify", "--input", str(artifact)],
                    env=capture_env, text=True, timeout=120))
                source_schema = int(exported["sourceSchemaVersion"])
                expected_participants = 55 if source_schema >= 45 else 54 if source_schema >= 44 else 52 if source_schema >= 43 else 49 if source_schema >= 41 else 48 if source_schema >= 40 else 47 if source_schema >= 39 else 42 if source_schema >= 38 else 40 if source_schema >= 37 else 36 if source_schema >= 36 else 35 if source_schema >= 33 else 33 if source_schema >= 32 else 32 if source_schema >= 31 else 31
                if exported != verified or exported["scope"] != "instance" or len(exported["participants"]) != expected_participants:
                    raise RuntimeError("Full-instance capture metadata/coverage did not round trip")
                counts = {p["participantId"]: int(p["recordCount"]) for p in exported["participants"]}
                print("Encrypted full-instance capture: " + output.strip(), flush=True)
                validate_populated_capture(counts, args, env)
                capture_env.pop("POWERCOMMSCADA_CAPTURE_KEY", None)
                capture_env.pop("POWERCOMMSCADA_CAPTURE_DB_PASSWORD", None)
        finally:
            try:
                if commit_proxy:
                    commit_proxy.close()
            finally:
                stop_disposable_mysql(server, client, client_env)
    finally:
        # Preserve the original exception if a scenario already failed; the
        # receipt still makes a cleanup failure visible to the outer runner.
        active_error = sys.exc_info()[0] is not None
        cleaned = cleanup_disposable_runtime(root, server, cleanup_evidence)
        if not cleaned and not active_error:
            raise RuntimeError("Disposable MySQL cleanup was incomplete; retained data must be inspected")


def create_parser():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", required=True)
    parser.add_argument("--partition-history", action="store_true", help="Normal 80-file import, default history, 100000-point publication and persisted history")
    parser.add_argument("--forward-80", action="store_true", help="Run the forward 80-channel, 60000-point acquisition scene; requires --partition-history")
    parser.add_argument("--forward-80-output", action="store_true", help="Also verify one 60000-point IEC104 output and a loopback receiver; implies --forward-80 and --partition-output")
    parser.add_argument("--partition-output", action="store_true", help="Configure and verify one real IEC104 output for the partition scene")
    parser.add_argument("--partition-browser", action="store_true", help="100000-point production browser publication and runtime queries")
    parser.add_argument("--forward-extended", action="store_true", help="One-source 10000-point forwarding browser publication")
    parser.add_argument("--central-loop", action="store_true", help="Two station staged draft, publication, real IEC104 output, browser and restart acceptance")
    parser.add_argument("--quick-patrol-forward", action="store_true", help="Run isolated center quick setup, publication and local simulated patrol UDP receiver")
    parser.add_argument("--patrol-linkage", metavar="EVIDENCE_JSON", help="Run isolated manual and alarm-triggered patrol actions with reverse E files")
    parser.add_argument("--quick-forward-dangtian", action="store_true", help="Run the isolated real-service Dangtian quick setup walkthrough")
    parser.add_argument("--reference-workbooks", help="Read reference XLSX workbooks locally for the isolated forward quick-generation test")
    parser.add_argument("--collector", action="store_true", help="Isolated dense collector 288-point 10-client acceptance")
    parser.add_argument("--collector-seconds", type=int, default=1800)
    parser.add_argument("--screens", action="store_true", help="Also verify the shipped graphic editor, authorized point selector, draft save, published runtime and inherited scene")
    parser.add_argument("--cad", action="store_true", help="Also verify the shipped Qt module Worker, DXF parsing and generated scene MySQL draft; implies --screens")
    parser.add_argument("--package-capture", action="store_true", help="Capture the populated disposable instance using a SELECT-only account and authenticate/count all participants; does not restore")
    parser.add_argument("--control", action="store_true", help="Verify explicit managed control simulator, durable command status and shipped runtime UI")
    parser.add_argument("--equipment", action="store_true", help="Verify shipped station/area/manual-equipment editing, durable draft save, publication and live point navigation")
    parser.add_argument("--project-templates", action="store_true", help="Verify immutable project template creation, atomic policy adoption, upgrade and published live equipment through the formal browser; implies --equipment")
    parser.add_argument("--calculations", action="store_true", help="Verify two separately authenticated Forward inputs, typed center calculation, aggregate publication, history/alarm and real native derived UDP output; implies --equipment --forwarding")
    parser.add_argument("--observation-mono", action="store_true", help="Verify explicit monotonic alarm timing, durable Forward observations during center outage, isolated reconstruction and same-operation installation through the shipped browser")
    parser.add_argument("--history-governance", action="store_true", help="Verify real point/SOE snapshot exports, aggregate queries and explicit protected retention task controls in the shipped browser")
    parser.add_argument("--equipment-scope", action="store_true", help="Verify real ancestor-only users, primary ownership, scope plans, response-loss receipts and scope/WS/history invalidation; implies --equipment and --forwarding")
    parser.add_argument("--scope-commit-fault", choices=("before_commit", "after_commit"),
                        help="Test-only loopback SQL COMMIT loss; requires --equipment-scope, runs separately from --reconcile")
    parser.add_argument("--scope-commit-evidence", default=".build/equipment-scope-evidence/commit-fault.json",
                        help="Fresh output path for secret-free COMMIT fault evidence")
    parser.add_argument("--forwarding", action="store_true", help="Verify shipped center forwarding configuration and real loopback UDP output through publication, replacement and restart")
    parser.add_argument("--alarms", action="store_true", help="Verify draft alarm rules, published point processing, durable transitions, authorization, acknowledgement and stale restart state")
    parser.add_argument("--reconcile", action="store_true", help="Inject failed publication commit and verify authenticated recovery after both processes restart")
    parser.add_argument("--auxiliary-rtdb-points", type=int, choices=(1000,4096), help="Opt-in real IEC104/Forward/TLS/RTDB/browser paced capacity scene")
    parser.add_argument("--auxiliary-rtdb-seconds", type=int, default=1800)
    parser.add_argument("--auxiliary-rtdb-evidence", default=".build/auxiliary-rtdb-capacity.json")
    parser.add_argument("--auxiliary-mixed", choices=("smoke", "qualified", "overflow"),
                        help="Isolated 4096 logical-point mixed workload: alarm/history/calculation/SOE, two formal browser clients and center outage")
    parser.add_argument("--auxiliary-mixed-evidence", default=".build/auxiliary-mixed-evidence.json")
    parser.add_argument("--auxiliary-pressure-probe", action="store_true", help="Diagnostic session, retention and alarm lock holds for the disposable managed smoke workload")
    mysql_profiles = parser.add_mutually_exclusive_group()
    mysql_profiles.add_argument("--mysql-recovery-profile", choices=tuple(MYSQL_RECOVERY_PROFILES),
                                help="Select a fixed InnoDB comparison on an isolated mixed workload only")
    mysql_profiles.add_argument("--mysql-capacity-profile", action="store_true",
                        help="Opt-in Linux disposable diagnostic profile: 512MiB/256MiB, IO 2000/4000, dirty 15/25 percent, O_DIRECT/fdatasync; durable commit and binlog remain 1/1")
    parser.add_argument("--mysqld", default="mysqld")
    parser.add_argument("--mysql", default="mysql")
    parser.add_argument("--node", default="node")
    parser.add_argument("--browser", help="Optional Chromium/Chrome executable")
    parser.add_argument("--events", action="store_true", help="Also run 200-point durable event TLS/MySQL acceptance")
    parser.add_argument("--only-browser", action="store_true",
                        help="Skip the separate Repository regression during development")
    return parser


if __name__ == "__main__":
    parser = create_parser()
    try:
        run(parser.parse_args())
    except (OSError, RuntimeError, subprocess.SubprocessError) as error:
        parser.exit(1, f"Minimal-loop acceptance failed: {error}\n")
