#!/usr/bin/env python3
"""Verify paged runtime-bundle preparation on a disposable MySQL 8 database."""
import argparse
from run_equipment_mysql import run

if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", default=".build/linux")
    parser.add_argument("--mysqld", default="mysqld")
    parser.add_argument("--mysql", default="mysql")
    args = parser.parse_args()
    args.target = "runtime_bundle"
    run(args)
