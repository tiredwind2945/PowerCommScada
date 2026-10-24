import test from 'node:test';
import assert from 'node:assert/strict';
import {cardDefinitions,configureCardType,cardDefinitionForCategory} from '../features/auxiliary/device-cards/definitions.mjs';
import {templateDeviceErrors,cardTemplateDefinition,cardTemplateCatalog} from '../features/auxiliary/device-cards/template-model.mjs';
import {templateChoices,defaultTemplateMappings,previewTemplateMigration,applyTemplateMigration} from '../features/auxiliary/device-cards/template-migration.mjs';
import {projectDeviceCard} from '../features/auxiliary/device-cards/projection.mjs';
import {cardBindingReport} from '../features/auxiliary/device-cards/configuration.mjs';
import {slotAlarmRecommendations} from '../features/alarms/recommendations.mjs';
import {createDirectory,createStation,createEquipment,validateDirectory} from '../features/equipment/model.mjs';

function fixture(type='fan'){
  const station=createStation(),directory=createDirectory('project');directory.stations=[station];
  let sequence=0;
  const device=configureCardType(createEquipment(station.stationId),type,()=>`slot-${++sequence}`);
  device.pointBindings=device.slots.map((s,i)=>({bindingId:`binding-${i}`,slotId:s.slotId,pointId:`point-${i}`}));
  device.attributeDefinitions=[{attributeId:'serial',name:'原整数',type:'int64',unit:'',required:false}];
  device.attributeValues=[{attributeId:'serial',value:'9007199254740993'}];directory.equipment=[device];
  return {device,directory};
}
const preview=(device,version=1,scope='scope')=>{const target=cardTemplateDefinition(device.cardTemplate?.templateId||cardDefinitionForCategory(device.category).id,version);return previewTemplateMigration(device,target.id,version,defaultTemplateMappings(device,target),scope);};

