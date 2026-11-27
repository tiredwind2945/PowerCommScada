import test from 'node:test';
import assert from 'node:assert/strict';
import {matchAuxiliaryEquipment,applyAuxiliaryMatches} from '../features/auxiliary/engineering/point-equipment-matching.mjs';
import {cardDefinitions,configureCardType} from '../features/auxiliary/device-cards/definitions.mjs';
import {cardBindingReport} from '../features/auxiliary/device-cards/configuration.mjs';
import {bindPoint,createDirectory,createEquipment,createStation,validateDirectory} from '../features/equipment/model.mjs';
const names={gasP20:'1号主变气室',air:'控制室空调1号',fan:'一层风机1号',sensor:'温湿度传感器1号',water:'水浸1号',smoke:'烟感1号',manual:'手动报警按钮1号',door:'门磁1号',infrared:'红外1号',light:'照明回路1号',pump:'排水泵1号',level:'液位计1号',levelMm:'液位计2号',sf6:'SF6监测1号',gasDensity:'SF6密度继电器远传_备1母线SF6表计',pd:'局放1号',oil:'油温1号',ups:'UPS 1号'};
function sample(id='air'){
 const directory=createDirectory("review");directory.stations=[{...createStation(),stationId:'station'}];
 let device=configureCardType({...createEquipment('station'),equipmentId:'device',name:names[id],configurationStatus:'ready'},id);
 const points=device.slots.map((s,i)=>({id:'p'+i,name:device.name+'_'+s.name,type:s.allowedPointTypes[0],unit:s.unit,ioa:100+i}));
 device={...device,category:'environment',configurationStatus:'ready',pointBindings:device.slots.map((s,i)=>({bindingId:'b'+i,slotId:s.slotId,pointId:points[i].id})),slots:device.slots.map((s,i)=>({...s,name:points[i].name}))};directory.equipment=[device];return {directory,points,device};
}
test('source report names match analog roles while preserving the original point and binding',()=>{
 const {directory,points,device}=sample('sensor');
 device.name='蓄电池防爆温湿度';
 for(const [index,original,reportedName] of [[0,'蓄电池温度','温度'],[1,'蓄电池湿度','湿度']]){
  device.slots[index].name=points[index].name=original;
  device.pointBindings[index].reportedName=reportedName;
 }
 const result=matchAuxiliaryEquipment(directory,points,{complete:true});
 assert.equal(result.candidates.length,1);
 assert.deepEqual(result.candidates[0].missing,[]);
 assert.deepEqual(result.candidates[0].mappings.slice(0,2).map(m=>[m.pointName,m.reportedName,m.to]),
  [['蓄电池温度','温度','温度'],['蓄电池湿度','湿度','湿度']]);
 const applied=applyAuxiliaryMatches(directory,points,result,['device']);
 assert.deepEqual(applied.equipment[0].pointBindings,device.pointBindings);
 assert.deepEqual(validateDirectory(applied),[]);
 const rebind=bindPoint(device,device.slots[0].slotId,'other-point');
 assert.equal(rebind.pointBindings.find(b=>b.slotId===device.slots[0].slotId).reportedName,undefined);
});
test('source report names cannot override point meaning, incompatible units or duplicate candidates',()=>{
 for(const mode of ['conflict','duplicate','unit','manualRename']){
  const {directory,points,device}=sample('sensor');
  device.slots[0].name=points[0].name='蓄电池温度';
  device.slots[1].name=points[1].name='蓄电池湿度';
  device.pointBindings[0].reportedName='温度';
  device.pointBindings[1].reportedName='湿度';
  if(mode==='conflict')device.pointBindings[0].reportedName='湿度';
  if(mode==='unit')points[0].unit=device.slots[0].unit='';
  if(mode==='manualRename')device.slots[0].name='人工名称';
  if(mode==='duplicate'){
   device.slots.push({...device.slots[0],slotId:'duplicate'});
   device.pointBindings.push({bindingId:'duplicate',slotId:'duplicate',pointId:points[0].id,reportedName:'温度'});
  }
  const result=matchAuxiliaryEquipment(directory,points,{complete:true});
  if(mode==='manualRename')assert.deepEqual(result.candidates[0].missing,['温度']);
  else assert.equal(result.candidates.length,0,mode);
 }
});
for(const type of cardDefinitions)test(`imported ${type.id}: roles work without changing identities or source bindings`,()=>{
 const {directory,points,device}=sample(type.id),before=structuredClone({directory,points});
 const report=matchAuxiliaryEquipment(directory,points,{complete:true});assert.equal(report.candidates.length,1,JSON.stringify(report.unmatched));
 const next=applyAuxiliaryMatches(directory,points,report,['device']),updated=next.equipment[0];
 assert.equal(updated.category,type.category);assert.equal(updated.equipmentId,device.equipmentId);assert.equal(updated.stationId,device.stationId);
 assert.deepEqual(updated.pointBindings,device.pointBindings);assert.deepEqual(updated.slots.map(s=>s.slotId),device.slots.map(s=>s.slotId));
 assert.deepEqual({directory,points},before);assert.deepEqual(validateDirectory(next),[]);
 assert(cardBindingReport(updated,points,{complete:true}).every(r=>r.status==='已核验'));
 assert.equal(matchAuxiliaryEquipment(next,points,{complete:true}).candidates.length,0);
});
test('partial, mismatched and duplicate inputs are not guessed',()=>{
 for(const alter of [
  s=>{s.points[0].type='double_point';},s=>{s.points[1].unit='F';},
  s=>{s.points[0].name='其他设备_运行反馈';},
  s=>{s.device.slots.push({...s.device.slots[0],slotId:'duplicate'});},
  s=>{s.device.name='空调与风机1号';},
 ]){const s=sample();alter(s);const report=matchAuxiliaryEquipment(s.directory,s.points,{complete:true});assert.equal(report.candidates.length,0);assert.equal(report.unmatched.length,1);}
 const s=sample();assert.equal(matchAuxiliaryEquipment(s.directory,s.points).candidates.length,0);
});
test('missing mandatory roles remain pending; optional and extra points are preserved',()=>{
 const s=sample();s.device.slots.splice(0,1);s.device.pointBindings.splice(0,1);
 const report=matchAuxiliaryEquipment(s.directory,s.points,{complete:true});assert.deepEqual(report.candidates[0].missing,['运行反馈']);
 const updated=applyAuxiliaryMatches(s.directory,s.points,report,['device']).equipment[0];assert.equal(updated.configurationStatus,'pending');
 assert.equal(updated.slots.length,s.device.slots.length+1);assert.deepEqual(updated.pointBindings,s.device.pointBindings);
});
test('existing business configurations are preserved and stale plans cannot be applied',()=>{
 const s=sample(),report=matchAuxiliaryEquipment(s.directory,s.points,{complete:true});
 assert.deepEqual(applyAuxiliaryMatches(s.directory,s.points,report,[]),s.directory);
 s.points[0].unit='changed';assert.throws(()=>applyAuxiliaryMatches(s.directory,s.points,report,['device']),/已变化/);
 for(const extra of [{category:'aux.air.v1'},{category:'custom'},{cardTemplate:{}},{auxiliaryMonitoring:{}},{auxiliaryPresentation:{}}]){
  const value=sample();Object.assign(value.device,extra);assert.equal(matchAuxiliaryEquipment(value.directory,value.points,{complete:true}).preserved,1);
 }
});
test('narrow aliases retain positive signal semantics and never turn control/normal into feedback/fault',()=>{
 const s=sample('fan');s.points[0].name=s.device.slots[0].name=s.device.name+'_运行状态';
 assert.equal(matchAuxiliaryEquipment(s.directory,s.points,{complete:true}).candidates[0].mappings[0].to,'运行反馈');
 s.points[0].name=s.device.slots[0].name=s.device.name+'_停止反馈';
 s.points[2].name=s.device.slots[2].name=s.device.name+'_设备正常';
 const report=matchAuxiliaryEquipment(s.directory,s.points,{complete:true});assert.deepEqual(report.candidates[0].missing,['运行反馈','设备故障']);
});

