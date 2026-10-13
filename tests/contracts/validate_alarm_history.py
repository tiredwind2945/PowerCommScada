#!/usr/bin/env python3
"""Validate a captured production alarm history scan page against local contracts."""
import argparse
import json
from pathlib import Path

import jsonschema

ROOT = Path(__file__).resolve().parents[2]


def instant(value):
    return int(value["seconds"]) * 1_000_000_000 + value["nanos"]


def validate(path):
    encoded = Path(path).read_bytes()
    if len(encoded) > 4 * 1024 * 1024:
        raise ValueError("Alarm history exceeds the declared response budget")
    body = json.loads(encoded)
    schema_path = ROOT / "contracts/alarm/v1/history-response.schema.json"
    schema = json.loads(schema_path.read_text())
    store = {}
    for resource_path in (ROOT / "contracts").rglob("*.schema.json"):
        resource = json.loads(resource_path.read_text())
        store[resource_path.as_uri()] = resource
        if "$id" in resource:
            store[resource["$id"]] = resource
    jsonschema.Draft202012Validator.check_schema(schema)
    resolver = jsonschema.RefResolver(schema_path.as_uri(), schema, store=store)
    jsonschema.Draft202012Validator(schema, resolver=resolver).validate(body)
    filters = body["filters"]
    start, stop = instant(filters["from"]), instant(filters["through"])
    assert 0 < stop - start <= 31 * 86400 * 1_000_000_000
    previous = int(filters["afterOrdinal"])
    through = int(body["scannedThroughOrdinal"])
    assert len(body["events"]) <= filters["limit"]
    assert len(body["events"]) <= body["scannedCount"] <= 256
    identities = set()
    for row in body["events"]:
        ordinal = int(row["ordinal"])
        assert previous < ordinal <= through
        previous = ordinal
        rule, event = row["rule"], row["transition"]
        for key in ("projectId", "pointId"):
            assert rule[key] == event[key] == body[key]
        for key in ("ruleId", "ruleVersion", "configRevision"):
            assert rule[key] == event[key]
        assert event["identity"]["projectId"] == body["projectId"]
        assert event["identity"]["nodeId"] == rule["nodeId"]
        assert event["identity"]["configRevision"] == rule["configRevision"]
        assert event["point"]["pointId"] == body["pointId"]
        assert event["point"]["bindingId"] == rule["bindingId"]
        assert event["point"]["channelId"] == rule["channelId"]
        for key in ("configRevision", "ruleId"):
            assert filters[key] is None or rule[key] == filters[key]
        assert filters["transitionKind"] is None or event["kind"] == filters["transitionKind"]
        observed = event["processedTime"] if filters["timeBasis"] == "processed" else event["point"]["receivedTime"]
        assert start <= instant(observed) < stop
        assert event["transitionId"] not in identities
        identities.add(event["transitionId"])
    after = int(filters["afterOrdinal"])
    if body["scannedCount"] == 0:
        assert through == after and body["nextAfterOrdinal"] is None
    else:
        assert through > after
    if body["nextAfterOrdinal"] is not None:
        assert int(body["nextAfterOrdinal"]) == through > after
    print("PASS: production alarm history schema, original rules, scoped times and scan cursors")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("report", help="JSON captured by POWERCOMMSCADA_ALARM_HISTORY_ARTIFACT")
    validate(parser.parse_args().report)
