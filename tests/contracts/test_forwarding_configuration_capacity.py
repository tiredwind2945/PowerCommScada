import json
import unittest
from pathlib import Path

from jsonschema import Draft202012Validator

SCHEMA_PATH = Path(__file__).resolve().parents[2] / (
    "contracts/project/forwarding/v1/forwarding-configuration.schema.json"
)


class ForwardingConfigurationCapacityTest(unittest.TestCase):
    def setUp(self):
        self.schema = json.loads(SCHEMA_PATH.read_text())
        Draft202012Validator.check_schema(self.schema)
        self.mapping = Draft202012Validator(self.schema).evolve(schema={"$ref": "#/$defs/mapping"})
        self.base = dict(mappingId="mapping", destinationId="target", sourcePointId="point",
                         enabled=True, operation="direct", scale=1, offset=0)

    def test_iec104_monitoring_types_match_the_runtime_projection(self):
        for point_type, types in (("single_point", (1, 30)), ("double_point", (3, 31)),
                                  ("analog", (11, 13, 35, 36)), ("counter", (15, 37))):
            for type_id in types:
                with self.subTest(point_type=point_type, type_id=type_id):
                    self.mapping.validate(dict(self.base, expectedPointType=point_type,
                                               iec104Address=dict(ioa=1, typeId=type_id)))

    def test_counter_requires_a_native_direct_mapping(self):
        base = dict(self.base, expectedPointType="counter", iec104Address=dict(ioa=1, typeId=15))
        for change in (dict(operation="scaleOffset"), dict(scale=2), dict(offset=1),
                       dict(sourceKind="calculated"), dict(iec104Address=dict(ioa=1, typeId=13)),
                       dict(expectedPointType="analog")):
            with self.subTest(change=change):
                self.assertFalse(self.mapping.is_valid({**base, **change}))
        udp = dict(self.base, expectedPointType="counter", udpAddress=dict(key="out"))
        self.assertFalse(self.mapping.is_valid(udp))

    def test_cardinality_contract_tracks_the_engineering_configuration(self):
        props = self.schema["properties"]
        self.assertEqual(props["mappings"]["maxItems"], 200_000)
        self.assertEqual(props["controlPoints"]["maxItems"], 4_096)
        self.assertEqual(props["controlMappings"]["maxItems"], 8_192)
        self.assertIn("iec104Ranges", self.schema["required"])


if __name__ == "__main__":
    unittest.main()
