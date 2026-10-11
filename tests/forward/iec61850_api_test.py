#!/usr/bin/env python3
"""SCL inspection, configuration revision persistence and REST contract on owned daemons."""
import argparse
import base64
import copy
import hashlib
import json
from pathlib import Path
import sys
import subprocess
import unittest
import management_api_test as management

ROOT = Path(__file__).resolve().parents[2]
INSPECT = '/api/v1/config/iec61850-resources/inspect'
VALIDATE_OPENAPI = False

class Iec61850ApiTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        management.ManagementApiTests.setUpClass.__func__(cls)
        if VALIDATE_OPENAPI:
            from jsonschema import Draft202012Validator, FormatChecker
            cls.contract = json.loads((ROOT / 'contracts/forward/management/v1/openapi.json').read_text())
            cls.validator = Draft202012Validator
            cls.formats = FormatChecker()

    setUp = management.ManagementApiTests.setUp
    wait_for = management.ManagementApiTests.wait_for
    save = management.ManagementApiTests.save
    validate = management.ManagementApiTests.validate
    apply = management.ManagementApiTests.apply
    wait_operation = management.ManagementApiTests.wait_operation

    def api(self, path, method='GET', body=None, status=200, **kwargs):
        actual, headers, raw = self.service.request(path, method, body, **kwargs)
        self.assertEqual(actual, status, f'{method} {path}: {raw.decode()}\n{self.service.log()}')
        payload = json.loads(raw)
        if VALIDATE_OPENAPI and (path == INSPECT or path.endswith('/commands')):
            key = '/config/iec61850-resources/inspect' if path == INSPECT else '/channels/{id}/commands'
            op = self.contract['paths'][key]['post']
            schema = op['responses'].get(str(status), op['responses']['default'])['content']['application/json']['schema']
            self.validator({'components': self.contract['components'], **schema}, format_checker=self.formats).validate(payload)
            if status < 400:
                self.validator(op['requestBody']['content']['application/json']['schema']).validate(body)
        return payload['error'] if status >= 400 else payload['data']

    def inspection(self):
        data = (ROOT / 'tests/forward/data/iec61850_minimal.scd').read_bytes()
        body = {'fileName':'model.scd','contentBase64':base64.b64encode(data).decode()}
        return data, body, self.api(INSPECT, 'POST', body)

    def test_authenticated_bounded_inspection_does_not_mutate_configuration(self):
        before = self.api('/api/v1/config')
        raw, body, result = self.inspection()
        self.assertEqual(result['resource']['id'], hashlib.sha256(raw).hexdigest())
        self.assertEqual(result['resource']['sha256'], result['resource']['id'])
        self.assertEqual(base64.b64decode(result['resource']['contentBase64']), raw)
        self.assertEqual(result['bytes'], len(raw))
        self.assertGreaterEqual(result['catalog']['totals']['points'], 2)
        self.assertGreaterEqual(result['catalog']['totals']['reports'], 1)
        self.assertTrue(any(p['qualityReference'] and p['timestampReference'] for p in result['catalog']['points']))
        aliases = raw.replace(b'buffered="false"', b'buffered="1"').replace(b'="true"', b'="1"')
        alias_result = self.api(INSPECT, 'POST', {**body, 'contentBase64':base64.b64encode(aliases).decode()})
        self.assertTrue(alias_result['catalog']['reports'][0]['buffered'])
        self.assertEqual(alias_result['catalog']['reports'][0]['reportControlReference'], 'LLN0$BR$urcb')
        self.api(INSPECT, 'POST', body, status=401, authenticated=False)
        self.api(INSPECT, 'POST', {**body,'extra':True}, status=400)
        self.api(INSPECT, 'POST', {**body,'fileName':'../model.scd'}, status=400)
        self.api(INSPECT, 'POST', {**body,'contentBase64':'%%%'}, status=400)
        self.api(INSPECT, 'POST', {**body,'contentBase64':base64.b64encode(b'<SCL>').decode()}, status=422)
        hostile=b'<!DOCTYPE SCL [<!ENTITY x "bad">]><SCL>&x;</SCL>'
        self.api(INSPECT, 'POST', {**body,'contentBase64':base64.b64encode(hostile).decode()}, status=422)
        self.api(INSPECT, 'POST', {**body,'contentBase64':base64.b64encode(b'x'*(2097152+1)).decode()}, status=413)
        self.assertEqual(self.api('/api/v1/config'), before)

    def test_read_requires_an_active_observe_binding_and_reports_completion(self):
        fixture = management.EXECUTABLE.parent.parent.parent / 'tests/forward/powercommforwarder_iec61850_fixture'
        port = management.available_port()
        log = (self.directory / 'mms-source.log').open('wb')
        process = subprocess.Popen([str(fixture), '--mode', 'source', '--port', str(port), '--scd',
            str(ROOT / 'tests/forward/data/iec61850_minimal.scd'), '--seconds', '60'], stdout=log, stderr=log)
        def stop_source():
            self.service.stop()
            if process.poll() is None:
                process.terminate(); process.wait(timeout=8)
            log.close()
        self.addCleanup(stop_source)
        _, _, inspected = self.inspection()
        project = self.api('/api/v1/config')['project']
        project['iec61850Resources'] = [inspected['resource']]
        project['channels'] = [{'id':'mms','name':'MMS real read','protocol':1,'role':0,'enabled':True,
            'config':{'type':'iec61850-client','remoteAddress':'127.0.0.1','port':port,'expectedIed':'IED1',
                'defaultAccessPoint':'S1','scdResourceId':inspected['resource']['id'],'reconnectIntervalMs':100,
                'subscriptions':[]}}]
        project['points'] = [{'id':'status','name':'MMS status','kind':0,'valueType':0}]
        project['bindings'] = [{'id':'observe','pointId':'status','channelId':'mms','mode':0,'enabled':True,
            'address':{'type':'iec61850','ied':'IED1','accessPoint':'S1','domain':'FUNCTIONAL_LD',
                'valueReference':'LLN0$ST$Mod$stVal','qualityReference':'LLN0$ST$Mod$q',
                'timestampReference':'LLN0$ST$Mod$t','access':0}}]
        draft=self.save(project); self.validate(draft['draftRevision']); self.apply(draft['draftRevision'])
        path='/api/v1/channels/mms/commands'
        self.api(path,'POST',{'command':'read'},status=400)
        self.api(path,'POST',{'command':'read','bindingId':'observe','extra':True},status=400)
        self.api(path,'POST',{'command':'read','bindingId':'absent'},status=404)
        result=self.api(path,'POST',{'command':'read','bindingId':'observe'},status=202)
        self.assertEqual(result['bindingId'],'observe'); self.assertTrue(result['requestId'].isdecimal())
        points=self.wait_for(lambda:self.api('/api/v1/points'),lambda p:p['items'][0].get('current'))
        current=points['items'][0]['current']
        self.assertEqual(current['quality']['validity'],'suspect'); self.assertIsNone(current['sourceTime'])
        self.wait_for(lambda:self.api('/api/v1/logs'),lambda p:any('MMS read 完成' in i['message'] for i in p['items']))
        self.api(path,'POST',{'command':'stop'},status=202)
        self.wait_for(lambda:self.api('/api/v1/channels'),lambda p:p['items'][0]['state']=='stopped')
        self.api(path,'POST',{'command':'read','bindingId':'observe'},status=409)

    def test_resource_bytes_follow_revision_restart_and_rollback(self):
        _, _, inspected = self.inspection()
        project = self.api('/api/v1/config')['project']
        project['iec61850Resources'] = [inspected['resource']]
        draft = self.save(project); revision = draft['draftRevision']
        self.validate(revision); self.apply(revision)
        self.service.stop(); self.service.start()
        current = self.api('/api/v1/config')
        self.assertEqual(current['activeRevision'], revision)
        self.assertEqual(current['project']['iec61850Resources'], project['iec61850Resources'])
        stripped=copy.deepcopy(project); stripped.pop('iec61850Resources')
        next_draft=self.save(stripped); next_revision=next_draft['draftRevision']
        self.validate(next_revision); self.apply(next_revision, revision)
        rollback=self.api('/api/v1/config/rollback','POST',{'expectedActiveRevision':next_revision},status=202)
        self.wait_operation(rollback['operationId'])
        self.assertEqual(self.api('/api/v1/config')['activeRevision'],revision)
        corrupt=copy.deepcopy(project); corrupt['iec61850Resources'][0]['sha256']='0'*64
        invalid=self.save(corrupt)
        self.api('/api/v1/config/validate','POST',{'revision':invalid['draftRevision']},status=422)
        self.assertEqual(self.api('/api/v1/config')['activeRevision'],revision)

if __name__ == '__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--executable',type=Path,default=management.EXECUTABLE)
    parser.add_argument('--web-root',type=Path,default=management.WEB_ROOT)
    parser.add_argument('--validate-openapi',action='store_true')
    options,remaining=parser.parse_known_args()
    management.EXECUTABLE=options.executable.resolve(); management.WEB_ROOT=options.web_root.resolve()
    VALIDATE_OPENAPI=options.validate_openapi
    unittest.main(argv=[sys.argv[0],*remaining],verbosity=2)
