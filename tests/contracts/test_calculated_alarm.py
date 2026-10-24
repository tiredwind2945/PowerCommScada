#!/usr/bin/env python3
import copy
import json
from pathlib import Path
import unittest
import jsonschema
ROOT=Path(__file__).resolve().parents[2]
STORE={}
for path in (ROOT/'contracts').rglob('*.schema.json'):
    value=json.loads(path.read_text())
    STORE[path.as_uri()]=value
    if '$id' in value:STORE[value['$id']]=value

def validate(path,value):
    file=ROOT/'contracts'/path;schema=STORE[file.as_uri()]
    resolver=jsonschema.RefResolver(file.as_uri(),schema,store=STORE,handlers={'https':lambda uri:STORE[uri]})
    jsonschema.Draft202012Validator(schema,resolver=resolver).validate(value)
def rule():
    return dict(schemaVersion=10,sourceKind='calculated',projectId='project',configRevision='revision',ruleId='alarm',ruleVersion='version',pointId='central',definitionSha256='a'*64,dependencies=['input'],kind='booleanEquals',booleanValue=True,doublePointValue='on',threshold=0,hysteresis=0,activationDelayMillis=0,recoveryDelayMillis=0,severity='warning',guidance='')
def evidence():
    return dict(schemaVersion=1,sourceKind='calculated',projectId='project',configRevision='revision',pointId='central',definitionSha256='a'*64,executionId='execution',sequence='2',availability='current',value=dict(kind='singlePoint',value=True),quality=dict(validity='good',freshness='fresh',test=False,substituted=False,raw=None),sourceTime=None,calculatedAt=dict(seconds='100',nanos=99),dependencies=['input'],evidence=[],errorCode='')
def transition():
    return dict(sourceKind='calculated',transitionId='transition',occurrenceId='occurrence',projectId='project',configRevision='revision',ruleId='alarm',ruleVersion='version',pointId='central',kind='activated',inputId='calculated-live',operatorId='',sequence='2',processedTime=dict(seconds='101',nanos=0),calculationEvidence=evidence())
class CalculatedAlarmContracts(unittest.TestCase):
    def test_rule_uses_explicit_center_source_and_no_physical_identity(self):
        value=rule();validate('alarm/v10/rule.schema.json',value)
        for patch in ({'nodeId':'center'},{'bindingId':'fake'},{'channelId':'fake'},{'activationDelayMillis':1},{'recoveryDelayMillis':1},{'kind':'crossPoint'},{'inhibition':{}},{'dependencies':[]}):
            with self.assertRaises(jsonschema.ValidationError):validate('alarm/v10/rule.schema.json',value|patch)
    def test_transition_and_state_keep_original_calculation_evidence(self):
        value=transition();validate('alarm/v10/transition.schema.json',value)
        for patch in ({'identity':{}},{'point':{}},{'nodeId':'center'}):
            with self.assertRaises(jsonschema.ValidationError):validate('alarm/v10/transition.schema.json',value|patch)
        state=dict(sourceKind='calculated',rowVersion='2',synchronized=True,active=True,acknowledged=False,indeterminate=False,occurrenceId='occurrence',acknowledgedBy='',acknowledgementId='',acknowledgedTime=None,lastSequence='2',calculationEvidence=evidence());validate('alarm/v10/state.schema.json',state)
    def test_full_backup_and_history_extensions_accept_new_source_only_in_new_record_version(self):
        runtime=dict(recordType='alarmRuntimeState',schemaVersion=1,record=dict(schemaVersion=4,rule=rule(),checkpointBase64='YWJj'))
        validate('package/v1/alarm-runtime-state.schema.json',runtime)
        runtime['record']['schemaVersion']=1
        with self.assertRaises(jsonschema.ValidationError):validate('package/v1/alarm-runtime-state.schema.json',runtime)
        archived=dict(recordType='alarmTransition',schemaVersion=1,record=dict(schemaVersion=4,rule=rule(),ordinal='1',transition=transition()));validate('package/v1/alarm-transition.schema.json',archived)
        archived['record']['transition']['calculationEvidence']['value']['value']=1
        with self.assertRaises(jsonschema.ValidationError):validate('package/v1/alarm-transition.schema.json',archived)
if __name__=='__main__':unittest.main()