test('common station labels resolve exact roles but never guess polarity or scale units',()=>{
 for(const [type,role,alias] of [['fan','运行反馈','工作状态'],['pump','运行反馈','工作状态'],['light','照明开关反馈','开灯状态'],['door','门开启','开门状态'],['sf6','氧气浓度','O2浓度'],['air','室温','温度']]){
  const s=sample(type),slot=s.device.slots.find(s=>s.name.endsWith('_'+role)),binding=s.device.pointBindings.find(b=>b.slotId===slot.slotId),point=s.points.find(p=>p.id===binding.pointId);
  point.name=slot.name=s.device.name+'_'+alias;
  const r=matchAuxiliaryEquipment(s.directory,s.points,{complete:true});assert.equal(r.candidates.length,1,JSON.stringify(r.unmatched));assert(r.candidates[0].mappings.some(m=>m.to===role&&m.pointId===point.id));
 }
 const s=sample('level'),slot=s.device.slots[0];slot.name=s.points[0].name=s.device.name+'_水位值';slot.unit=s.points[0].unit='cm';
 const r=matchAuxiliaryEquipment(s.directory,s.points,{complete:true});assert.equal(r.candidates.length,0);assert.match(r.unmatched[0].reason,/原单位为 cm，支持 m/);assert.equal(slot.unit,'cm');
 const fan=sample('fan');fan.device.slots[0].name=fan.points[0].name=fan.device.name+'_停止状态';fan.device.slots[2].name=fan.points[2].name=fan.device.name+'_回路状态';
 const result=matchAuxiliaryEquipment(fan.directory,fan.points,{complete:true});assert.deepEqual(result.candidates[0].missing,['运行反馈','设备故障']);
});

