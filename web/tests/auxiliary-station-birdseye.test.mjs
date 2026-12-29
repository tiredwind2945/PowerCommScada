import test from 'node:test';
import assert from 'node:assert/strict';
import {stationBirdseyeModel,renderBirdseyeArea,renderBirdseyeTools,renderStationBirdseye} from '../features/auxiliary/v2/station-birdseye.mjs';

const device=(id,module,details={})=>({id,module,name:id,status:'normal',statusLabel:'当前有效',...details});
const at=path=>({locationContext:{source:'directory',path}});
const alarm=device=>({device,state:'active',severity:'warning'});
const drawing=(id,label,equipmentIds=[],options={})=>({id,label,equipmentIds,...options});
const model=(devices=[],drawings=[],alarms=[],options={})=>stationBirdseyeModel(drawings,devices,alarms,
 {alarmReady:true,allowProjectReferences:true,...options});
const area=(result,id)=>result.areas.find(item=>item.id===id);
const ids=devices=>devices.map(device=>device.id);
const esc=text=>String(text).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('"','&quot;');

test('业务目录中的给排水、安防和照明设备在无鸟瞰位置时仍能查看',()=>{
 const result=model([
  device('pump','water'),
  device('gate','security'),
  device('indoor-light','lighting',{...at('控制楼 / 一层 / 走廊'),
   readings:[{label:'电流',value:'0.85',unit:'A',analog:true,current:true,valueKind:'float64'}]}),
  device('yard-light','lighting',at('室外 / 道路照明')),
 ]);
 assert.deepEqual(ids(area(result,'drainage').members),['pump']);
 assert.deepEqual(ids(area(result,'perimeter').members),['gate']);
 assert.deepEqual(ids(area(result,'lighting').members),['indoor-light','yard-light']);
 assert.deepEqual([...area(result,'lighting').subsystemOnly],['indoor-light']);
 assert.equal(area(result,'transformers').status,'未接入');
 const detail=renderBirdseyeArea(area(result,'lighting'),'',result.abnormalIds,{esc,deviceName:d=>d.name});
 assert.match(detail,/电流 0\.85 A/u);
 assert.doesNotMatch(detail,/控制楼 \/ 一层 \/ 走廊|区域待配置/u);
});

test('主变使用明确的名称、工程区域及关联设备，同时保留其他业务汇总',()=>{
 const result=model([
  device('oil','monitoring',{name:'铁芯夹件电流远传_1#主变铁芯夹件电流表计'}),
  device('radiator','security',at('#2主变散热器室')),
  device('flood','water',at('1号主变区 / 集水泵')),
  device('linked','monitoring',{specialized:{roles:[],related:[{name:'２号主变'}]}}),
  device('generic-monitoring','monitoring',{name:'SF6 气体密度'}),
  device('name-hint','environment',{locationContext:{source:'name',path:'主变区'}}),
 ],[],[alarm('oil')]);
 const transformerArea=area(result,'transformers');
 assert.deepEqual(ids(transformerArea.members),['oil','radiator','flood','linked']);
 assert.deepEqual(ids(area(result,'perimeter').members),['radiator']);
 assert.deepEqual(ids(area(result,'drainage').members),['flood']);
 assert.deepEqual([...transformerArea.subsystemOnly],['oil','radiator','linked']);
 assert.equal(transformerArea.mappedAbnormal,false);
 assert.equal(transformerArea.abnormalCount,1);
 assert.deepEqual(result.alarmDestination('oil'),{area:'transformers'});
 const html=renderStationBirdseye(result,'',{esc,asset:name=>name});
 const transformer=html.split('</button>').find(part=>part.includes('<strong>主变区</strong>'));
 assert.match(transformer,/<span>4 台<\/span><span class="birdseye-area-status">1 台异常<\/span>/u);
});

test('告警优先采用配置区域和唯一可打开的图纸，最后回到业务汇总',()=>{
 const result=model([
  device('pump','water',at('室外 / 集水井')),
  device('gate','security'),
  device('lamp','lighting'),
  device('other','general'),
  device('ambiguous','general'),
 ],[
  drawing('floor-1','1F 平面图',['pump','gate','ambiguous']),
  drawing('floor-2','2F 平面图',['ambiguous']),
  drawing('floor-3','3F 平面图',['lamp'],{disabled:true}),
 ],[alarm('pump')]);
 assert.deepEqual(result.alarmDestination('pump'),{area:'drainage'});
 assert.deepEqual(result.alarmDestination('gate'),{scope:'floor-1'});
 assert.deepEqual(result.alarmDestination('lamp'),{area:'lighting'});
 assert.equal(result.alarmDestination('other'),null);
 assert.equal(result.alarmDestination('ambiguous'),null);
 assert.equal(area(result,'drainage').mappedAbnormal,true);
});

test('鸟瞰楼层按图纸标识归组，保留同层图纸及无楼层标识的参考图',()=>{
 const drawings=[
  drawing('basement','Ｂ１ · 电缆层'),
  drawing('first','控制楼 一层平面图'),
  drawing('third-a','3F · 控制楼设备布置'),
  drawing('third-b','三层照明图'),
  drawing('roof','屋面 · 通风'),
  drawing('ref','室外设备总平面'),
  drawing('project','6F · 项目参考图',[],{projectReference:true}),
 ];
 const result=model([],drawings,[],{allowProjectReferences:false});
 assert.equal(result.levelCount,3);
 assert.deepEqual(result.floors.map(floor=>floor.label),['B1','1F','3F','屋面']);
 assert.deepEqual(result.floors.find(floor=>floor.label==='3F').drawings.map(drawing=>drawing.id),['third-a','third-b']);
 assert.deepEqual(result.unclassified.map(drawing=>drawing.id),['ref','project']);
 const toolbar=renderBirdseyeTools(result,esc);
 assert.match(toolbar,/data-birdseye-picker="3F"/u);
 assert.match(toolbar,/data-overview-scope="third-a"/u);
 assert.match(toolbar,/data-overview-scope="third-b"/u);
 assert.equal(model([],drawings).levelCount,6);
});

test('三维站区保留没有楼层标识的独立图纸入口',()=>{
 const result=model([],[drawing('site','站区设备位置')]);
 assert.equal(renderBirdseyeTools(result,esc),'');
 const menu=renderBirdseyeTools(result,esc,'station',true);
 assert.match(menu,/其他图纸/u);
 assert.match(menu,/data-overview-scope="site"/u);
});
