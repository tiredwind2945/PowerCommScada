"""Offline control v2 shape and capacity contract tests; no device execution."""
import json
from copy import deepcopy
from pathlib import Path
from jsonschema import Draft202012Validator, RefResolver
root=Path(__file__).resolve().parents[2]/'contracts/control'
store={f'https://powercomm.local/contracts/control/{p.parent.name}/{p.name}':json.loads(p.read_text()) for p in root.glob('v*/*.schema.json')}
schema=store['https://powercomm.local/contracts/control/v2/target-set.schema.json']
Draft202012Validator.check_schema(schema)
validator=Draft202012Validator(schema,resolver=RefResolver.from_schema(schema,store=store))
target=dict(targetId='setpoint',equipmentId='air',nodeId='node',pointId='running',targetBindingId='running-input',action='setpoint',parameterType='decimal',minimum='16',maximum='30',approvalRequired=True,configRevision='r',sourceGeneration='1',enabled=True,executionMode='protocol',operation=dict(name='设定温度',unit='℃',step='0.5',choices=[],maximumAgeMillis=0),protocolControl=dict(schemaVersion=2,kind='iec104Typed',channelId='channel',commonAddress=1,ioa=500,selectBeforeExecute=True,typeId=50,valueSource='parameter',value='',scale='1',offset='0'),feedback=dict(pointId='setpoint-feedback',bindingId='setpoint-input',sourceGeneration='1',timeoutMillis=5000,predicate=dict(kind='range',value='',minimum='0.1',maximum='0.1'),expectedSource='parameter'))
base=dict(schemaVersion=2,projectId='p',revisionId='r',rowVersion='1',revisionRowVersion='1',targets=[target])
validator.validate(base)
for patch in [dict(schemaVersion=1),dict(approved=True),dict(targets=[{**target,'approved':True}]),dict(targets=[{k:v for k,v in target.items() if k!='feedback'}]),dict(targets=[{**target,'parameterType':'none'}]),dict(targets=[{**target,'protocolControl':{**target['protocolControl'],'selectBeforeExecute':False}}]),dict(targets=[{**target,'feedback':{**target['feedback'],'expectedSource':'fixed'}}])]:
 assert not validator.is_valid({**base,**patch}),patch
mode=deepcopy(target);mode.update(action='mode',parameterType='enum',minimum='',maximum='');mode['operation'].update(step='',choices=[dict(code='cool',label='制冷',wireValue='1'),dict(code='heat',label='制热',wireValue='2')]);mode['protocolControl'].update(typeId=49,valueSource='choice');mode['feedback']['predicate']=dict(kind='enum',value='',minimum='',maximum='')
validator.validate({**base,'targets':[mode]})
scene=dict(sceneId='scene',name='跨节点场景',enabled=True,durationSeconds=900,steps=[dict(targetId='setpoint',parameter=dict(type='decimal',value='22.5'))]*16)
validator.validate({**base,'scenes':[scene]})
assert not validator.is_valid({**base,'scenes':[{**scene,'steps':scene['steps']*2}]})
assert not validator.is_valid({**base,'scenes':[{**scene,'durationSeconds':901}]})
assert not validator.is_valid({**base,'scenes':[scene]*101})
assert not validator.is_valid({**base,'targets':[target]*10001})
print('control v2 schemas: strict fields, no v1 downgrade, independent feedback, enum, scene and target bounds passed')

for name in ['configuration-patch','configuration-receipt','target-page']:
 Draft202012Validator.check_schema(store[f'https://powercomm.local/contracts/control/v2/{name}.schema.json'])
patch_schema=store['https://powercomm.local/contracts/control/v2/configuration-patch.schema.json']
patch_validator=Draft202012Validator(patch_schema,resolver=RefResolver.from_schema(patch_schema,store=store))
patch=dict(schemaVersion=2,projectId='p',revisionId='r',operationId='op',expectedRowVersion='0',expectedRevisionRowVersion='1',upsertTargets=[target],removeTargetIds=[],upsertScenes=[scene],removeSceneIds=[])
patch_validator.validate(patch)
assert not patch_validator.is_valid({**patch,'expectedRowVersion':0})
assert not patch_validator.is_valid({**patch,'approved':True})
assert not patch_validator.is_valid({**patch,'removeTargetIds':['a','a']})
print('control v2 partial configuration and compact receipt schemas passed')

draft=deepcopy(target);draft.update(enabled=False,nodeId='',pointId='',targetBindingId='',sourceGeneration='');draft.pop('protocolControl');draft.pop('feedback')
validator.validate({**base,'targets':[draft]})
assert not validator.is_valid({**base,'targets':[{**draft,'enabled':True}]})
assert not validator.is_valid({**base,'targets':[{**draft,'pointId':'half-bound'}]})
print('control v2 disabled unbound presets stay non-executable')

command_schema=store['https://powercomm.local/contracts/control/v2/command.schema.json']
Draft202012Validator.check_schema(command_schema)
command_validator=Draft202012Validator(command_schema,resolver=RefResolver.from_schema(command_schema,store=store))
actor=dict(actorId='u',sessionId='11111111-1111-4111-8111-111111111111',authzVersion='1')
command=dict(schemaVersion=2,projectId='p',commandId='c',idempotencyKey='c',target=target,parameter=dict(type='decimal',value='22.5'),actor=actor,approver=dict(actorId='',sessionId='',authzVersion='0'),deadline='2026-11-20T00:00:30.000Z',requestSha256='a'*64,createdAt='2026-11-20T00:00:00.000Z',updatedAt='2026-11-20T00:00:00.000Z',approvedAt='',executionGeneration='0',rowVersion='1',status='awaiting_approval',reasonCode='',archived=False,wireValue=dict(typeId=50,engineeringValue='22.5',protocolValue='22.5',encodedHex='0000b441'))
command_validator.validate(command)
assert not command_validator.is_valid({k:v for k,v in command.items() if k!='wireValue'})
assert not command_validator.is_valid({**command,'approved':True})
assert not command_validator.is_valid({**command,'wireValue':{**command['wireValue'],'encodedHex':'ABCD'}})
assert not command_validator.is_valid({**command,'wireValue':{**command['wireValue'],'encodedHex':'0000b441\n'}})
assert not command_validator.is_valid({**command,'wireValue':{**command['wireValue'],'encodedHex':'01'}})
assert not command_validator.is_valid({**command,'schemaVersion':1})
package_schema=json.loads((root.parent/'package/v3/control-command.schema.json').read_text())
Draft202012Validator.check_schema(package_schema)
package_validator=Draft202012Validator(package_schema,resolver=RefResolver.from_schema(package_schema,store=store))
package_validator.validate(dict(recordType='controlCommand',schemaVersion=1,contentSha256='a'*64,record=command))
print('control v2 command wire shape and version isolation passed')
