import copy
import json
import pathlib
import unittest
from jsonschema import Draft202012Validator
ROOT = pathlib.Path(__file__).resolve().parents[2]
class MonitoringImportSchema(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.schema = json.loads((ROOT / 'contracts/equipment/v1/auxiliary-monitoring-import.schema.json').read_text())
        Draft202012Validator.check_schema(cls.schema)
        cls.validator = Draft202012Validator(cls.schema)
        cls.example = json.loads((ROOT / 'contracts/equipment/v1/auxiliary-monitoring-import.example.json').read_text())
    def test_example(self):
        self.validator.validate(self.example)
    def test_unknown_fields_versions_types_and_budget(self):
        invalid = []
        body = copy.deepcopy(self.example);body['schemaVersion'] = 2;invalid.append(body)
        body = copy.deepcopy(self.example);body['activeRevision'] = 'live';invalid.append(body)
        body = copy.deepcopy(self.example);body['devices'][0]['auxiliaryMonitoring']['signals'][0]['activeValue'] = 'false';invalid.append(body)
        body = copy.deepcopy(self.example);body['devices'][0]['auxiliaryMonitoring']['signals'][0]['pointId'] = 'id\n';invalid.append(body)
        body = copy.deepcopy(self.example);body['devices'][0]['auxiliaryMonitoring']['signals'][0]['unit'] = '\u0000';invalid.append(body)
        body = copy.deepcopy(self.example);body['devices'] = [body['devices'][0]] * 129;invalid.append(body)
        for body in invalid:
            self.assertFalse(self.validator.is_valid(body))
    def test_optional_unbound_and_explicit_false(self):
        body = copy.deepcopy(self.example);body['devices'][0]['auxiliaryMonitoring']['signals'][0]['pointId'] = '';self.validator.validate(body)
        self.assertIs(body['devices'][0]['auxiliaryMonitoring']['signals'][0]['activeValue'], False)
if __name__ == '__main__':
    unittest.main()
