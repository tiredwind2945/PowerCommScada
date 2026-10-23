#!/usr/bin/env python3
"""Report CTest and QtTest environment skips separately from successful execution."""
import argparse
import json
from pathlib import Path
import re


SKIP = re.compile(r"SKIP\s*:|\b[1-9][0-9]* skipped\b|\*\*\*(?:Skipped|Not Run)|\((?:Skipped|Disabled)\)|^\s*#\s*skipped\s+[1-9][0-9]*\b", re.IGNORECASE)


def skip_evidence(log: str) -> list[str]:
    return [line.strip() for line in log.splitlines() if SKIP.search(line)]


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--log", type=Path, required=True)
    parser.add_argument("--output", type=Path)
    parser.add_argument("--require-no-skips", action="store_true")
    args = parser.parse_args()
    evidence = skip_evidence(args.log.read_text())
    report = {"schemaVersion": 1, "environmentValidationComplete": not evidence,
              "skipEvidence": evidence,
              "scope": "Skip accounting only; this report does not certify test success or real database support"}
    if args.output:
        args.output.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n")
    print(json.dumps(report, ensure_ascii=False, indent=2))
    return int(args.require_no_skips and bool(evidence))


if __name__ == "__main__":
    raise SystemExit(main())
