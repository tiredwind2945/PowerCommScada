import test from 'node:test';
import assert from 'node:assert/strict';
import {cardDefinitions,configureCardType} from '../features/auxiliary/device-cards/definitions.mjs';
import {projectDeviceCard} from '../features/auxiliary/device-cards/projection.mjs';
import {moduleFor} from '../features/auxiliary/model.mjs';
import {renderDeviceCard} from '../features/auxiliary/device-cards/card-renderer.mjs';
import {motionFor} from '../features/auxiliary/device-cards/device-visuals.mjs';
import {equipmentCardVisual} from '../features/auxiliary/device-cards/visuals.mjs';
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
test('imported generic cards prefer actual measurements to communication bits and keep display precision separate from source values',()=>{
 const device={category:'environment',name:'温湿度1#110kV室'};
 const row=(label,kind,value,types,unit='')=>({pointId:label,label,allowedPointTypes:types,unit,current:true,value:String(value),typedValue:{kind,value}});
 const rows=[row(device.name+'#通信状态','singlePoint',false,['single_point']),row(device.name+'#温度','float64',27.55896759033203,['analog']),row(device.name+'#湿度','float64',55.123456,['analog'])];
 const card=projectDeviceCard(device,rows),html=renderDeviceCard(card.type,card.sample);
 assert.equal(card.type.id,'generic');assert.equal(card.type.roles[0].name,'温度');assert.equal(card.sample.values.primary,27.55896759033203);assert.match(html,/>27\.56</);assert.match(html,/>55\.12</);assert.doesNotMatch(html,/>false</);assert.match(html,/27\.55896759033203/);
 const bit=projectDeviceCard({category:'security',name:'红外'},[row('红外_状态','singlePoint',false,['single_point','double_point','enumeration'])]);
 assert.match(renderDeviceCard(bit.type,bit.sample),/未置位/);assert.doesNotMatch(renderDeviceCard(bit.type,bit.sample),/>false<|已关闭|正常运行/);
 const exact=projectDeviceCard({category:'general',name:'计数'},[row('计数','uint64','18446744073709551615',['analog'])]);assert.match(renderDeviceCard(exact.type,exact.sample),/18446744073709551615/);
 const partial=projectDeviceCard(device,rows.map((r,i)=>i===2?{...r,current:false}:r));assert.equal(partial.sample.unknown,true);assert.doesNotMatch(renderDeviceCard(partial.type,partial.sample),/>27\.56</);
});
test('imported named equipment has distinct static illustrations without changing card roles or source meanings',()=>{
 const examples=[['environment','空调','air'],['environment','空调控制器2#110kV主控室西北2','air'],['environment','SF6_110kVGIS室#SF6监测1','sf6'],['environment','温湿度1#泵房','sensor'],['environment','泵房风机','fan'],['environment','220kV一次电缆入户出东水浸','water'],['environment','微气象','weather'],['fire','海湾消防主机##控制室烟感#3','smoke'],['fire','海湾消防主机##控制室手报','manual'],['fire','海湾消防主机##控制室声光#4','sounder'],['fire','海湾消防主机##蓄电池室防爆感温#2','heat'],['fire','海湾消防主机#通信状态','firePanel'],['security','电子围栏东防区','fence'],['security','35kV开关室西红外双鉴','infrared'],['security','东门禁控制器下','door'],['lighting','灯控1#站用变','light'],['water','水位传感器#','level']];
 for(const [category,name,visual] of examples){
  const device={category,name},row={pointId:'stable-point',label:name+'通信状态',unit:'',allowedPointTypes:['single_point'],current:true,value:'false',typedValue:{kind:'singlePoint',value:false}},before=structuredClone({device,row});
  const card=projectDeviceCard(device,[row]),html=renderDeviceCard(card.type,card.sample,{asset:name=>name});
  assert.equal(card.type.id,'generic');assert.equal(card.type.visual.id,visual,name);assert.equal(motionFor(card.type,card.sample),'static');
  assert.match(html,new RegExp(`data-visual="${visual}"`));assert.match(html,/data-motion="static"/);assert.match(html,/未置位/);assert.doesNotMatch(html,/运行中|已开启|旁路投入/);
  assert.deepEqual(card.pointIds,['stable-point']);assert.deepEqual({device,row},before);
 }
});
test('ambiguous names retain module icons and explicit engineering categories take precedence over decorative names',()=>{
 assert.deepEqual(equipmentCardVisual({category:'environment',name:'空调温湿度传感器'}),{id:'generic',icon:'environment',label:'模块通用图示',source:'module'});
 assert.equal(equipmentCardVisual({category:'fire',name:'未识别装置'}).icon,'fire');
 assert.equal(equipmentCardVisual({category:'unrecognized',name:'设备123'}).icon,'devices');
 const known=fixture('fan',{running:true,fault:false});known.device.name='改名为SF6监测';const card=known.project();
 assert.equal(card.type.id,'fan');assert.equal(card.type.visual,undefined);assert.equal(motionFor(card.type,card.sample),'active');
 const unknown=projectDeviceCard({category:'environment',name:'空调'},[],[],{preview:true});assert.equal(motionFor(unknown.type,unknown.sample),'unknown');assert.equal(unknown.sample.unknown,true);
});
test('legacy adapter and sensor names normalize presentation without mistaking infrared AC control for intrusion',()=>{
 const examples=[['空调适配器1#主控室','air'],['传统空调+红外适配器','air'],['红外空调适配器','air'],['空 调 控 制 器１＃主控室＃＃温度','air'],['空调红外遥控器','air'],['温／湿度变送器','sensor'],['SF ６监测仪','sf6'],['感烟探测器','smoke'],['手动火灾报警按钮','manual'],['换气扇控制器','fan'],['漏水检测器','water']];
 for(const [name,id] of examples)assert.equal(equipmentCardVisual({category:'environment',name}).id,id,name);
 for(const name of ['红外双鉴与空调适配器','空调与风机控制器'])assert.equal(equipmentCardVisual({category:'environment',name}).id,'generic',name);
 for(const name of ['适配器','控制模块','AC适配器'])assert.equal(equipmentCardVisual({category:'environment',name}).id,'generic',name);
});
test('only consistent bound point names supplement a generic equipment label, with no guessed signal semantics',()=>{
 const device={category:'environment',name:'通用测控装置1'},row={pointId:'stable-point',label:'实际槽',pointName:'空调适配器1#通信状态',unit:'',allowedPointTypes:['single_point'],current:true,value:'false',typedValue:{kind:'singlePoint',value:false}};
 const input=structuredClone({device,row}),card=projectDeviceCard(device,[row]),html=renderDeviceCard(card.type,card.sample);
 assert.deepEqual(card.type.visual,{id:'air',label:'空调',source:'pointName'});assert.match(html,/按绑定点位名称/);assert.match(html,/未置位/);assert.match(html,/data-motion="static"/);assert.equal(card.type.id,'generic');assert.deepEqual(card.pointIds,['stable-point']);assert.deepEqual({device,row},input);
 const second={...row,pointId:'temperature',pointName:'空调控制器1#温度'};
 assert.equal(equipmentCardVisual(device,[row,second]).id,'air');
 assert.equal(equipmentCardVisual(device,[{...row,pointName:'',label:'空调适配器1#状态'}]).id,'air');
 assert.equal(equipmentCardVisual(device,[{...row,pointId:''}]).id,'generic');
 assert.equal(equipmentCardVisual(device,[row,{...second,pointName:'风机1#状态'}]).id,'generic');
 assert.equal(equipmentCardVisual(device,[row,{...second,pointName:'空调与风机共用状态'}]).id,'generic');
 assert.equal(equipmentCardVisual({category:'environment',name:'空调适配器'},[{...row,pointName:'温湿度传感器#温度'}]).id,'air');
 assert.equal(equipmentCardVisual({category:'environment',name:'空调与风机'},[row]).id,'generic');
});

