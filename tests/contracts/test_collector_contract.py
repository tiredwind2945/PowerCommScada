"""Collector wire contract checks; runtime scope/sequence checks remain native/Web tests."""
import copy
import json
from pathlib import Path
import unittest
import jsonschema

ROOT = Path(__file__).resolve().parents[2]
CONTRACTS = ROOT / 'contracts'


def validator(path):
    schema = json.loads((CONTRACTS / path).read_text())
    dependencies = [path, 'http/v1/realtime-point-response.schema.json']
    store = {}
    for dependency in dependencies:
        value = json.loads((CONTRACTS / dependency).read_text())
        store[value['$id']] = value
    jsonschema.Draft202012Validator.check_schema(schema)
    return jsonschema.Draft202012Validator(schema, resolver=jsonschema.RefResolver.from_schema(schema, store=store))


class CollectorContractTest(unittest.TestCase):
    def test_sample_and_provenance(self):
        scene = json.loads((CONTRACTS / 'screens/v1/examples/collector-32.scene.json').read_text())
        check = validator('screens/v1/scene.schema.json')
        check.validate(scene)
        self.assertEqual(len(scene['collector']['devices']), 32)
        invalid = copy.deepcopy(scene)
        invalid['collector']['generation']['rows'][0]['notApplicable'] = ['invented']
        self.assertFalse(check.is_valid(invalid))

    def test_subscription_caps_and_unavailable_state(self):
        check = validator('screens/v1/subscription.schema.json')
        message = dict(schemaVersion=1, messageType='ScreenSnapshot', sequence='1', projectId='p',
                       screenId='s', revisionId='r', rowVersion='1', deviceKey='',
                       points=[dict(nodeId='n', pointId=f'p-{i}', availability='unavailable', state=None) for i in range(288)])
        check.validate(message)
        message['points'].append(message['points'][0])
        self.assertFalse(check.is_valid(message))
        message['points'] = []
        message['messageType'] = 'ScreenDelta'
        check.validate(message)  # Authorized empty heartbeat.
        message['sequence'] = '0'
        self.assertFalse(check.is_valid(message))

    def test_double_point_quality_and_missing_source_time(self):
        check = validator('screens/v1/subscription.schema.json')
        point = dict(pointId='p', bindingId='b', channelId='c', sourceGeneration='1',
                     value=dict(kind='doublePoint', value='intermediate'),
                     quality=dict(validity='bad', freshness='stale', test=False, substituted=False, raw=None),
                     sourceTime=None, receivedTime=dict(seconds='1', nanos=0))
        state = dict(schemaVersion=1, projectId='p', nodeId='n', instanceId='i', configRevision='r',
                     streamId='stream', sessionEpoch='1', availability='stale', point=point)
        message = dict(schemaVersion=1, messageType='ScreenSnapshot', sequence='1', projectId='p', screenId='s',
                       revisionId='r', rowVersion='1', deviceKey='device',
                       points=[dict(nodeId='n', pointId='p', availability='stale', state=state)])
        check.validate(message)
        message['points'][0]['availability'] = 'unavailable'
        self.assertFalse(check.is_valid(message))


if __name__ == '__main__':
    unittest.main()
