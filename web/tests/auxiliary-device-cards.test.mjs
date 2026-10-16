import test from 'node:test';
import assert from 'node:assert/strict';
import {cardDefinitions,configureCardType} from '../features/auxiliary/device-cards/definitions.mjs';
import {projectDeviceCard} from '../features/auxiliary/device-cards/projection.mjs';
import {moduleFor} from '../features/auxiliary/model.mjs';
import {renderDeviceCard} from '../prototypes/aux-device-cards-review/card-renderer.mjs';
import {motionFor} from '../prototypes/aux-device-cards-review/device-visuals.mjs';
function fixture(id,values={}){
 const type=cardDefinitions.find(t=>t.id===id),device={category:type.category,name:'任意改名设备',attributeDefinitions:[],attributeValues:[]};
 const rows=type.roles.filter(r=>r.required||Object.hasOwn(values,r.id)).map(r=>({slotId:'slot-'+r.id,pointId:'point-'+r.id,label:r.name,unit:r.units[0],allowedPointTypes:[r.type==='analog'?'analog':'single_point'],current:true,value:String(values[r.id]??(r.type==='analog'?24:false)),typedValue:{kind:r.type==='analog'?'float64':'singlePoint',value:values[r.id]??(r.type==='analog'?24:false)}}));
 return {type,device,rows,project:()=>projectDeviceCard(device,rows,[],{location:'实际区域'})};
}
test('all registered types use explicit category/role bindings and survive rewritten local identities',()=>{
 for(const definition of cardDefinitions){const f=fixture(definition.id),before=f.project();assert.equal(before.type.id,definition.id);assert.equal(moduleFor(f.device),definition.module);assert.equal(before.sample.unknown,false);for(const row of f.rows){row.slotId='cloned-'+row.slotId;row.pointId='cloned-'+row.pointId;}assert.equal(f.project().type.id,definition.id);assert.equal(f.project().sample.unknown,false);}
 const f=fixture('fan');f.device.category='environment';assert.equal(f.project().type.id,'generic');
});
test('stopped feedback stays healthy and motion respects current typed values',()=>{
 const f=fixture('fan',{running:false,fault:false});let model=f.project();assert.equal(model.sample.tone,'normal');assert.equal(motionFor(model.type,model.sample),'idle');
 f.rows.find(r=>r.label==='运行反馈').typedValue.value=true;model=f.project();assert.equal(motionFor(model.type,model.sample),'active');
 f.rows.find(r=>r.label==='设备故障').typedValue.value=true;model=f.project();assert.equal(model.sample.tone,'danger');assert.equal(motionFor(model.type,model.sample),'fault');
 f.rows.find(r=>r.label==='运行反馈').current=false;model=f.project();assert.equal(model.sample.tone,'unknown');assert.equal(motionFor(model.type,model.sample),'unknown');
});
test('missing, ambiguous and incompatible roles never borrow another reading or infer booleans',()=>{
 for(const mutate of [f=>f.rows.pop(),f=>f.rows.push({...f.rows[0],pointId:'other'}),f=>f.rows[0].unit='V',f=>f.rows[0].typedValue={kind:'text',value:'true'}]){const f=fixture('air');mutate(f);assert.equal(f.project().sample.unknown,true);}
 const f=fixture('air',{running:true});assert.match(renderDeviceCard(f.project().type,f.project().sample),/室温未绑定/);assert.doesNotMatch(renderDeviceCard(f.project().type,f.project().sample),/1000ppm|32℃/);
});
test('optional stale values stay unknown; raw precision, thresholds and quality are retained',()=>{
 const f=fixture('ups',{outputVoltage:220,load:36,batteryVoltage:216});f.rows.find(r=>r.label==='电池电压').current=false;const m=f.project();assert.equal(m.sample.unknown,false);assert.equal(m.sample.values.batteryVoltage,null);assert.match(renderDeviceCard(m.type,m.sample),/电池<b>—/);
 const q=fixture('pd');q.rows[0].typedValue={kind:'uint64',value:'18446744073709551615'};q.rows[0].value='18446744073709551615';const exact=q.project();assert.match(renderDeviceCard(exact.type,exact.sample),/18446744073709551615/);assert.deepEqual(exact.sample.thresholds,{});
});
test('preview is unknown, range has no default, and selecting a type preserves existing point identity',()=>{
 const f=fixture('level');assert.equal(f.project().type.range,undefined);assert.match(renderDeviceCard(f.project().type,f.project().sample),/量程未配置/);assert.equal(projectDeviceCard(f.device,f.rows,[],{preview:true}).sample.unknown,true);
 const source={slots:[{slotId:'existing',name:'原有自定义槽'}],pointBindings:[{slotId:'existing',pointId:'stable'}],category:'environment'};const copy=configureCardType(source,'fan',()=> 'new-'+Math.random());assert.deepEqual(copy.pointBindings,source.pointBindings);assert.equal(copy.slots[0],source.slots[0]);assert.equal(copy.category,'aux.fan.v1');
});
