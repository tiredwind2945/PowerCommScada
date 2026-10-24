#!/usr/bin/env python3
"""History extension wire boundaries; every reference resolves from this repository."""
import copy
import json
from pathlib import Path
import unittest
import jsonschema

ROOT = Path(__file__).resolve().parents[2]
FILE = ROOT / 'contracts/http/v1/history-extensions.schema.json'
SCHEMA = json.loads(FILE.read_text())
store = {}
for path in (ROOT / 'contracts').rglob('*.schema.json'):
    value = json.loads(path.read_text())
    if '$id' in value:
        store[value['$id']] = value

def sample():
    return dict(nodeId='node', instanceId='instance', configRevision='revision', streamId='stream', sessionEpoch='1', sequence='1', point=dict(pointId='point', bindingId='binding', channelId='channel', sourceGeneration='1', value=dict(kind='uint64', value='18446744073709551615'), quality=dict(validity='good', freshness='fresh', test=False, substituted=False, raw=None), sourceTime=None, receivedTime=dict(seconds='1', nanos=0)))

class HistoryExtensions(unittest.TestCase):
    def validate(self, name, value):
        jsonschema.Draft202012Validator({**SCHEMA, '$ref': '#/$defs/' + name}, resolver=jsonschema.RefResolver.from_schema(SCHEMA, store=store)).validate(value)

    def test_schemas_are_valid(self):
        jsonschema.Draft202012Validator.check_schema(SCHEMA)

    def test_export_rejects_cursor_and_partial_result(self):
        query=dict(projectId='project',pointId='point',fromSeconds='0',fromNanos='0',throughSeconds='2',throughNanos='0',limit='500')
        self.validate('exportQuery',query)
        for patch in ({'limit':'100'}, {'afterSequence':'2'}, {'approved':True}):
            with self.assertRaises(jsonschema.ValidationError):self.validate('exportQuery',query|patch)
        result=dict(schemaVersion=1,kind='history',projectId='project',pointId='point',**{'from':dict(seconds='0',nanos=0)},through=dict(seconds='2',nanos=0),timeZone='UTC',timeBasis='received',generatedAt='2026-10-24T00:00:00.000Z',producerVersion='development',complete=True,snapshotConsistency='repeatableRead',pageCount=1,sampleCount=1,samples=[sample()],retainedFrom=None)
        self.validate('exportResponse',result)
        for patch in ({'complete':False},{'pageCount':65},{'timeBasis':'source'},{'snapshotConsistency':'pagedReads'}):
            with self.assertRaises(jsonschema.ValidationError):self.validate('exportResponse',result|patch)
        bad=copy.deepcopy(result);bad['samples'][0]['point']['value']['value']=18446744073709551615
        with self.assertRaises(jsonschema.ValidationError):self.validate('exportResponse',bad)

    def test_retention_requests_have_no_actor_cutoff_or_forged_approval(self):
        base=dict(schemaVersion=1,projectId='project',pointId='point',kind='history')
        actions=[base|dict(action='configure',expectedRowVersion='0',enabled=False,retentionDays=1095),base|dict(action='prepare',expectedRowVersion='1',operationId='original'),base|dict(action='execute',operationId='original')]
        for request in actions:
            self.validate('retentionAction',request)
            for patch in ({'actorId':'user'},{'approved':True},{'cutoff':dict(seconds='5',nanos=0)}):
                with self.assertRaises(jsonschema.ValidationError):self.validate('retentionAction',request|patch)
        with self.assertRaises(jsonschema.ValidationError):self.validate('retentionAction',actions[0]|dict(expectedRowVersion=0))
        with self.assertRaises(jsonschema.ValidationError):self.validate('retentionAction',actions[2]|dict(expectedRowVersion='1'))

    def test_aggregate_carries_exact_original_minimum_and_maximum(self):
        witness=sample()
        result=dict(schemaVersion=1,projectId='project',pointId='point',**{'from':dict(seconds='0',nanos=0)},through=dict(seconds='2',nanos=0),complete=True,snapshotConsistency='repeatableRead',timeBasis='received',bucketSeconds=2,maximumGapSeconds=1,scannedCount='1',retainedFrom=None,buckets=[dict(**{'from':dict(seconds='0',nanos=0)},through=dict(seconds='2',nanos=0),count='1',missing=False,segments=[dict(count='1',numeric=True,minimum=witness,maximum=witness,representatives=[witness])])])
        self.validate('aggregateResponse',result)
        result['buckets'][0]['segments'][0]['minimum']=None
        with self.assertRaises(jsonschema.ValidationError):self.validate('aggregateResponse',result)

    def test_aggregate_long_window_and_large_bucket_contract(self):
        query=dict(projectId='project',pointId='point',fromSeconds='0',fromNanos='0',throughSeconds='315360000',throughNanos='0',limit='500',bucketSeconds='2678400',gapSeconds='315360000')
        self.validate('aggregateQuery',query)
        for patch in ({'afterSequence':'1'},{'approved':True},{'bucketSeconds':'0'}):
            with self.assertRaises(jsonschema.ValidationError):self.validate('aggregateQuery',query|patch)

    def test_calculated_history_has_no_acquisition_identity_and_keeps_failure_null(self):
        schema=store['https://powercommscada.local/contracts/http/v1/calculated-history.schema.json']
        validate=lambda value:jsonschema.Draft202012Validator(schema,resolver=jsonschema.RefResolver.from_schema(schema,store=store)).validate(value)
        value=dict(schemaVersion=1,sourceKind='calculated',projectId='project',configRevision='revision',pointId='calculated',definitionSha256='a'*64,executionId='execution',sequence='9007199254740993',availability='current',value=dict(kind='int64',value='9223372036854775807'),quality=sample()['point']['quality'],sourceTime=None,calculatedAt=dict(seconds='1',nanos=123),dependencies=['input'],evidence=[],errorCode='')
        validate(value)
        for patch in ({'nodeId':'center'},{'bindingId':'fake'},{'sourceGeneration':'1'}):
            with self.assertRaises(jsonschema.ValidationError):validate(value|patch)
        value.update(availability='unavailable',value=None,errorCode='CALCULATION_INPUT_MISSING',quality=value['quality']|dict(validity='bad',freshness='unknown'))
        validate(value)
        with self.assertRaises(jsonschema.ValidationError):validate(value|dict(value=dict(kind='singlePoint',value=False)))

if __name__ == '__main__':unittest.main()
