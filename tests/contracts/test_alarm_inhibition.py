"""Offline v7 schema and existing engineering/backup participant checks."""
from copy import deepcopy
import json
from pathlib import Path
import unittest
from jsonschema import Draft202012Validator
from test_package_v2 import LocalOnlyResolver
ROOT = Path(__file__).resolve().parents[2] / 'contracts'
STORE = {}
for path in ROOT.rglob('*.schema.json'):
    value = json.loads(path.read_text())
    STORE['https://powercomm.local/contracts/' + str(path.relative_to(ROOT))] = value
    if '$id' in value:
        STORE[value['$id']] = value

def validator(name):
    schema = json.loads((ROOT / name).read_text())
    schema.setdefault('$id', 'https://powercomm.local/contracts/' + name)
    Draft202012Validator.check_schema(schema)
    return Draft202012Validator(schema, resolver=LocalOnlyResolver.from_schema(schema, store=STORE))

def rule():
    value = dict(schemaVersion=7, kind='booleanEquals', severity='warning', guidance='核对检修条件',
                 booleanValue=True, doublePointValue='on', threshold=0, hysteresis=0,
                 activationDelayMillis=0, recoveryDelayMillis=0,
                 inhibition=dict(ruleId='maintenance', pointId='condition', bindingId='condition-binding', channelId='channel'))
    value.update({key: key for key in ['projectId', 'nodeId', 'ruleId', 'ruleVersion', 'configRevision', 'pointId', 'bindingId', 'channelId']})
    return value

class InhibitionSchemaTest(unittest.TestCase):
    def test_rule_and_invalid_versions(self):
        value = rule(); check = validator('alarm/v7/rule.schema.json'); check.validate(value)
        for key, replacement in [('schemaVersion', 3), ('kind', 'nodeConnectionLost'), ('kind', 'heartbeatTimeout'),
                                 ('inhibition', {}), ('inhibition', None), ('severity', ''), ('conditions', [])]:
            self.assertFalse(check.is_valid({**value, key: replacement}), key)
        for key in value['inhibition']:
            bad = deepcopy(value); del bad['inhibition'][key]
            self.assertFalse(check.is_valid(bad))
        compound = {**value, 'kind': 'compound', 'combination': 'any', 'conditions': [
            dict(kind='analogLow', threshold=10, hysteresis=1), dict(kind='analogHigh', threshold=30, hysteresis=1)]}
        check.validate(compound)
        del compound['combination']; self.assertFalse(check.is_valid(compound))

    def test_engineering_package_uses_existing_participant(self):
        envelope = dict(recordType='alarmRule', schemaVersion=1, rowVersion='1', enabled=True, rule=rule())
        validator('package/v1/alarm-rule.schema.json').validate(envelope)
        envelope['rule']['inhibition']['extra'] = 'unauthorized'
        self.assertFalse(validator('package/v1/alarm-rule.schema.json').is_valid(envelope))

if __name__ == '__main__':
    unittest.main()