test('density card shows density pressure and temperature with distinct fault and unknown states',()=>{
 const f=fixture('gasDensity',{density:'38.123456789012345678',pressure:0.52,temperature:26.5,communicationFault:false,fault:false});
 f.rows.find(r=>r.label==='密度').unit='单位：g/l';f.rows.find(r=>r.label==='压力').unit='单位：Mpa';f.rows.find(r=>r.label==='温度').unit='单位：℃';
 let card=f.project(),html=renderDeviceCard(card.type,card.sample);
 assert.equal(card.sample.unknown,false);assert.equal(card.sample.values.density,'38.123456789012345678');assert.equal(card.type.module,'monitoring');assert.equal(motionFor(card.type,card.sample),'static');
 assert.match(html,/38\.123456789012345678/);assert.match(html,/g\/L/);assert.match(html,/MPa/);assert.match(html,/26\.5℃/);assert.doesNotMatch(html,/ppm|氧气/);
 f.rows.find(r=>r.label==='通信异常').typedValue.value=true;card=f.project();assert.equal(card.sample.status,'通信异常');assert.equal(card.sample.tone,'danger');
 f.rows.find(r=>r.label==='通信异常').current=false;assert.equal(f.project().sample.unknown,true);
 f.rows.find(r=>r.label==='通信异常').current=true;f.rows.find(r=>r.label==='通信异常').typedValue.value=false;f.rows.find(r=>r.label==='设备故障').typedValue.value=true;assert.equal(f.project().sample.status,'设备故障');
 f.rows.find(r=>r.label==='设备故障').typedValue.value=false;f.rows.find(r=>r.label==='压力').current=false;card=f.project();assert.equal(card.sample.unknown,false);assert.equal(card.sample.values.pressure,null);
 f.rows.find(r=>r.label==='密度').current=false;card=f.project();assert.equal(card.sample.unknown,true);assert.doesNotMatch(renderDeviceCard(card.type,card.sample),/>38\.123/);
 assert.equal(projectDeviceCard(f.device,f.rows,[],{preview:true}).sample.status,'草稿预览');
});