test('all fifteen frozen v1 types can be pinned then upgraded with exact original IDs, bindings and attributes',()=>{
  assert.equal(cardDefinitions.length,15);assert.equal(cardTemplateCatalog.length,30);
  for(const t of cardDefinitions){
    const {device,directory}=fixture(t.id),before=structuredClone(device);
    const pinned=applyTemplateMigration(preview(device),device,'scope');
    assert.equal(pinned.cardTemplate.version,1);assert.equal(templateDeviceErrors(pinned).length,0);
    const upgrade=preview(pinned,2),next=applyTemplateMigration(upgrade,pinned,'scope');directory.equipment=[next];
    assert.deepEqual(validateDirectory(directory),[]);assert.equal(next.cardTemplate.version,2);
    assert.deepEqual(next.pointBindings,before.pointBindings);assert.deepEqual(next.attributeValues,before.attributeValues);assert.deepEqual(next.slots,before.slots);
    assert.deepEqual(next.cardTemplate.roles,pinned.cardTemplate.roles);assert.equal(next.configurationStatus,'pending');
    assert.deepEqual(device,before);assert.equal(templateChoices(next).filter(t=>t.version>next.cardTemplate.version).length,0);
    assert.throws(()=>preview(next,1),/目标模板/);assert.throws(()=>configureCardType(next,'pump'),/解除原模板/);
  }
});
test('upgrades add only explicitly selected optional slots and never bind a logical point',()=>{
  const {device}=fixture(),pinned=applyTemplateMigration(preview(device),device,'scope'),target=cardTemplateDefinition('fan',2);
  const mappings=defaultTemplateMappings(pinned,target);mappings.remote={slotId:'__new',activeValue:'false'};
  const plan=previewTemplateMigration(pinned,'fan',2,mappings,'scope',()=> 'new-remote');
  assert.equal(plan.candidate.slots.at(-1).slotId,'new-remote');assert.equal(plan.changes.find(r=>r.id==='remote').pointId,'');
  assert.deepEqual(plan.candidate.pointBindings,device.pointBindings);assert.equal(plan.candidate.cardTemplate.roles.at(-1).activeValue,false);
  mappings.remote.activeValue='';assert.throws(()=>previewTemplateMigration(pinned,'fan',2,mappings,'scope'),/有效极性/);
});
test('upgrade cannot drop or rebind an existing role, change polarity, or silently coerce an incompatible slot',()=>{
  const {device}=fixture(),pinned=applyTemplateMigration(preview(device),device,'scope'),target=cardTemplateDefinition('fan',2);
  for(const change of [{slotId:'__omit'},{slotId:'__new',activeValue:'true'},{activeValue:'false'}]){
    const m=defaultTemplateMappings(pinned,target);Object.assign(m.auto,change);
    assert.throws(()=>previewTemplateMigration(pinned,'fan',2,m,'scope'),/保留/);
  }
  const bad=structuredClone(pinned);bad.slots[0].unit='V';assert.throws(()=>preview(bad,2),/保留/);
});
test('stale device content or actor authorization scope invalidates fixed migration preview',()=>{
  const {device}=fixture(),plan=preview(device),before=structuredClone(device);
  assert.throws(()=>applyTemplateMigration(plan,device,'revoked-epoch'),/已变化/);
  for(const changed of [{...device,name:'改名'},{...device,pointBindings:[]},{...device,cardTemplate:{version:3}}])assert.throws(()=>applyTemplateMigration(plan,changed,'scope'),/已变化/);
  const applied=applyTemplateMigration(plan,device,'scope');applied.pointBindings[0].pointId='changed';assert.deepEqual(device,before);
});
test('explicit slots and false active polarity survive renamed labels in cards, role checks and alarm coverage',()=>{
  const {device}=fixture(),target=cardTemplateDefinition('fan',2),m=defaultTemplateMappings(device,target);
  m.fault.activeValue='false';const next=previewTemplateMigration(device,'fan',2,m,'scope').candidate;
  next.slots.forEach(s=>{s.name='人工改名';});assert.deepEqual(templateDeviceErrors(next),[]);
  const rows=next.slots.map(s=>({slotId:s.slotId,label:s.name,pointId:next.pointBindings.find(b=>b.slotId===s.slotId).pointId,allowedPointTypes:s.allowedPointTypes,unit:s.unit,current:true,value:'false',typedValue:{kind:'singlePoint',value:false}}));
  let card=projectDeviceCard(next,rows);assert.equal(card.sample.values.fault,true);assert.equal(card.sample.tone,'danger');assert.equal(card.type.roles.find(r=>r.id==='fault').exactText,'false');
  rows.find(r=>r.slotId===next.cardTemplate.roles.find(r=>r.roleId==='fault').slotId).typedValue.value=true;
  card=projectDeviceCard(next,rows);assert.equal(card.sample.values.fault,false);assert.equal(card.sample.tone,'normal');
  const points=rows.map(r=>({id:r.pointId,type:'single_point',unit:'',name:'raw'}));assert.equal(cardBindingReport(next,points,{complete:true}).filter(r=>r.required&&r.issue).length,0);
  const faultSlot=next.slots.find(s=>s.slotId===next.cardTemplate.roles.find(r=>r.roleId==='fault').slotId);
  const report=slotAlarmRecommendations(next,faultSlot,[{enabled:true,rule:{kind:'booleanEquals',booleanValue:true}}]);
  assert.equal(report.items[0].status,'polarityMismatch');assert.equal(report.items[0].expectedBoolean,false);
  rows[0].current=false;assert.equal(projectDeviceCard(next,rows).sample.unknown,true);
});
test('server-equivalent validation rejects forged versions, role IDs, dangling mappings, type or polarity and ready gaps',()=>{
  const {device,directory}=fixture(),next=preview(device,2).candidate;directory.equipment=[next];
  assert.deepEqual(validateDirectory(directory),[]);
  for(const mutate of [e=>e.cardTemplate.version=3,e=>e.cardTemplate.roles[0].roleId='unknown',e=>e.cardTemplate.roles[0].slotId='missing',e=>delete e.cardTemplate.roles[0].activeValue,e=>e.cardTemplate.roles[0].activeValue='false',e=>e.cardTemplate.roles.push({...e.cardTemplate.roles[0]}),e=>e.slots[0].allowedPointTypes.push('text'),e=>delete e.cardTemplate,e=>e.cardTemplate.extra=true,e=>{e.configurationStatus='ready';e.cardTemplate.roles=[];}]){
    const invalid=structuredClone(next);mutate(invalid);assert.ok(validateDirectory({...directory,equipment:[invalid]}).length);
  }
});
test('manual adoption never guesses arbitrary names or accepts duplicate role slots or capacity overflow',()=>{
  const {device}=fixture();device.category='environment';const target=cardTemplateDefinition('fan',2),m=defaultTemplateMappings(device,target);
  assert.equal(m.running.slotId,'__new');assert.throws(()=>previewTemplateMigration(device,'fan',2,m,'scope'),/有效极性/);
  m.running={slotId:device.slots[0].slotId,activeValue:'false'};m.fault={slotId:device.slots[0].slotId,activeValue:'true'};
  assert.throws(()=>previewTemplateMigration(device,'fan',2,m,'scope'),/被其他角色/);
  const crowded=fixture().device;while(crowded.slots.length<128)crowded.slots.push({...crowded.slots[0],slotId:`extra-${crowded.slots.length}`,name:'自定义扩展槽'});
  const many=defaultTemplateMappings(crowded,target);many.remote={slotId:'__new',activeValue:'true'};assert.throws(()=>previewTemplateMigration(crowded,'fan',2,many,'scope'),/超过128/);
});
