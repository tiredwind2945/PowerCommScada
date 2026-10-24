"""Offline cross-point rule, evidence and package version checks (no network)."""
from copy import deepcopy
from test_alarm_inhibition import validator, rule as previous_rule
import unittest
import json
from pathlib import Path

def leaf(name):
    result=previous_rule();result.pop('inhibition');result.update(schemaVersion=3,ruleId=name,pointId=name+'-point',bindingId=name+'-binding',projectId='project',configRevision='revision',nodeId='node',channelId='channel',ruleVersion='v1');return result

def combined():
    a,b=leaf('a'),leaf('b');return {**a,'schemaVersion':8,'ruleId':'combined','kind':'crossPoint','combination':'all','inputs':[{key:source[key] for key in ['ruleId','pointId','bindingId','channelId']} for source in [a,b]]}

class CrossPointSchemaTest(unittest.TestCase):
    def test_rule_boundaries(self):
        value=combined();check=validator('alarm/v8/rule.schema.json');check.validate(value)
        for key,replacement in [('schemaVersion',7),('kind','compound'),('activationDelayMillis',1),('inputs',[]),('combination','script'),('inhibition',{}),('conditions',[])]:
            self.assertFalse(check.is_valid({**value,key:replacement}),key)
        extra=deepcopy(value);extra['inputs'][0]['approved']=True;self.assertFalse(check.is_valid(extra))

    def test_package_version_is_bound_to_kind(self):
        rule=combined();validator('package/v1/alarm-rule.schema.json').validate(dict(recordType='alarmRule',schemaVersion=1,rowVersion='1',enabled=True,rule=rule))
        record=dict(schemaVersion=3,rule=rule,checkpointBase64='YQ==')
        envelope=dict(recordType='alarmRuntimeState',schemaVersion=1,record=record);check=validator('package/v1/alarm-runtime-state.schema.json');check.validate(envelope)
        for version in [1,2]:
            bad=deepcopy(envelope);bad['record']['schemaVersion']=version;self.assertFalse(check.is_valid(bad))
        evidence=dict(schemaVersion=1,triggerRuleId='a',inputs=[dict(rule=leaf(name),checkpointBase64='YQ==') for name in ['a','b']]);check=validator('alarm/v8/evidence.schema.json');check.validate(evidence)
        evidence['inputs'][0]['rule']=combined();self.assertFalse(check.is_valid(evidence))

    def test_public_and_stored_transition_evidence(self):
        fixture=json.loads((Path(__file__).resolve().parents[1]/'fixtures/alarm-cross-point-public.json').read_text())
        value=fixture['transition'];validator('alarm/v8/transition.schema.json').validate(value)
        validator('alarm/v8/public-evidence.schema.json').validate(value['composite'])
        leaked=deepcopy(value['composite']);leaked['inputs'][0]['checkpointBase64']='YQ=='
        self.assertFalse(validator('alarm/v8/public-evidence.schema.json').is_valid(leaked))
        private=deepcopy(value);private['point']='YQ=='
        private['composite']['inputs']=[dict(rule=entry['rule'],checkpointBase64='YQ==') for entry in value['composite']['inputs']]
        envelope=dict(recordType='alarmTransition',schemaVersion=1,record=dict(schemaVersion=3,ordinal='1',rule=fixture['record']['rule'],transition=private))
        check=validator('package/v1/alarm-transition.schema.json');check.validate(envelope)
        bad=deepcopy(envelope);bad['record']['schemaVersion']=1;self.assertFalse(check.is_valid(bad))

if __name__=='__main__':unittest.main()
