import test from 'node:test';
import assert from 'node:assert/strict';
import {equipmentNamePresentation as naming} from '../shared/point-recognition/presentation.mjs';
import {projectDeviceCard} from '../features/auxiliary/device-cards/projection.mjs';
import {renderDeviceCard} from '../prototypes/aux-device-cards-review/card-renderer.mjs';

test('legacy air and SF6 names show endpoint numbers separately from source locations',()=>{
 for(const [name,shortName,context] of [
  ['空调控制器2#110kV主控室西北2','空调2','110kV主控室西北2'],
  ['红外空调适配器1#220kv主控室','空调1','220kV主控室'],
  ['SF6_110kVGIS室#SF6监测1','SF₆监测1','110kVGIS室'],
  ['SF6_35kV室#SF6监测5','SF₆监测5','35kV室'],
  ['220kVGIS室SF6#12','SF₆监测12','220kVGIS室'],
  ['SF6_110kVGIS室#风机','风机','110kVGIS室']]){
  const result=naming({name});assert.equal(result.shortName,shortName,name);assert.equal(result.context,context,name);assert.equal(result.originalName,name);assert.equal(result.displayName,context+' · '+shortName);
 }
});
test('a bare directory name recovers location only from agreeing bound source names',()=>{
 const device={name:'空调'},row={pointId:'stable',pointName:'空调#220kV主控室通信状态',label:'空调#220kV主控室通信状态'},before=structuredClone({device,row});
 assert.equal(naming(device,[row]).displayName,'220kV主控室 · 空调');assert.equal(naming(device,[{...row,pointName:''}]).displayName,'220kV主控室 · 空调');
 assert.equal(naming(device,[{...row,pointId:''}]).displayName,'空调');
 assert.equal(naming(device,[row,{...row,pointId:'other',pointName:'空调#110kV室通信状态'}]).displayName,'空调');
 assert.equal(naming(device,[{...row,pointName:'风机#220kV室通信状态'}]).displayName,'空调');
 assert.equal(naming({name:'人工自定义名称'},[row]).displayName,'人工自定义名称');
 assert.equal(naming({name:'空调与风机'},[row]).displayName,'空调与风机');assert.deepEqual({device,row},before);
});
test('card title changes do not alter generic values, point identity, motion or original labels',()=>{
 const device={category:'environment',name:'空调控制器2#110kV主控室西北2'};
 const rows=[{pointId:'stable',pointName:device.name+'#温度',label:device.name+'#温度',allowedPointTypes:['analog'],current:true,unit:'C',value:'55.654321',typedValue:{kind:'float64',value:55.654321}}],before=structuredClone({device,rows});
 const card=projectDeviceCard(device,rows),html=renderDeviceCard(card.type,card.sample,{deviceId:'stable-equipment',asset:name=>name});
 assert.equal(card.type.short,'空调2');assert.equal(card.type.device,device.name);assert.equal(card.type.id,'generic');assert.deepEqual(card.pointIds,['stable']);assert.equal(card.sample.values.primary,55.654321);
 assert.match(html,/class="device-context"[^>]*>110kV主控室西北2<\/span>/);assert.match(html,/原始设备名：空调控制器2#110kV主控室西北2/);assert.match(html,/aria-label="110kV主控室西北2 · 空调2，数据有效"/);assert.match(html,/data-motion="static"/);assert.deepEqual({device,rows},before);
});
