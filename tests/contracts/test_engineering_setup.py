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
    def test_name_recognition_report_cannot_grant_binding_or_control(self):
        recognition=dict(schemaVersion=1,ruleVersion='2026-10-17.2',originalName='空调适配器1#温度',normalizedName='空调1#温度',direction='input',status='matched',bindingEligible=False,device={},signal={},prefixes=[])
        v=validator('engineering-api','nameRecognition');v.validate(recognition)
        self.assertFalse(v.is_valid({**recognition,'bindingEligible':True}))
        self.assertFalse(v.is_valid({**recognition,'direction':'execute'}))
        structure=dict(automatic=True,module='environment',groupName='空调1',ruleId='structure.airProperty',application='generated')
        v=validator('engineering-api','nameStructure');v.validate(structure)
        self.assertFalse(v.is_valid({**structure,'application':'activated'}))
        self.assertFalse(v.is_valid({**structure,'approved':True}))
    def test_auxiliary_runtime_requires_explicit_typed_mapping_without_activation_fields(self):
        value=setup();mapping=dict(equipmentId='e-1',slotId='s-1',pointId='p-1',inputBindingId='i-1',equipmentBindingId='b-1',channelId='channel-1',fileId='file-1',sourceKey='row-1',sourceSheet='遥信',sourceRow=2,ioa=10000,typeId=30,unit='')
        value['auxiliaryDraft']=dict(schemaVersion=1,identitySeed='seed-1',stationName='Site',acquisitionMode='collect',forwardingTargets=[],runtime=dict(schemaVersion=1,purpose='simulation',confirmed=True,mappings=[mapping]))
        v=validator('engineering-input','persisted');v.validate(value)
        for type_id in (15,37):
            counter=deepcopy(value);counter['auxiliaryDraft']['runtime']['mappings'][0]['typeId']=type_id;v.validate(counter)
        for change in [dict(typeId=16),dict(typeId=45),dict(ioa=16777216),dict(sourceRow=0),dict(pointId=''),dict(approved=True)]:
            changed=deepcopy(value);changed['auxiliaryDraft']['runtime']['mappings'][0].update(change);self.assertFalse(v.is_valid(changed))
        changed=deepcopy(value);changed['auxiliaryDraft']['runtime']['activeRevisionId']='r';self.assertFalse(v.is_valid(changed))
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
    def test_auxiliary_structure_options_and_pdf_are_additive_but_strict(self):
        value=setup()
        value['auxiliaryDraft']=dict(schemaVersion=1,identitySeed='seed-1',stationName='Site',acquisitionMode='collect',forwardingTargets=[])
        drawing=deepcopy(value['sources'][0]['files'][0]);drawing.update(fileId='pdf-1',name='plan.pdf',format='pdf');value['drawings']=[drawing]
        v=validator('engineering-input','persisted');v.validate(value)
        changed=deepcopy(value);changed['auxiliaryDraft']['activate']=True;self.assertFalse(v.is_valid(changed))
        changed=deepcopy(value);changed['sources'][0]['files'][0]['format']='pdf';self.assertFalse(v.is_valid(changed))
        changed=deepcopy(value);changed['auxiliaryDraft']['acquisitionMode']='automatic';self.assertFalse(v.is_valid(changed))
    def test_raw_files_and_generated_baselines_are_strict(self):
        v=validator('engineering-input','persisted');value=setup();v.validate(value)
        for key in ['approved','activeRevisionId']:
            changed=deepcopy(value);changed[key]=True;self.assertFalse(v.is_valid(changed))
        changed=deepcopy(value);del changed['sources'][0]['files'][0]['contentBase64'];self.assertFalse(v.is_valid(changed))
        changed=deepcopy(value);changed['generated']={'templateVersion':'auxiliary-monitor.v1'};self.assertFalse(v.is_valid(changed))
    def test_txt_is_a_versioned_raw_point_table_format(self):
        value=setup();value['sources'][0]['files'][0]['format']='txt';value['sources'][0]['files'][0]['name']='points.txt'
        validator('engineering-input','persisted').validate(value)
        editable=deepcopy(value);editable.pop('generated');file=editable['sources'][0]['files'][0];file.pop('contentBase64');file['size']=12
        validator('engineering-input','editable').validate(editable)
        archive=dict(recordType='engineeringSetup',schemaVersion=1,projectId='project-1',revisionId='draft-1',rowVersion='1',contentSha256='a'*64,setup=value)
        validator('engineering-package','setup').validate(archive)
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
