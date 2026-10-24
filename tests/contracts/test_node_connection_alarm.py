"""Offline schema checks for authenticated node-connection alarm evidence."""
from copy import deepcopy
import json
from pathlib import Path
import unittest
from jsonschema import Draft202012Validator
from test_package_v2 import LocalOnlyResolver

ROOT = Path(__file__).resolve().parents[2] / "contracts"
STORE = {}
for path in ROOT.rglob("*.schema.json"):
    schema = json.loads(path.read_text())
    if "$id" in schema:
        STORE[schema["$id"]] = schema


def validator(name):
    schema = json.loads((ROOT / "alarm/v6" / name).read_text())
    Draft202012Validator.check_schema(schema)
    return Draft202012Validator(schema, resolver=LocalOnlyResolver.from_schema(schema, store=STORE))


class ConnectionSchemaTest(unittest.TestCase):
    def test_rule(self):
        rule = dict(schemaVersion=6, kind="nodeConnectionLost", severity="warning", guidance="核对连接",
                    booleanValue=True, doublePointValue="on", threshold=0, hysteresis=0,
                    activationDelayMillis=1000, recoveryDelayMillis=0)
        rule.update({key: key for key in ["projectId", "nodeId", "ruleId", "ruleVersion", "configRevision",
                                         "pointId", "bindingId", "channelId"]})
        check = validator("rule.schema.json")
        check.validate(rule)
        for key, value in [("schemaVersion", 4), ("kind", "heartbeatTimeout"), ("activationDelayMillis", 99),
                           ("recoveryDelayMillis", 1), ("severity", ""), ("threshold", 1), ("extra", True)]:
            self.assertFalse(check.is_valid({**rule, key: value}), key)

    def test_center_evidence(self):
        evidence = dict(schemaVersion=1, runtimeId="runtime", sessionEpoch="7", connected=False,
                        observedTime=dict(seconds="100", nanos=0), disconnectReason="transport_disconnected")
        check = validator("evidence.schema.json")
        check.validate(evidence)
        check.validate({**evidence, "connected": True, "disconnectReason": ""})
        for key, value in [("sessionEpoch", "0"), ("sessionEpoch", "07"), ("connected", True),
                           ("disconnectReason", "device_offline"), ("extra", True), ("observedTime", None)]:
            self.assertFalse(check.is_valid({**evidence, key: value}), key)
        transition = dict(transitionId="transition", occurrenceId="occurrence", projectId="project",
                          ruleId="rule", ruleVersion="v1", configRevision="revision", pointId="anchor",
                          inputId="node-connection-delay", operatorId="", kind="activated", sequence="7",
                          identity=dict(projectId="project", nodeId="node", instanceId="runtime",
                                        configRevision="revision", streamId="node-connection"),
                          point=None, processedTime=dict(seconds="101", nanos=0), connection=evidence)
        check = validator("transition.schema.json")
        check.validate(transition)
        bad = deepcopy(transition)
        bad["point"] = {"value": True}
        self.assertFalse(check.is_valid(bad))


if __name__ == "__main__":
    unittest.main()