test('matching summary separates complete roles from partial candidates',async()=>{
 const {auxiliaryMatchSummary}=await import('../features/auxiliary/engineering/point-equipment-matching.mjs');
 assert.deepEqual(auxiliaryMatchSummary({candidates:[{missing:[]},{missing:['运行反馈']}],unmatched:[{}]}),{ready:1,partial:1,unmatched:1});
});

test('density source roles accept exact unit annotations without conversion or rewrites',()=>{
 const s=sample('gasDensity'),units={'密度':'单位：g/l','压力':'单位：Mpa','温度':'单位：℃'},aliases={'通信异常':'通讯异常报警','设备故障':'设备运行异常'};
 for(const [i,slot] of s.device.slots.entries()){
  const role=slot.name.slice(s.device.name.length+1);slot.unit=s.points[i].unit=units[role]??slot.unit;
  slot.name=s.points[i].name=s.device.name+'_'+(aliases[role]||role);
 }
 const before=structuredClone(s),review=matchAuxiliaryEquipment(s.directory,s.points,{complete:true});
 assert.equal(review.candidates.length,1);assert.equal(review.candidates[0].typeId,'gasDensity');assert.equal(review.candidates[0].mappings.length,5);assert.deepEqual(review.candidates[0].missing,[]);
 const applied=applyAuxiliaryMatches(s.directory,s.points,review,['device']).equipment[0];
 assert.equal(applied.category,'aux.gasDensity.v1');assert.deepEqual(applied.pointBindings,s.device.pointBindings);assert.deepEqual(applied.slots.map(s=>[s.slotId,s.unit,s.allowedPointTypes]),s.device.slots.map(s=>[s.slotId,s.unit,s.allowedPointTypes]));assert.deepEqual(s,before);
 for(const [role,unit] of [['密度','ppm'],['压力','kPa'],['压力','mPa'],['温度','F']]){
  const copy=structuredClone(s),i=copy.device.slots.findIndex(slot=>slot.name.endsWith('_'+role));copy.device.slots[i].unit=copy.points[i].unit=unit;
  const r=matchAuxiliaryEquipment(copy.directory,copy.points,{complete:true});assert.equal(r.candidates.length,0);assert.match(r.unmatched[0].reason,/需核对单位或换算/);
 }
});

