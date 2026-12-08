#!/usr/bin/env python3
"""Verify shipped control UI with simulated or IEC104 protocol execution in disposable MySQL 8.

Reuses run_minimal_loop's isolated database and loopback IEC104 simulator.
No existing database or physical device is contacted. Execution is opt-in for
this test process; the product remains disabled by default.
"""

# Explicit test support paths; no production import depends on these modules.
import sys
from pathlib import Path
_test_root = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(_test_root / "tests/support"))
sys.path.insert(0, str(_test_root / "tests/acceptance"))
import argparse
import os
import subprocess
import run_minimal_loop


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", required=True)
    parser.add_argument("--browser")
    parser.add_argument("--protocol", action="store_true", help="Enable IEC104 protocol control against the isolated simulator")
    parser.add_argument("--protocol-feedback", action="store_true",
                        help="Verify manual IEC104 control with a separate live feedback point; implies --protocol")
    parser.add_argument("--protocol-scenes", action="store_true",
                        help="Verify two-fan manual protocol scenes with per-step independent feedback")
    parser.add_argument("--protocol-automatic", action="store_true",
                        help="Verify explicitly authorized internal-subject two-fan protocol scenes")
    parser.add_argument("--drainage-pump", type=Path, metavar="EVIDENCE_JSON",
                        help="Run high-water start and recovery stop against one isolated pump and save its feedback")
    parser.add_argument("--pump-feedback", choices=["normal", "late", "missing", "recovery"],
                        help="Choose normal feedback, post-timeout delivery, missing feedback or repeated low water while starting")
    parser.add_argument("--pump-interlock", choices=["local", "maintenance", "fault"],
                        help="Start the isolated pump scenario with a local, maintenance or fault contact blocking control")
    parser.add_argument("--pump-statistics", choices=["cycle", "late", "reconnect"],
                        help="Check pump statistics across repeated contacts, late feedback or a Forward disconnect")
    parser.add_argument("--well-level-alarms", action="store_true",
                        help="Exercise level limits, sensor quality, channel loss, point history and the original pump switch")
    terminal_case = parser.add_mutually_exclusive_group()
    terminal_case.add_argument("--well-terminal", action="store_true",
                               help="Exercise the local drainage terminal, trench probe and water summary across a SCADA outage")
    terminal_case.add_argument("--well-pump-faults", action="store_true",
                               help="Exercise independent pump motor power and control circuit faults at the local terminal")
    terminal_case.add_argument("--well-pump-mode", action="store_true",
                               help="Exercise local and remote pump control across manual and automatic mode changes")
    parser.add_argument("--protocol-release", action="store_true",
                        help="Verify read-only investigation and two-person unknown-command lock release")
    parser.add_argument("--mysqld", default="mysqld")
    parser.add_argument("--mysql", default="mysql")
    parser.add_argument("--node", default="node")
    parser.add_argument("--with-repository-regression", action="store_true")
    args = run_minimal_loop.complete_arguments(parser.parse_args())
    local_terminal = args.well_terminal or args.well_pump_faults or args.well_pump_mode
    if local_terminal:
        args.well_level_alarms = True
    if (args.pump_feedback or args.pump_interlock or args.pump_statistics or args.well_level_alarms) and not args.drainage_pump:
        parser.error("Pump scenario options require --drainage-pump")
    if args.well_level_alarms and (args.pump_statistics or args.pump_interlock or args.pump_feedback not in (None, "normal")):
        parser.error("--well-level-alarms runs with the normal high-water switch and independent pump feedback")
    if args.pump_statistics and (args.pump_feedback or args.pump_interlock):
        parser.error("--pump-statistics selects its own feedback and interlock conditions")
    if args.pump_interlock and args.pump_feedback not in (None, "normal"):
        parser.error("Feedback and interlock faults run in separate disposable instances")
    if args.drainage_pump:
        if args.protocol or args.protocol_feedback or args.protocol_scenes or args.protocol_automatic or args.protocol_release or args.with_repository_regression:
            parser.error("--drainage-pump runs separately from other control scenarios")
        proof = args.drainage_pump.resolve()
        if proof.exists() or not proof.parent.is_dir():
            parser.error("--drainage-pump needs a new evidence file in an existing directory")
        os.environ["POWERCOMMSCADA_DRAINAGE_PUMP_EVIDENCE"] = str(proof)
        os.environ["POWERCOMMSCADA_DRAINAGE_PUMP_FEEDBACK"] = args.pump_feedback or ("late" if args.pump_statistics == "late" else "normal")
        os.environ["POWERCOMMSCADA_DRAINAGE_PUMP_INTERLOCK"] = args.pump_interlock or "none"
        os.environ["POWERCOMMSCADA_DRAINAGE_PUMP_STATISTICS"] = args.pump_statistics or "none"
        os.environ["POWERCOMMSCADA_WELL_LEVEL_ALARMS"] = "1" if args.well_level_alarms else "0"
        os.environ["POWERCOMMSCADA_WELL_TERMINAL"] = "1" if local_terminal else "0"
        os.environ["POWERCOMMSCADA_WELL_PUMP_FAULTS"] = "1" if args.well_pump_faults else "0"
        os.environ["POWERCOMMSCADA_WELL_PUMP_MODE"] = "1" if args.well_pump_mode else "0"
        args.protocol_automatic = True
    batch2 = args.protocol_scenes or args.protocol_automatic or args.protocol_release
    if sum([args.protocol_automatic, args.protocol_release]) > 1:
        parser.error("Run automatic and release modes in separate disposable instances")
    if batch2 and args.protocol_feedback:
        parser.error("The original --protocol-feedback baseline runs separately from second-batch modes")
    if batch2:
        args.protocol = True
        os.environ["POWERCOMMSCADA_CONTROL_BATCH2"] = "1"
        os.environ["POWERCOMMSCADA_CONTROL_PROTOCOL_AUTOMATIC"] = "1" if args.protocol_automatic else "0"
        os.environ["POWERCOMMSCADA_CONTROL_PROTOCOL_RELEASE"] = "1" if args.protocol_release else "0"
        os.environ["POWERCOMMSCADA_CONTROL_FEEDBACK"] = "1"
        os.environ.pop("POWERCOMMSCADA_CONTROL_PROTOCOL_FEEDBACK", None)
        os.environ.pop("POWERCOMMSCADA_AUTOMATIC_SCENES", None)
        batch2_mode = "automatic" if args.protocol_automatic else "release" if args.protocol_release else "scenes"
        os.environ.setdefault("POWERCOMMSCADA_CONTROL_ARTIFACT_DIR", f"/tmp/powercommscada-batch2-{batch2_mode}-browser")
        os.environ.setdefault("POWERCOMMSCADA_CONTROL_ARTIFACT", f"/tmp/powercommscada-batch2-{batch2_mode}-browser/evidence.json")
    protocol_feedback = (args.protocol_feedback
                         or os.environ.get("POWERCOMMSCADA_CONTROL_PROTOCOL_FEEDBACK") == "1")
    if protocol_feedback and os.environ.get("POWERCOMMSCADA_AUTOMATIC_SCENES") == "1":
        parser.error("--protocol-feedback only accepts manual commands; disable POWERCOMMSCADA_AUTOMATIC_SCENES")
    args.protocol = args.protocol or protocol_feedback
    args.only_browser = not args.with_repository_regression
    args.control = True
    args.screens = args.equipment = args.forwarding = args.alarms = args.reconcile = args.events = False
    os.environ["POWERCOMMSCADA_CONTROL_SIMULATION"] = "1"
    if protocol_feedback:
        os.environ["POWERCOMMSCADA_CONTROL_PROTOCOL_FEEDBACK"] = "1"
        # The common harness provides the independent point's first snapshot
        # value before entering the manual protocol feedback scenario.
        os.environ["POWERCOMMSCADA_CONTROL_FEEDBACK"] = "1"
        os.environ.setdefault("POWERCOMMSCADA_CONTROL_ARTIFACT_DIR", "/tmp/powercommscada-batch2-protocol-feedback-browser")
        os.environ.setdefault("POWERCOMMSCADA_CONTROL_ARTIFACT", "/tmp/powercommscada-batch2-protocol-feedback-browser/evidence.json")
    if args.protocol:
        os.environ["POWERCOMMSCADA_CONTROL_PROTOCOL"] = "1"
        os.environ.setdefault("POWERCOMMSCADA_CONTROL_ARTIFACT_DIR", "/tmp/powercommscada-protocol-browser")
        os.environ.setdefault("POWERCOMMSCADA_CONTROL_ARTIFACT", "/tmp/powercommscada-protocol-browser/evidence.json")
    else:
        os.environ.pop("POWERCOMMSCADA_CONTROL_PROTOCOL", None)
    os.environ.setdefault("POWERCOMMSCADA_CONTROL_ARTIFACT", "/tmp/powercommscada-control-browser/evidence.json")
    if args.drainage_pump:
        os.environ.pop("POWERCOMMSCADA_CONTROL_ARTIFACT", None)
    try:
        run_minimal_loop.run(args)
    except (OSError, RuntimeError, subprocess.SubprocessError) as error:
        parser.exit(1, f"Control acceptance failed: {error}\n")


if __name__ == "__main__":
    main()
