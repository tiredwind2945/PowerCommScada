#!/usr/bin/env python3
"""Run engineering initialization/import/generation against disposable native MySQL 8."""
import argparse
from run_equipment_mysql import run

if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", default=".build/linux-scada")
    parser.add_argument("--mysqld", default="mysqld")
    parser.add_argument("--mysql", default="mysql")
    args = parser.parse_args()
    args.target = "engineering"
    run(args)
