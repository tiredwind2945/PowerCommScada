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
    parser.add_argument("--protocol-release", action="store_true",
                        help="Verify read-only investigation and two-person unknown-command lock release")
    parser.add_argument("--mysqld", default="mysqld")
    parser.add_argument("--mysql", default="mysql")
    parser.add_argument("--node", default="node")
    parser.add_argument("--with-repository-regression", action="store_true")
    args = run_minimal_loop.complete_arguments(parser.parse_args())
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
    try:
        run_minimal_loop.run(args)
    except (OSError, RuntimeError, subprocess.SubprocessError) as error:
        parser.exit(1, f"Control acceptance failed: {error}\n")


if __name__ == "__main__":
    main()
