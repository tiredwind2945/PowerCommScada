"""Channel rule, original evidence and backup version checks, entirely offline."""
from copy import deepcopy
from test_alarm_inhibition import validator
from pathlib import Path
import json
import unittest

FIXTURE = json.loads((Path(__file__).resolve().parents[1] / 'fixtures/channel-connection-alarm.json').read_text())

class ChannelConnectionSchemaTest(unittest.TestCase):
    def test_rule_version(self):
        check = validator('alarm/v9/rule.schema.json');rule = FIXTURE['rule'];check.validate(rule)
        for key, value in [('schemaVersion',6),('kind','nodeConnectionLost'),('activationDelayMillis',99),
                           ('recoveryDelayMillis',1),('severity',''),('inhibition',{}),('threshold',1)]:
            self.assertFalse(check.is_valid({**rule,key:value}),key)
        validator('package/v1/alarm-rule.schema.json').validate(dict(recordType='alarmRule',schemaVersion=1,rowVersion='1',enabled=True,rule=rule))

    def test_evidence_preserves_original_typed_source(self):
        evidence=FIXTURE['transition']['connection'];check=validator('alarm/v9/evidence.schema.json');check.validate(evidence)
        for key,value in [('schemaVersion',1),('connected',True),('disconnectReason','session_timeout'),('channel',{}),('extra',True)]:
            self.assertFalse(check.is_valid({**evidence,key:value}),key)
        value=deepcopy(evidence);value['channel']['channel']['state']='stopped';value['disconnectReason']='configuration_changed';check.validate(value)
        value['disconnectReason']='transport_disconnected';self.assertFalse(check.is_valid(value))
        value=deepcopy(evidence);value['channel']['sequence']=9007199254740993;self.assertFalse(check.is_valid(value))

    def test_backup_pairing(self):
        state=dict(recordType='alarmRuntimeState',schemaVersion=1,record=dict(schemaVersion=2,rule=FIXTURE['rule'],checkpointBase64='YQ=='))
        check=validator('package/v1/alarm-runtime-state.schema.json');check.validate(state)
        for version in [1,3]:
            bad=deepcopy(state);bad['record']['schemaVersion']=version;self.assertFalse(check.is_valid(bad))
        event=dict(recordType='alarmTransition',schemaVersion=1,record=dict(schemaVersion=2,ordinal='1',rule=FIXTURE['rule'],transition=FIXTURE['transition']))
        check=validator('package/v1/alarm-transition.schema.json');check.validate(event)
        for field in ['point','identity','connection']:
            bad=deepcopy(event)
            if field=='identity':bad['record']['transition'][field]['streamId']='node-connection'
            elif field=='connection':bad['record']['transition'][field]['schemaVersion']=1
            else:bad['record']['transition'][field]='YQ=='
            self.assertFalse(check.is_valid(bad),field)
        validator('alarm/v9/transition.schema.json').validate(FIXTURE['transition'])

if __name__=='__main__':unittest.main()
