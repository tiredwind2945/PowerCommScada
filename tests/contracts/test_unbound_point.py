#!/usr/bin/env python3
"""Explicit unbound creation intent, without declaring a fake protocol."""
import json
from pathlib import Path
import unittest
import jsonschema

ROOT=Path(__file__).resolve().parents[2]
STORE={}
for path in (ROOT/'contracts').rglob('*.schema.json'):
    schema=json.loads(path.read_text())
    STORE[path.as_uri()]=schema
    if '$id' in schema:STORE[schema['$id']]=schema
FILE=ROOT/'contracts/http/v1/draft-point-create.schema.json'
SCHEMA=STORE[FILE.as_uri()]
VALIDATOR=jsonschema.Draft202012Validator(SCHEMA,resolver=jsonschema.RefResolver(
    FILE.as_uri(),SCHEMA,store=STORE,handlers={'https':lambda uri:STORE[uri]}))

def body():
    return dict(schemaVersion='1',projectId='project',revisionId='draft',pointId='output',
        type='single_point',name='未绑定点',unit='',expectedRevisionRowVersion='1',
        iec104Inputs=[],historyPolicy=None,sourceKind='unbound')

class UnboundPointContracts(unittest.TestCase):
    def test_reference_insert_requires_a_versioned_acquisition_reference(self):
        value=body();value.pop('sourceKind');value['iec104Inputs']=[dict(bindingId='binding',channelId='channel',ioa=2,typeId=1,enabled=True)]
        reference=dict(referencePointId='reference',expectedReferenceRowVersion='7')
        VALIDATOR.validate(value|reference)
        for patch in ({'referencePointId':'reference'},{'expectedReferenceRowVersion':'7'},reference|{'sourceKind':'unbound'},reference|{'inputProtocol':'iec61850'},reference|{'iec104Inputs':[]},reference|{'expectedReferenceRowVersion':'0'}):
            with self.assertRaises(jsonschema.ValidationError):VALIDATOR.validate(value|patch)
    def test_unbound_is_explicit_and_has_no_protocol_or_input(self):
        VALIDATOR.validate(body())
        VALIDATOR.validate(body()|dict(type='analog',unit='kV'))
        for patch in ({'sourceKind':'calculated'},{'sourceKind':'acquired'},
            {'inputProtocol':'iec61850'},{'type':'double_point'},{'type':'counter'},
            {'iec104Inputs':[dict(bindingId='binding',channelId='channel',ioa=1,typeId=1,enabled=True)]}):
            with self.assertRaises(jsonschema.ValidationError):VALIDATOR.validate(body()|patch)
    def test_existing_mms_and_acquisition_shapes_remain_compatible(self):
        value=body();value.pop('sourceKind')
        with self.assertRaises(jsonschema.ValidationError):VALIDATOR.validate(value)
        VALIDATOR.validate(value|dict(inputProtocol='iec61850'))
        VALIDATOR.validate(value|dict(iec104Inputs=[dict(bindingId='binding',channelId='channel',ioa=1,typeId=1,enabled=True)]))
    def test_existing_history_policy_remains_available(self):
        policy=dict(schemaVersion=1,onValueChange=True,onQualityChange=True,
            periodicMillis=1000,maximumGapMillis=None,floatDeadband=0,inputSource='realtime')
        VALIDATOR.validate(body()|dict(historyPolicy=policy))

if __name__=='__main__':unittest.main()