test('density list and map summaries retain density as primary when its source is unavailable',async()=>{
 const {v2Snapshot}=await import('../features/auxiliary/v2/project-snapshot.mjs');
 const {locationDevicePresentation}=await import('../features/auxiliary/location-presentation.mjs');
 const f=fixture('gasDensity',{density:38.2,pressure:0.52,temperature:26.5,communicationFault:false,fault:false});
 const device=()=>({id:'density',name:'SF6密度继电器远传_备1',code:'GD1',type:'gasDensity',room:'开关室',sourceTime:'2026-11-27T04:00:00.000Z',status:f.project().sample.unknown?'offline':'normal',card:f.project()});
 let current=v2Snapshot({devices:[device()]}).devices[0];assert.equal(current.value,38.2);assert.equal(current.unit,'g/L');
 const map=locationDevicePresentation(device());assert.equal(map.icon,'chart');assert.deepEqual(map.readings.map(r=>[r.label,r.unit]),[['密度','g/L'],['压力','MPa']]);
 f.rows.find(r=>r.label==='密度').current=false;current=v2Snapshot({devices:[device()]}).devices[0];assert.equal(current.value,null);assert.equal(current.unit,'g/L');
 assert(locationDevicePresentation(device()).readings.every(r=>r.value==='—'));
});

test('millimetre level has exact mm values and ranges, without reusing metre bounds or stale data',async()=>{
 const f=fixture('levelMm',{level:'1234.567890123456789',communicationFault:false});
 let c=f.project(),html=renderDeviceCard(c.type,c.sample);assert.match(html,/1234\.567890123456789/);assert.match(html,/mm/);assert.doesNotMatch(html,/<meter/);
 f.device.attributeDefinitions=[{attributeId:'min',name:'液位量程下限',type:'decimal',unit:'m'},{attributeId:'max',name:'液位量程上限',type:'decimal',unit:'m'}];f.device.attributeValues=[{attributeId:'min',value:'0'},{attributeId:'max',value:'5000'}];assert.equal(f.project().type.range,undefined);
 f.device.attributeDefinitions.forEach(d=>d.unit='mm');c=f.project();assert.deepEqual(c.type.range,[0,5000]);html=renderDeviceCard(c.type,c.sample);assert.match(html,/至5000毫米/);assert.match(html,/1234\.567890123456789mm<\/meter>/);
 f.rows.find(r=>r.label==='通信异常').typedValue.value=true;assert.equal(f.project().sample.status,'通信异常');
 f.rows.find(r=>r.label==='通信异常').current=false;assert.equal(f.project().sample.unknown,true);
 f.rows[0].current=false;const {v2Snapshot}=await import('../features/auxiliary/v2/project-snapshot.mjs');const adapted=v2Snapshot({devices:[{status:'offline',card:f.project()}]}).devices[0];assert.equal(adapted.value,null);assert.equal(adapted.unit,'mm');
});

test('P20 card retains raw MPa readings and stale relative pressure stays unknown',()=>{
 const f=fixture('gasP20',{p20:'0.512345678901234567',relativePressure:0.6,temperature:25});let c=f.project();
 let html=renderDeviceCard(c.type,c.sample);assert.match(html,/P20/);assert.match(html,/相对压力/);assert.match(html,/0\.512345678901234567/);assert.match(html,/MPa/);assert.doesNotMatch(html,/g\/L/);
 f.rows.find(r=>r.label==='相对压力').current=false;c=f.project();assert.equal(c.sample.values.relativePressure,null);html=renderDeviceCard(c.type,c.sample);assert.doesNotMatch(html,/0\.6/);
});
