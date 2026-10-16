#!/usr/bin/env python3
"""Independent engineering input, API and archive contract boundaries."""
from copy import deepcopy
import base64
import hashlib
import json
from pathlib import Path
import unittest
from jsonschema import Draft202012Validator, RefResolver

ROOT=Path(__file__).resolve().parents[2]
PATH=ROOT/'contracts/project/engineering/v1'
STORE={}
for path in (ROOT/'contracts').rglob('*.schema.json'):
    schema=json.loads(path.read_text())
    # RefResolver in the distro jsonschema version cannot join a fragment to
    # URNs. Resolve those same local resources against their canonical file URL.
    original_id=schema.get('$id')
    if original_id and original_id.startswith('urn:'):
        schema['$id']='https://powercomm.local/'+str(path.relative_to(ROOT))
        STORE[original_id]=schema
    STORE[path.as_uri()]=schema
    STORE['https://powercomm.local/'+str(path.relative_to(ROOT))]=schema
    if '$id' in schema: STORE[schema['$id']]=schema

def validator(name, definition):
    schema=json.loads((PATH/(name+'.schema.json')).read_text())
    Draft202012Validator.check_schema(schema)
    return Draft202012Validator({'$ref':'#/$defs/'+definition,'$defs':schema['$defs']},resolver=RefResolver.from_schema(schema,store=STORE))

def setup():
    raw=b'sourcePointId,name,type,ioa,typeId,equipmentCode\na,Alarm,single_point,1,1,d1\n'
    file=dict(fileId='file-1',name='points.csv',format='csv',contentBase64=base64.b64encode(raw).decode(),sha256=hashlib.sha256(raw).hexdigest(),sheetName='',headerRow=1,mapping={},defaults={})
    source=dict(channelId='channel-1',name='Collection',vendor='Vendor',protocolId='iec104',nodeId='node-1',remoteAddress='192.0.2.1',port=2404,commonAddress=1,stationTimeZone='UTC',equipmentCode='',equipmentName='',category='general',stationCode='site',stationName='Site',files=[file])
    return dict(schemaVersion=1,projectId='project-1',scheme='auxiliary',sources=[source],drawings=[],resolutions={},generated={})

class EngineeringContracts(unittest.TestCase):
    def test_published_configuration_is_read_only_and_does_not_claim_node_application(self):
        schema=json.loads((PATH/'published-configuration-response.schema.json').read_text())
        v=Draft202012Validator(schema,resolver=RefResolver.from_schema(schema,store=STORE))
        body=dict(schemaVersion='1',projectId='project-1',projectName='Station',revisionId='published-1',revisionRowVersion='2',nodeActualStatus='not_verified',channels=[],points=[],directory=None)
        v.validate(body)
        for change in [dict(nodeActualStatus='applied'),dict(revisionRowVersion=2),dict(approved=True)]:
            self.assertFalse(v.is_valid({**body,**change}))
        body['channels']=[dict(channelId='channel-1',nodeId='node-1',role='acquisition',protocolId='iec104',enabled=True,rowVersion='1',iec104Client=dict(schemaVersion=1,configType='iec104Client',remoteAddress='192.0.2.1',port=2404,commonAddress=1,localAddress='',stationTimeZone='UTC',autoReconnect=True,reconnectIntervalMs=5000,automaticGeneralInterrogation=True))]
        body['points']=[dict(pointId='point-1',type='single_point',name='Door',unit='',rowVersion='1',historyPolicy=None,iec104Inputs=[dict(bindingId='binding-1',channelId='channel-1',ioa=1,typeId=1,enabled=True)])]
        v.validate(body)
        body['channels'][0]['password']='not-a-configuration-field';self.assertFalse(v.is_valid(body))
    def test_dwg_original_and_stateless_conversion_are_versioned_and_strict(self):
        value=setup();drawing=deepcopy(value['sources'][0]['files'][0]);drawing.update(fileId='cad-1',name='floor.dwg',format='dwg');value['drawings']=[drawing];validator('engineering-input','persisted').validate(value)
        request=dict(schemaVersion='1',projectId='project-1',sourceSha256='a'*64,contentBase64='QUJDRA==');v=validator('engineering-api','cadConvert');v.validate(request)
        for key in ['path','url','converterPath','approved']:
            changed={**request,key:'untrusted'};self.assertFalse(v.is_valid(changed))
        validator('engineering-api','cadConverted').validate({**request,'format':'dxf','sha256':'b'*64})
    def test_raw_files_and_generated_baselines_are_strict(self):
        v=validator('engineering-input','persisted');value=setup();v.validate(value)
        for key in ['approved','activeRevisionId']:
            changed=deepcopy(value);changed[key]=True;self.assertFalse(v.is_valid(changed))
        changed=deepcopy(value);del changed['sources'][0]['files'][0]['contentBase64'];self.assertFalse(v.is_valid(changed))
        changed=deepcopy(value);changed['generated']={'templateVersion':'auxiliary-monitor.v1'};self.assertFalse(v.is_valid(changed))
    def test_editable_metadata_references_never_allow_client_baselines(self):
        v=validator('engineering-input','editable');value=setup();value.pop('generated');file=value['sources'][0]['files'][0];file.pop('contentBase64');file['size']=12;v.validate(value)
        value['generated']={};self.assertFalse(v.is_valid(value))
    def test_versioned_mutations_require_cas_and_stable_operation_id(self):
        v=validator('engineering-api','save');value=dict(schemaVersion='1',projectId='project-1',revisionId='draft-1',operationId='op-1',expectedRevisionRowVersion='2',expectedSetupRowVersion='0',setup=setup());value['setup'].pop('generated');v.validate(value)
        changed=deepcopy(value);changed['expectedRevisionRowVersion']='02';self.assertFalse(v.is_valid(changed))
        changed=deepcopy(value);del changed['operationId'];self.assertFalse(v.is_valid(changed))
        value['approved']=True;self.assertFalse(v.is_valid(value))
    def test_archive_contains_whole_setup_and_typed_non_executable_receipt(self):
        value=dict(recordType='engineeringSetup',schemaVersion=1,projectId='project-1',revisionId='draft-1',rowVersion='1',contentSha256='a'*64,setup=setup());validator('engineering-package','setup').validate(value)
        receipt=dict(recordType='engineeringOperation',schemaVersion=1,projectId='project-1',revisionId='draft-1',operationId='op-1',actorUserId='user-1',action='generate',requestSha256='b'*64,setupRowVersion='2',revisionRowVersion='3',createdAt='2026-10-15T00:00:00.000Z');v=validator('engineering-package','operation');v.validate(receipt);receipt['execute']=True;self.assertFalse(v.is_valid(receipt))

if __name__=='__main__': unittest.main()
