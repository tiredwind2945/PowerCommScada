from copy import deepcopy
import json
from pathlib import Path
import unittest
from test_alarm_inhibition import validator

ROOT=Path(__file__).resolve().parents[2]
class ChannelStateContracts(unittest.TestCase):
    def setUp(self):
        self.fixture=json.loads((ROOT/'tests/fixtures/channel-state.json').read_text())
    def test_wire_shapes_versions_and_original_numbers(self):
        check=validator('forward/v1/channel-state.schema.json');value=self.fixture['batch'];check.validate(value)
        request={k:v for k,v in value.items() if k not in ['channels','sequence','sampledTime']};request['messageType']='ChannelStateRequest';validator('forward/v1/channel-state-request.schema.json').validate(request)
        self.assertEqual(value['channels'][0]['generation'],'9007199254740993')
        for field,replacement in [('protocolVersion',1),('schemaVersion',2),('approved',True),('sequence',1),('channels',[])]:
            self.assertFalse(check.is_valid({**value,field:replacement}),field)
        for field,replacement in [('generation','0'),('state','offline'),('channelId','../other')]:
            invalid=deepcopy(value);invalid['channels'][0][field]=replacement;self.assertFalse(check.is_valid(invalid),field)
        zero=deepcopy(value);zero['channels'][0].update(generation='0',state='unavailable');check.validate(zero)
    def test_optional_runtime_statistics(self):
        check=validator('forward/v1/channel-state.schema.json');value=deepcopy(self.fixture['batch'])
        row=dict(channelId='channel',generation='1',state='running',receivedPoints='7',submittedRequests='8',completedRequests='6',failedRequests='2',queuedRequests=0,lastReceiveTime=None,lastSubmitTime=None,udp=dict(sentDatagrams='6',rejectedRequests='2',lastSendTime=None))
        value['runtimeStatistics']=[row];check.validate(value)
        row['receivedPoints']=7;self.assertFalse(check.is_valid(value))
        row['receivedPoints']='7';row['udp']['remoteConfirmed']=True;self.assertFalse(check.is_valid(value))
    def test_public_expiry_null_and_current_invariants(self):
        check=validator('alarm/channel-state.schema.json');value=self.fixture['public'];check.validate(value)
        check.validate(dict(schemaVersion=1,status='unknown',reason='not_observed',evidence=None,receivedTime=None,validForMillis=0))
        for reason in ['expired','session_unavailable','configuration_changed']:
            check.validate({**value,'status':'stale','reason':reason,'validForMillis':0})
        for field,replacement in [('validForMillis',0),('validForMillis',6001),('reason','expired'),('evidence',None),('receivedTime',None),('channels',[])]:
            self.assertFalse(check.is_valid({**value,field:replacement}),field)
        leaked=deepcopy(value);leaked['evidence']['secret']='no';self.assertFalse(check.is_valid(leaked))
    def test_network_extension_is_closed_and_optional(self):
        check=validator('forward/v1/channel-state.schema.json');value=deepcopy(self.fixture['batch'])
        row=dict(channelId='channel',generation='1',state='running',receivedPoints='7',submittedRequests='8',completedRequests='6',failedRequests='2',queuedRequests=0,lastReceiveTime=None,lastSubmitTime=None,udp=None)
        network=dict(protocol='iec104',role='client',receivedBytes='18446744073709551615',sentBytes='0',reconnectCount='0',errorCount='0',timedOutRequests='0',cancelledRequests='0',droppedRequests='0',inFlightRequests=0,lastErrorCode='timeout')
        row['network']=network;value['runtimeStatistics']=[row];check.validate(value)
        for field,replacement in [('lastErrorCode','path/token'),('message','secret'),('inFlightRequests',True),('receivedBytes',1),('receivedBytes','18446744073709551616'),('protocol','password')]:
            bad=deepcopy(value);bad['runtimeStatistics'][0]['network'][field]=replacement;self.assertFalse(check.is_valid(bad))

if __name__=='__main__':unittest.main()
