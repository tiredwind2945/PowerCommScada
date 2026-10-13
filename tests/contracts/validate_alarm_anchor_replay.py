#!/usr/bin/env python3
"""Validate a captured production paired-anchor report against local contracts."""
import argparse
import json
from pathlib import Path

import jsonschema

ROOT = Path(__file__).resolve().parents[2]
MAXIMUM_REPORT_BYTES = 4 * 1024 * 1024


def validate(path):
    encoded = Path(path).read_bytes()
    if len(encoded) > MAXIMUM_REPORT_BYTES:
        raise ValueError("Captured report exceeds the declared response budget")
    report = json.loads(encoded)
    version = report.get("schemaVersion")
    if type(version) is not int or version not in (1, 2):
        raise ValueError("Unsupported alarm replay schema version")
    schema_path = ROOT / f"contracts/alarm/v{version}/anchor-replay.schema.json"
    schema = json.loads(schema_path.read_text())
    store = {}
    for resource_path in (ROOT / "contracts").rglob("*.schema.json"):
        resource = json.loads(resource_path.read_text())
        store[resource_path.as_uri()] = resource
        if "$id" in resource:
            store[resource["$id"]] = resource
    jsonschema.Draft202012Validator.check_schema(schema)
    resolver = jsonschema.RefResolver(schema_path.as_uri(), schema, store=store)
    jsonschema.Draft202012Validator(schema, resolver=resolver).validate(report)
    assert report["start"]["point"]["pointId"] == report["pointId"]
    assert report["end"]["point"]["pointId"] == report["pointId"]
    assert int(report["start"]["ordinal"]) < int(report["end"]["ordinal"])
    first, last = (int(report[key]["eventNextSequence"]) for key in ("start", "end"))
    assert first <= int(report["checkedNextSequence"]) <= last
    for item in report["rules"]:
        assert item["rule"]["projectId"] == report["projectId"]
        assert item["rule"]["pointId"] == report["pointId"]
        assert item["rule"]["configRevision"] == report["configRevision"]
        if version == 2:
            for key, endpoint in (("startCheckpoint", "start"), ("endCheckpoint", "end")):
                checkpoint = item[key]
                if checkpoint is None:
                    continue
                state = checkpoint["state"]
                identity = state["identity"]
                assert checkpoint["provenance"] == "postBoundary"
                assert identity["projectId"] == report["projectId"]
                assert identity["nodeId"] == report["nodeId"]
                assert identity["configRevision"] == report["configRevision"]
                assert state["lastPoint"] == report[endpoint]["point"]
            if item["rule"]["activationDelayMillis"] or item["rule"]["recoveryDelayMillis"]:
                assert item["candidateState"] is None
                assert item["comparison"] == "unsupported"
    for item in report["transitions"]:
        assert item["event"]["pointId"] == report["pointId"]
        assert first <= int(item["event"]["sequence"]) < last
        if version == 2 and item["occurrenceOrigin"] == "checkpoint":
            rule = next(value for value in report["rules"] if value["ruleId"] == item["ruleId"])
            assert rule["startCheckpoint"] is not None
            state = rule["startCheckpoint"]["state"]
            assert state["active"]
            assert item["occurrenceId"] == state["occurrenceId"]
    assert len({item["recordId"] for item in report["transitions"]}) == len(report["transitions"])
    print(f"PASS: captured production anchor replay v{version} schema, point scope, interval and stable identities")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("report", help="JSON captured by POWERCOMMSCADA_ALARM_REPLAY_ARTIFACT")
    validate(parser.parse_args().report)
