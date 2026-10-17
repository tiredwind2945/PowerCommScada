import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import {recognizePointName,recognizePointSet,normalizePointName,limits} from '../shared/point-recognition/index.mjs';
const fixture=JSON.parse(fs.readFileSync(new URL('../../tests/fixtures/point-recognition-v1.json',import.meta.url),'utf8'));
test('reviewed source names across seven Framework station fixtures retain their equipment and signal identities',async t=>{
 for(const row of fixture.cases)await t.test(row.station+' / '+row.name,()=>{
  const before=structuredClone(row),result=recognizePointName(row);
  assert.equal(result.status,row.expected.status);assert.equal(result.device.id??null,row.expected.device);assert.equal(result.signal.id??null,row.expected.signal);
  assert.equal(result.originalName,row.name);assert.equal(result.bindingEligible,false);assert.deepEqual(row,before);
 });
});
test('normalization and host prefixes preserve terminal identity instead of matching a prefix as equipment',()=>{
 const source='红 外 空 调 适 配 器１＃３５ＫＶ主控室＃＃运行状态';
 const result=recognizePointName({name:source,sheet:'遥信'});
 assert.equal(result.originalName,source);assert.equal(result.device.id,'air');assert.equal(result.signal.id,'running');assert.match(result.normalizedName,/35kV/);
 assert.equal(normalizePointName('温／湿度变送器'),'温湿度变送器');
 const fan=recognizePointName({name:'SF6_110KVGIS室#110KVGIS室风机开关',sheet:'遥控'});
 assert.equal(fan.device.id,'fan');assert.equal(fan.prefixes[0].ruleId,'prefix.sf6Host');assert.equal(fan.direction,'output');assert.equal(fan.bindingEligible,false);
 const panel=recognizePointName({name:'海湾消防主机##控制室烟感#3'});assert.equal(panel.device.id,'smoke');assert.equal(panel.prefixes[0].ruleId,'prefix.firePanel');
});
test('conflicting terminal names, unspecified adapters and ambiguous source intervals remain review items',()=>{
 for(const name of ['空调与风机控制器','SF6监测与风机状态','红外双鉴与空调适配器'])assert.equal(recognizePointName({name}).device.status,'ambiguous',name);
 for(const name of ['适配器','控制模块','AC适配器','海湾消防主机##GIS室对射'])assert.equal(recognizePointName({name}).device.status,'unmatched',name);
 for(const name of ['温控开关','行程开关','压力开关','35kV开关室'])assert.equal(recognizePointName({name}).device.status,'unmatched',name);
 const fromContext=recognizePointName({name:'工作电流',contextName:'1号排水泵'});assert.equal(fromContext.device.id,'pump');assert.equal(fromContext.device.source,'context');
 const ownName=recognizePointName({name:'风机工作电流',contextName:'空调适配器'});assert.equal(ownName.device.id,'fan');
 assert.equal(recognizePointName({name:'空调与风机状态',contextName:'空调适配器'}).device.status,'ambiguous');
});
test('name-derived signal hints never replace actual values, units, polarity, addresses or binding authorization',()=>{
 const rows=[{recordId:'stable',name:'空调适配器#运行状态',sheet:'遥信',row:8,value:false,unit:'',ioa:17},{name:'风机开关',sheet:'遥控'},{name:'预留9',sheet:'遥信'},{name:'触发标志逻辑节点_设备配置有改变触发',sheet:'遥信'}],before=structuredClone(rows);
 const report=recognizePointSet(rows);assert.equal(report.total,4);assert.equal(report.counts.output,1);assert.equal(report.counts.reserved,1);assert.equal(report.counts.system,1);
 assert.equal(report.rows[0].source.recordId,'stable');assert.equal(report.rows[0].source.row,8);assert.equal(report.rows[0].recognition.signal.id,'running');
 for(const row of report.rows){assert.equal(row.recognition.bindingEligible,false);assert.equal(Object.hasOwn(row.recognition,'value'),false);assert.equal(Object.hasOwn(row.recognition,'ioa'),false);assert.equal(Object.hasOwn(row.recognition,'polarity'),false);}
 assert.equal(report.bindingEligible,false);assert.deepEqual(rows,before);
 assert.equal(recognizePointName({name:'风机开关',sheet:'遥信'}).signal.id,'state');
 assert.equal(recognizePointName({name:'风机开关',sheet:'遥控'}).signal.id,'control');
 assert.equal(recognizePointName({name:'风机开关'}).signal.status,'ambiguous');
});
test('recognition is bounded, results are immutable and repeated names use the same cached evidence',()=>{
 const row={name:'空调适配器#通信状态'};assert.equal(recognizePointName(row),recognizePointName(row));
 assert.throws(()=>{recognizePointName(row).device.id='fan';},TypeError);
 assert.equal(recognizePointName({name:'空调'.repeat(1000)}).status,'invalid');
 assert.equal(recognizePointName({name:'空调',contextName:'x'.repeat(limits.nameLength+1)}).status,'invalid');
 assert.throws(()=>recognizePointSet(Array(limits.reportRows+1).fill(row)),/最多处理/);
 assert.equal(recognizePointSet([]).total,0);
});

test('default structure suggestions group aliases and retain room and host namespaces',async()=>{
 const {pointStructure}=await import('../shared/point-recognition/index.mjs');
 const structure=(name,sheet='遥测')=>pointStructure(recognizePointName({name,sheet}));
 assert.equal(structure('空调适配器1#温度').groupName,structure('空调控制器1#湿度').groupName);
 assert.equal(structure('空调控制器1#35kv开关室东1##空调运行状态').groupName,structure('空调控制器1#35kv开关室东1##温度').groupName);
 assert.notEqual(structure('空调适配器1#温度').groupName,structure('空调适配器2#温度').groupName);
 assert.equal(structure('SF6_110kVGIS室#SF6监测1_SF6浓度').groupName,structure('SF6_110kVGIS室#SF6监测1_O2浓度').groupName);
 assert.notEqual(structure('SF6_110kVGIS室#SF6监测1_SF6浓度').groupName,structure('SF6_35kV室#SF6监测1_SF6浓度').groupName);
 assert.equal(structure('SF6_110kVGIS室#风机状态').deviceId,'fan');
 assert.equal(structure('空调与风机状态').automatic,false);
 assert.equal(structure('未知前缀#状态').automatic,false);
 assert.equal(structure('预留2').automatic,false);
});
