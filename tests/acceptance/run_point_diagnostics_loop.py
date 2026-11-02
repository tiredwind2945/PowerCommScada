#!/usr/bin/env python3
"""Verify published point diagnostics using disposable MySQL, Chrome and loopback Forward."""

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
    parser.add_argument("--mysqld", default="mysqld")
    parser.add_argument("--mysql", default="mysql")
    parser.add_argument("--node", default="node")
    args = parser.parse_args()
    args.only_browser = True
    args.control = args.screens = args.equipment = args.forwarding = args.alarms = args.reconcile = args.events = False
    os.environ["POWERCOMMSCADA_LOOP_DIAGNOSTICS"] = "1"
    try:
        run_minimal_loop.run(args)
    except (OSError, RuntimeError, subprocess.SubprocessError) as error:
        parser.exit(1, f"Point diagnostics acceptance failed: {error}\n")


if __name__ == "__main__":
    main()
