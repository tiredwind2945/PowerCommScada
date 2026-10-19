#!/usr/bin/env python3
"""Verify shipped control UI with simulated or IEC104 protocol execution in disposable MySQL 8.

Reuses run_minimal_loop's isolated database and loopback IEC104 simulator.
No existing database or physical device is contacted. Execution is opt-in for
this test process; the product remains disabled by default.
"""
import argparse
import os
import subprocess
import run_minimal_loop


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", required=True)
    parser.add_argument("--browser")
    parser.add_argument("--protocol", action="store_true", help="Enable IEC104 protocol control against the isolated simulator")
    parser.add_argument("--mysqld", default="mysqld")
    parser.add_argument("--mysql", default="mysql")
    parser.add_argument("--node", default="node")
    parser.add_argument("--with-repository-regression", action="store_true")
    args = parser.parse_args()
    args.only_browser = not args.with_repository_regression
    args.control = True
    args.screens = args.equipment = args.forwarding = args.alarms = args.reconcile = args.events = False
    os.environ["POWERCOMMSCADA_CONTROL_SIMULATION"] = "1"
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
