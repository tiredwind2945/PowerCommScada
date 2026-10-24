import test from 'node:test';
import assert from 'node:assert/strict';
import {professionalFixture} from './fixtures/professional-monitoring.mjs';
import {professionalOverview,professionalProfiles,emptyProfessionalFilters,professionalRoleKey,professionalPointIds} from '../features/auxiliary/professional-overview.mjs';
import {renderProfessionalOverview} from '../features/auxiliary/professional-overview-render.mjs';
import {auxiliaryPointBudget} from '../features/auxiliary/point-budget.mjs';
const build=(fixture,filters={},options={})=>professionalOverview(fixture.snapshot().devices,{stationId:'s',filters:{...emptyProfessionalFilters(),...filters},...options});
const key=professionalRoleKey;
test('seven real projected profiles keep security out and retain ordinary equipment',()=>{
  const f=professionalFixture(),model=build(f);
  assert.equal(professionalProfiles.length,7);assert.equal(model.scope.length,8);assert.equal(model.other,1);
  assert.equal(model.summaries.length,31);assert.equal(model.summaries.reduce((sum,role)=>sum+role.counts.current,0),19);
  assert.equal(model.summaries.reduce((sum,role)=>sum+role.counts.on+role.counts.off,0),10);
  assert.equal(model.summaries.reduce((sum,role)=>sum+role.counts.unconfigured,0),2);
  assert.deepEqual(build(f,{profile:'other'}).matches.map(device=>device.id),['other']);
});
test('station and category scopes are structural and never inferred from names',()=>{
  const f=professionalFixture();f.directory.equipment[2].stationId='elsewhere';
  assert.equal(build(f).scope.length,7);
  assert.deepEqual(build(f,{}, {category:'power'}).scope.map(device=>device.specialized.profileId).sort(),['acPower','dcPower','ups']);
  assert.deepEqual(build(f,{profile:'transformer'},{category:'power'}).matches,[]);
  f.directory.equipment.at(-1).name='变压器 GIS UPS';assert.deepEqual(build(f,{profile:'other'}).matches.map(device=>device.id),['other']);
});
test('same fault or voltage role names remain separated by profile identity',()=>{
  const f=professionalFixture(),model=build(f);
  assert.equal(model.summaries.filter(role=>role.roleId==='fault').length,7);
  assert.deepEqual(build(f,{role:key('transformer','fault'),signalState:'off'}).matches.map(device=>device.id),['transformer']);
  assert.deepEqual(build(f,{role:key('dcPower','voltage'),signalState:'current'}).matches.map(device=>device.id),['dcPower']);
});
test('false-effective polarity remains independent from raw Boolean and abnormal inference',()=>{
  const f=professionalFixture(),reading=f.readings['["n","dcPower.acLoss"]'];
  assert.equal(reading.state.point.value.value,true);
  assert.equal(build(f).summaries.find(role=>role.id===key('dcPower','acLoss')).counts.off,1);
  reading.state.point.value.value=false;
  const model=build(f,{role:key('dcPower','acLoss'),signalState:'on'});
  assert.deepEqual(model.matches.map(device=>device.id),['dcPower']);assert.equal(f.snapshot().alarms.length,0);
});
test('optional counters are explicitly unconfigured, not zero or unknown',()=>{
  const f=professionalFixture();
  for(const [profile,role] of [['arrester','dischargeCount'],['breaker','operationCount']]){
    const model=build(f,{role:key(profile,role),signalState:'unconfigured'});
    assert.deepEqual(model.matches.map(device=>device.id),[profile]);
    assert.equal(model.summaries.find(row=>row.id===key(profile,role)).counts.current,0);
  }
});
test('bad, stale, absent, unauthorized and preview readings cannot qualify as current',()=>{
  for(const mutate of [f=>f.readings['["n","transformer.oilTemperature"]'].state.point.quality.validity='bad',f=>f.readings['["n","transformer.oilTemperature"]'].state.availability='stale',f=>delete f.readings['["n","transformer.oilTemperature"]'],f=>f.points.find(point=>point.pointId==='transformer.oilTemperature').canReadRealtime=false]){
    const f=professionalFixture();mutate(f);
    assert.deepEqual(build(f,{role:key('transformer','oilTemperature'),signalState:'unknown'}).matches.map(device=>device.id),['transformer']);
    assert.deepEqual(build(f,{role:key('transformer','oilTemperature'),signalState:'current'}).matches,[]);
  }
  const f=professionalFixture(),model=build(f,{}, {preview:true});
  assert.equal(model.summaries.reduce((sum,role)=>sum+role.counts.unknown,0),29);
  assert.ok(model.summaries.every(role=>role.counts.current+role.counts.on+role.counts.off===0));
});
test('state changes remove and restore matches without dropping subscription inputs, including collapsed panel',()=>{
  const f=professionalFixture(),filters={profile:'transformer',role:key('transformer','fault'),signalState:'off'};
  const before=build(f,filters),ids=professionalPointIds(before,{filters});assert.equal(ids.length,5);
  f.readings['["n","transformer.fault"]'].state.point.value.value=true;
  const hidden=build(f,filters);assert.deepEqual(hidden.matches,[]);assert.deepEqual(professionalPointIds(hidden,{filters}),ids);
  f.readings['["n","transformer.fault"]'].state.point.value.value=false;assert.equal(build(f,filters).matches.length,1);
  assert.deepEqual(professionalPointIds(before),[]);
});
test('unknown or removed selection and incompatible signal states fail closed',()=>{
  const f=professionalFixture();
  for(const filters of [{profile:'invented'},{role:'fault'},{role:key('transformer','fault'),signalState:'current'},{role:key('transformer','oilTemperature'),signalState:'on'}]){const model=build(f,filters);assert.equal(model.valid,false);assert.deepEqual(model.scope,[]);assert.deepEqual(model.matches,[]);assert.deepEqual(professionalPointIds(model,{open:true}),[]);}
  f.directory.equipment=f.directory.equipment.filter(device=>device.equipmentId!=='transformer');
  assert.equal(build(f,{role:key('transformer','fault'),signalState:'off'}).valid,false);
});
test('summary exposes the full set to the existing budget guard without silent truncation',()=>{
  const f=professionalFixture(),d=f.snapshot().devices.find(device=>device.id==='transformer');
  const devices=Array.from({length:auxiliaryPointBudget+1},(_,index)=>({...d,id:'d'+index,specialized:{...d.specialized,roles:[{id:'fault',isBoolean:true,configured:true,current:true,active:false,pointId:'point-'+index}]}}));
  const model=professionalOverview(devices,{stationId:'s'});assert.equal(professionalPointIds(model,{open:true}).length,auxiliaryPointBudget+1);
});
test('render preserves semantic labels, escapes role identity and reports stale selection while collapsed',()=>{
  const f=professionalFixture(),model=build(f),filters=emptyProfessionalFilters();
  const html=renderProfessionalOverview(model,{filters,open:true});
  assert.match(html,/专业监视角色汇总/);assert.match(html,/交流供电/);assert.match(html,/量测有效仅表示数据可用/);assert.match(html,/放电计数/);assert.doesNotMatch(html,/data-action="control/);
  const unsafe={...model,summaries:[{...model.summaries[0],id:'"><img>',label:'<script>x</script>'}]};
  const escaped=renderProfessionalOverview(unsafe,{filters,open:true});assert.match(escaped,/&lt;script&gt;/);assert.doesNotMatch(escaped,/<img>|<script>/);
  assert.match(renderProfessionalOverview(build(f,{profile:'missing'}),{filters:{...filters,profile:'missing'}}),/保持空范围/);
});
