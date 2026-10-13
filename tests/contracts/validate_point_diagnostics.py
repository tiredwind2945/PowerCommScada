#!/usr/bin/env python3
"""Validate captured production point diagnostics against the local v1 contract."""
import argparse
import json
from pathlib import Path
from jsonschema import Draft202012Validator


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("capture", type=Path)
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[2]
    schema = json.loads((root / "contracts/diagnostics/v1/point-response.schema.json").read_text())
    Draft202012Validator.check_schema(schema)
    validator = Draft202012Validator(schema)
    evidence = json.loads(args.capture.read_text())
    for name in ("current", "offline", "replacement"):
        report = evidence[name]
        validator.validate(report)
        assert report["projectId"] == "default-project" and report["pointId"] == "loop-point"
        point = report["runtime"]["snapshot"]["point"]
        assert "value" not in point
        for field in ("sourceGeneration",):
            assert 0 <= int(point[field]) <= 2**64 - 1
        print(f"PASS: captured {name} point diagnostics matches v1 schema and scope")
    assert evidence["current"]["availability"] == "current"
    assert evidence["offline"]["availability"] == "offline"
    assert evidence["offline"]["runtime"]["snapshot"]["availability"] == "stale"
    assert evidence["replacement"]["published"]["revisionId"] == "loop-revision-2"
    assert evidence["revokedStatus"] == 401


if __name__ == "__main__":
    main()
