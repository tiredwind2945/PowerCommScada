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
    def test_point_file_check_is_stateless_bounded_and_never_a_generation_token(self):
        file=setup()['sources'][0]['files'][0]
        request=dict(schemaVersion='1',projectId='project-1',channelId='channel-1',file=file)
        v=validator('point-file-check','request');v.validate(request)
        self.assertFalse(v.is_valid({**request,'operationId':'save-1'}))
        bad=deepcopy(request);bad['file']['format']='dxf';self.assertFalse(v.is_valid(bad))
        bad=deepcopy(request);del bad['file']['contentBase64'];self.assertFalse(v.is_valid(bad))
        response=dict(schemaVersion='1',projectId='project-1',channelId='channel-1',fileId=file['fileId'],sha256=file['sha256'],valid=True,generationEligible=False,issueCount=0,issues=[],files=[],warnings=[dict(code='SHEET_SKIPPED',message='说明未导入')])
        v=validator('point-file-check','response');v.validate(response)
        self.assertFalse(v.is_valid({**response,'generationEligible':True}))
        self.assertFalse(v.is_valid({**response,'planToken':'a'*64}))
        self.assertFalse(v.is_valid({**response,'valid':False}))
        local={k:value for k,value in response.items() if k!='projectId'}
        validator('point-file-check','fileCheck').validate(local)
        self.assertFalse(validator('point-file-check','fileCheck').is_valid({**local,'projectId':'local-project'}))
        self.assertFalse(v.is_valid({**response,'warnings':[dict(code='SHEET_SKIPPED')]}))
    def test_history_switch_is_optional_boolean_in_all_input_forms(self):
        for definition in ('persisted', 'editable', 'summary'):
            value=setup()
            if definition!='persisted':value.pop('generated')
            if definition=='summary':
                value['generatedTemplateVersion']=None
                for source in value['sources']:
                    for file in source['files']:
                        file['size']=len(base64.b64decode(file.pop('contentBase64')))
            v=validator('engineering-input',definition)
            v.validate(value)
            for enabled in (False,True):v.validate({**value,'historyRecordingEnabled':enabled})
            for invalid in ('false',0,1,None,{}):self.assertFalse(v.is_valid({**value,'historyRecordingEnabled':invalid}))

    def test_assignment_archive_segments_stay_bounded(self):
        schema=json.loads((ROOT/'contracts/equipment/v2/point-assignment-segment.schema.json').read_text());Draft202012Validator.check_schema(schema);v=Draft202012Validator(schema)
        row=dict(pointId='p1',ownerType='equipment',ownerId='device',rowVersion='1')
        record=dict(schemaVersion=1,recordType='pointAssignmentsSegment',projectId='p',revisionId='r',rowVersion='1',assignments=dict(schemaVersion=2,projectId='p',revisionId='r',rowVersion='1',assignments=[row]),segment=dict(index=0,count=1,totalCount=1));v.validate(record)
        for segment in [dict(index=200,count=201,totalCount=100001),dict(index=-1,count=1,totalCount=1)]:self.assertFalse(v.is_valid({**record,'segment':segment}))
        bad=deepcopy(record);bad['assignments']['assignments']=[row]*501;self.assertFalse(v.is_valid(bad))
        self.assertFalse(v.is_valid({**record,'activationEligible':True}))

    def test_point_baseline_payload_contract_resolves_and_rejects_extra_fields(self):
        schema=json.loads((PATH/'point-baseline.schema.json').read_text());Draft202012Validator.check_schema(schema)
        v=Draft202012Validator(schema,resolver=RefResolver.from_schema(schema,store=STORE))
        row=dict(schemaVersion=1,recordType='engineeringPointBaseline',projectId='p',revisionId='r',pointId='pt',rowVersion='1',contentSha256='a'*64,
                 point=dict(type='single_point',name='Signal',unit='',inputs=[dict(bindingId='b',channelId='c',ioa=1,typeId=1,enabled=True)],historyPolicy=None),
                 origin=dict(channelId='c',sourcePointKey='source',fileId='f',row=2,equipmentId='e',equipmentCode='device',stationId='s',stationCode='station'))
        v.validate(row)
        for patch in [dict(approved=True),dict(pointId='bad id'),dict(contentSha256='invalid'),dict(rowVersion='0')]:self.assertFalse(v.is_valid({**row,**patch}))
        bad=deepcopy(row);bad['point']['inputs']=[];self.assertFalse(v.is_valid(bad))

    def test_external_baselines_only_belong_to_central(self):
        value=setup();value['generated']=dict(templateVersion='engineering.v1',channels={},points={},equipment={},screens={},origins={},screenKeys={},inputSha256='a'*64,revisionRowVersion='1',pointStorage=dict(schemaVersion=1,count=0))
        # Obtain the current template constant from the schema itself.
        schema=json.loads((PATH/'engineering-input.schema.json').read_text())
        value['generated']['templateVersion']=schema['$defs']['generated']['properties']['templateVersion']['const']
        v=validator('engineering-input','persisted');self.assertFalse(v.is_valid(value))
        value['scheme']='central';v.validate(value)

    def test_verification_is_only_a_bounded_receipt(self):
        schema=json.loads((PATH/'staging-verification.schema.json').read_text());Draft202012Validator.check_schema(schema);v=Draft202012Validator(schema)
        receipt=dict(schemaVersion=1,verifiedTaskRowVersion='5',planTaskRowVersion='3',rowCount=100000,pointCount=100000,draftCommitted=False,verifiedAt='2026-11-03T00:00:00.000Z',sourceSha256='a'*64,preparedSha256='b'*64,structureSha256='c'*64,assignmentsSha256='d'*64);v.validate(receipt)
        for patch in [dict(draftCommitted=True),dict(pointCount=100001),dict(rowCount=200001),dict(structureSha256='invalid'),dict(approved=True)]:self.assertFalse(v.is_valid({**receipt,**patch}))

    def test_preparation_is_bounded_frozen_evidence(self):
        schema=json.loads((PATH/'staging-preparation.schema.json').read_text());Draft202012Validator.check_schema(schema);v=Draft202012Validator(schema)
        p=dict(schemaVersion=1,state='preparing',planTaskRowVersion='3',planContentSha256='a'*64,sourceSha256='b'*64,preparedSha256='c'*64,afterRow=500,pointCount=500,startedAt='2026-11-03T00:00:00.000Z');v.validate(p)
        for patch in [dict(afterRow=200001),dict(pointCount=100001),dict(state='published'),dict(approved=True)]:self.assertFalse(v.is_valid({**p,**patch}))
        schema=json.loads((PATH/'prepared-row.schema.json').read_text());Draft202012Validator.check_schema(schema);v=Draft202012Validator(schema,resolver=RefResolver.from_schema(schema,store=STORE))
        row=dict(schemaVersion=1,planTaskRowVersion='3',choice='delete',point=None,sha256='a'*64);v.validate(row)
        point=dict(type='analog',name='Voltage',unit='V',inputs=[],historyPolicy=None,stateSemantics=None,sourceRowVersion='1');v.validate({**row,'choice':'keep_current','point':point})
        self.assertFalse(v.is_valid({**row,'point':{**point,'approved':True}}))

    def test_review_optional_payloads_do_not_grant_generation(self):
        schema=json.loads((PATH/'staging-review-plan.schema.json').read_text());v=Draft202012Validator(schema);Draft202012Validator.check_schema(schema)
        plan=dict(schemaVersion=1,taskRowVersion='3',readyForGeneration=True,generationEligible=False,counts=dict(added=1,modified=0,kept=0,deleted=0,unresolved=0),pointCount=1,blockerCount=0,blockers=[],contentSha256='a'*64,createdAt='2026-11-03T00:00:00.000Z');v.validate(plan)
        for patch in [dict(generationEligible=True),dict(approved=True),dict(pointCount=200001)]:self.assertFalse(v.is_valid({**plan,**patch}))
        schema=json.loads((PATH/'staging-decision.schema.json').read_text());v=Draft202012Validator(schema);v.validate(dict(schemaVersion=1,choice='keep_current',ownerEquipmentId='',actorUserId='u',taskRowVersion='3',decidedAt='2026-11-03T00:00:00.000Z'))

    def test_staging_contract_is_bounded_non_executable_and_backed_in_all_dialects(self):
        schema=json.loads((PATH/'staging-task.schema.json').read_text());Draft202012Validator.check_schema(schema);v=Draft202012Validator(schema)
        task=dict(schemaVersion=1,recordType='engineeringStaging',projectId='p',revisionId='r',taskId='t',inspectionId='i',actorUserId='u',inputSha256='a'*64,setupRowVersion='1',revisionRowVersion='1',rowVersion='1',state='parsing',fileIndex=0,afterSourceRow=0,afterPointId='',rowCount=0,counts={k:0 for k in ['added','modified','unchanged','conflict','source_removed']},generationEligible=False,createdAt='2026-11-02T00:00:00.000Z',updatedAt='2026-11-02T00:00:00.000Z')
        v.validate(task)
        for patch in [dict(generationEligible=True),dict(state='published'),dict(rowCount=200001),dict(fileIndex=201),dict(approved=True)]:self.assertFalse(v.is_valid({**task,**patch}))
        row=json.loads((PATH/'staged-row.schema.json').read_text());page=json.loads((PATH/'staging-page.schema.json').read_text());Draft202012Validator.check_schema(row);Draft202012Validator.check_schema(page)
        self.assertEqual(page['properties']['rows']['maxItems'],100)
        for dialect in ('mysql','kingbase','dameng'):
            tasksql=(ROOT/'server/persistence/migrations'/dialect/'0049_01_engineering_staging_tasks.sql').read_text();rowsql=(ROOT/'server/persistence/migrations'/dialect/'0049_02_engineering_staged_rows.sql').read_text()
            self.assertIn('PRIMARY KEY (project_id, task_id)',tasksql);self.assertIn('UNIQUE (project_id, task_id, point_id)',rowsql);self.assertIn('REFERENCES project_engineering_staging_tasks',rowsql)

    def test_inspection_task_never_grants_generation_and_has_bounded_reports(self):
        schema=json.loads((PATH/'inspection-task.schema.json').read_text());v=Draft202012Validator(schema)
        task=dict(schemaVersion=1,recordType='engineeringInspection',projectId='p',revisionId='r',taskId='t',actorUserId='u',inputSha256='a'*64,setupRowVersion='1',revisionRowVersion='1',rowVersion='1',state='pending',totalFiles=80,rowCount=0,errorCount=0,generationEligible=False,reports=[],createdAt='2026-11-02T00:00:00.000Z',updatedAt='2026-11-02T00:00:00.000Z')
        v.validate(task)
        v.validate({**task,'validation':dict(profile='iec104-input-v1',completed=False)})
        for invalid in [None,dict(profile='unknown',completed=False),dict(profile='iec104-input-v1',completed=1),dict(profile='iec104-input-v1',completed=False,approved=True)]:self.assertFalse(v.is_valid({**task,'validation':invalid}))
        for patch in [dict(generationEligible=True),dict(totalFiles=201),dict(state='published'),dict(rowCount=100002),dict(approved=True)]:self.assertFalse(v.is_valid({**task,**patch}))
        for dialect in ('mysql','kingbase','dameng'):
            sql=(ROOT/'server/persistence/migrations'/dialect/'0047_engineering_inspections.sql').read_text()
            self.assertIn('PRIMARY KEY (project_id, task_id)',sql);self.assertIn('record_json',sql)

    def test_forward_and_central_100_source_input_keeps_auxiliary_limit(self):
        value=setup();value['scheme']='central'
        source=value['sources'][0]
        value['sources']=[]
        for i in range(100):
            item=deepcopy(source);item['channelId']=f'channel-{i}';item['files'][0]['fileId']=f'file-{i}';value['sources'].append(item)
        for definition in ('persisted','editable','summary'):
            sample=deepcopy(value)
            if definition!='persisted':sample.pop('generated')
            if definition=='summary':
                sample['generatedTemplateVersion']=None
                for source in sample['sources']:
                    source['files'][0].pop('contentBase64');source['files'][0]['size']=78
            extra=deepcopy(sample['sources'][0]);extra['channelId']='channel-100';extra['files'][0]['fileId']='file-100'
            v=validator('engineering-input',definition);v.validate(sample)
            self.assertFalse(v.is_valid({**sample,'sources':sample['sources']+[extra]}))
            v.validate({**sample,'scheme':'forward'})
            self.assertFalse(v.is_valid({**sample,'scheme':'auxiliary'}))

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
    def test_published_page_is_bounded_and_count_is_not_page_size(self):
        schema=json.loads((PATH/'published-configuration-page.schema.json').read_text())
        v=Draft202012Validator(schema,resolver=RefResolver.from_schema(schema,store=STORE))
        body=dict(schemaVersion='1',projectId='project-1',projectName='Stations',revisionId='published-1',revisionRowVersion='2',nodeActualStatus='not_verified',channels=[],points=[],directory=None,pointCount=200000,nextAfterPointId=None,filter=dict(channelId='',equipmentId='',text=''))
        v.validate(body)
        for change in [dict(pointCount=200001),dict(pointCount=-1),dict(nextAfterPointId=''),dict(nodeActualStatus='applied'),dict(filter=dict(text='',channelId='',equipmentId='',approved=True))]:
            self.assertFalse(v.is_valid({**body,**change}))
        point=dict(pointId='point-1',type='single_point',name='Status',unit='',rowVersion='1',iec104Inputs=[],historyPolicy=None)
        body['points']=[point]*101;self.assertFalse(v.is_valid(body))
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
    def test_external_baseline_header_cannot_mix_inline_points(self):
        v=validator('engineering-input','generated')
        value=dict(templateVersion='auxiliary-monitor.v1',channels={},points={},equipment={},screens={},origins={},screenKeys={},inputSha256='a'*64,revisionRowVersion='2',pointStorage=dict(schemaVersion=1,count=100000))
        v.validate(value)
        bad=deepcopy(value);bad['pointStorage']['count']=100001;self.assertFalse(v.is_valid(bad))
        bad=deepcopy(value);bad['origins']={'p':{}};self.assertFalse(v.is_valid(bad))
        bad=deepcopy(value);bad['pointStorage']['mode']='unsafe';self.assertFalse(v.is_valid(bad))

    def test_inline_generated_limits_and_unassigned_origins(self):
        v=validator('engineering-input','persisted');value=setup();value['scheme']='central'
        point=dict(type='counter',name='Energy',unit='',inputs=[dict(channelId='channel-1')],historyPolicy=None)
        origin=dict(channelId='channel-1',fileId='file-1',equipmentId='',equipmentCode='',stationId='station-1',stationCode='site',sourcePointKey='source-1',row=2,unassigned=True)
        value['generated']=dict(templateVersion='auxiliary-monitor.v1',channels={},points={'p':point},equipment={},screens={},origins={'p':origin},screenKeys={},inputSha256='a'*64,revisionRowVersion='1')
        v.validate(value)
        for change in (dict(unassigned=False),dict(equipmentId='device-1'),dict(equipmentCode='device-1')):
            bad=deepcopy(value);bad['generated']['origins']['p'].update(change);self.assertFalse(v.is_valid(bad))
        bad=deepcopy(value);del bad['generated']['origins']['p']['unassigned'];self.assertFalse(v.is_valid(bad))
        assigned={**origin,'equipmentId':'device-1','equipmentCode':'device-1'};del assigned['unassigned']
        value['generated']['origins']['p']=assigned;v.validate(value)
        # Exercise the actual persisted contract on both sides of each scheme's limit.
        # Check the maps separately: the schema bounds each map independently;
        # key equality and referential integrity are enforced by the server.
        for field,entry in (('points',point),('origins',origin)):
            value['generated']['points']={};value['generated']['origins']={}
            rows={f'p{i}':entry for i in range(100000)}
            value['generated'][field]=rows;value['scheme']='central';v.validate(value)
            rows['overflow']=entry;self.assertFalse(v.is_valid(value));del rows['overflow']
            for scheme in ('forward','auxiliary'):
                value['scheme']=scheme;value['generated'][field]=dict(list(rows.items())[:40000]);v.validate(value)
                value['generated'][field]['overflow']=entry;self.assertFalse(v.is_valid(value))

    def test_plan_response_accepts_large_candidate_and_file_reports(self):
        v=validator('engineering-api','planResponse')
        file=dict(fileId='file-1',channelId='channel-1',sheets=[],headers=[],mapping={},sampleRows=[],rowCount=10000)
        body=dict(schemaVersion='1',projectId='p',revisionId='r',revisionRowVersion='1',setupRowVersion='1',planSha256='a'*64,templateVersion='auxiliary-monitor.v1',ready=True,issueCount=0,issuesTruncated=False,issues=[],warnings=[],files=[file],candidates=[{}]*200000,channels=[],channelCount=0,pointCount=200000,equipmentCount=0,screenCount=0,drawingCount=0,activeRevisionChanged=False,siteConnected=False,planCreatedAtUtc='2026-11-11T00:00:00.000Z',planToken='b'*64)
        v.validate(body)
        body['candidates'].append({});self.assertFalse(v.is_valid(body))
        body['candidates']=[];body['files'][0]['rowCount']=11001;self.assertFalse(v.is_valid(body))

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