test('millimetre level selects its own template and keeps source values units and bindings',()=>{
 const s=sample('levelMm'),before=structuredClone(s),r=matchAuxiliaryEquipment(s.directory,s.points,{complete:true});
 assert.equal(r.candidates[0].typeId,'levelMm');const next=applyAuxiliaryMatches(s.directory,s.points,r,['device']).equipment[0];
 assert.equal(next.category,'aux.levelMm.v1');assert.deepEqual(next.pointBindings,s.device.pointBindings);assert.deepEqual(next.slots.map(s=>[s.slotId,s.unit]),s.device.slots.map(s=>[s.slotId,s.unit]));assert.deepEqual(s,before);
 const wrong=sample('levelMm');wrong.points[0].unit='m';assert.equal(matchAuxiliaryEquipment(wrong.directory,wrong.points,{complete:true}).candidates.length,0);
});

test('name review exposes same-source evidence without merging; differing rooms and ambiguous numbers remain manual',()=>{
 const s=sample('sensor');s.device.name='温湿度传感器23_1#电抗器室';
 for(const [i,slot]of s.device.slots.entries()){slot.name=s.points[i].name=s.device.name+'_'+slot.name.split('_').at(-1);s.points[i].inputs=[{channelId:'c'}];}
 const source={...structuredClone(s.device),equipmentId:'comm',code:'COMM',name:'温湿度传感器23_#2电抗器室',slots:[{slotId:'comm-slot',name:'温湿度传感器23_#2电抗器室_通信中断',unit:'',allowedPointTypes:['single_point'],required:true}],pointBindings:[{bindingId:'comm-binding',slotId:'comm-slot',pointId:'comm-point'}]};
 s.directory.equipment.push(source);s.points.push({id:'comm-point',name:source.slots[0].name,type:'single_point',unit:'',inputs:[{channelId:'c'}]});
 const original=structuredClone(s),r=matchAuxiliaryEquipment(s.directory,s.points,{complete:true}),row=r.unmatched.find(d=>d.equipmentId==='comm');
 assert.equal(row.nameReview.candidates.length,1);assert.match(row.nameReview.candidates[0].difference,/房间位置不一致/);assert.equal(row.nameReview.candidates[0].points.length,2);
 assert.deepEqual(applyAuxiliaryMatches(s.directory,s.points,r,['comm']).equipment.find(d=>d.equipmentId==='comm'),source);assert.deepEqual(s,original);
 for(const alter of [()=>source.stationId='other',()=>s.points.at(-1).inputs=[{channelId:'other'}],()=>delete s.points.at(-1).inputs]){source.stationId='station';s.points.at(-1).inputs=[{channelId:'c'}];alter();assert.equal(matchAuxiliaryEquipment(s.directory,s.points,{complete:true}).unmatched.find(d=>d.equipmentId==='comm').nameReview,undefined);}
});

test('P20 uses a distinct pressure-unit card, preserves relative pressure and never accepts g/L',()=>{
 const s=sample('gasP20');
 for(const [i,slot] of s.device.slots.entries())if(slot.name.endsWith('_P20'))slot.name=s.points[i].name=s.device.name+'_SF6气体密度(P20压力）';
 const before=structuredClone(s),review=matchAuxiliaryEquipment(s.directory,s.points,{complete:true});
 assert.equal(review.candidates[0].typeId,'gasP20');assert.equal(review.candidates[0].mappings[0].to,'P20');assert.equal(review.candidates[0].mappings[1].to,'相对压力');
 const applied=applyAuxiliaryMatches(s.directory,s.points,review,['device']).equipment[0];assert.equal(applied.category,'aux.gasP20.v1');assert.deepEqual(applied.pointBindings,s.device.pointBindings);assert.deepEqual(s,before);
 for(const unit of ['','g/L','kPa']){s.device.slots[0].unit=s.points[0].unit=unit;assert.equal(matchAuxiliaryEquipment(s.directory,s.points,{complete:true}).candidates.length,0);}
});

test('truncated P20 names cannot suggest a mass-density card through temperature alone',()=>{
 for(const ending of ['_SF6气体密度(P20压','_SF6气体密度(P20压力']){
  const s=sample('gasP20');s.device.slots[0].name=s.points[0].name=s.device.name+ending;
  const r=matchAuxiliaryEquipment(s.directory,s.points,{complete:true});assert.equal(r.candidates.length,0);assert.match(r.unmatched[0].reason,/P20测点名称不完整/);
  assert.deepEqual(applyAuxiliaryMatches(s.directory,s.points,r,['device']),s.directory);
 }
});
