import test from 'node:test';
import assert from 'node:assert/strict';
import {createEquipment,createArea,validateDirectory} from '../features/equipment/model.mjs';
import {buildScheme,compileScheme,suggestScheme} from '../features/screens/scheme-compiler.mjs';
import {atStation,editScheme,schemeDevices,schemeNodes} from '../features/screens/scheme-versions.mjs';
import {stationTemplate,parseStationTemplate,matchStationTemplate,compileStationTemplate}
  from '../features/screens/station-template.mjs';

const origin='hidden-source',target='west';
const item=(stationId,{code,kind})=>({...createEquipment(stationId),
  equipmentId:stationId+'-'+code,category:kind,code,name:stationId+code});
const member=(directory,id)=>directory.equipment.find(d=>d.equipmentId===id);
const wire=(directory,id)=>directory.primaryWiring.devices.find(d=>d.equipmentId===id);
const pinIds=(directory,id)=>wire(directory,id).terminals.map(t=>t.nodeId);
const feeder=scheme=>scheme.bays.find(b=>b.kind==='feeder');
function fixture(options={}) {
  const spec={stationId:origin,name:'不应出现的原工程名称',templateId:'single',feeders:[2,0],first:'007',
    voltageV:110000,spares:[2,0],...options};
  const draft=buildScheme(spec);
  const directory={schemaVersion:1,projectId:'hidden-project',areas:[],
    stations:[origin,target].map(stationId=>({stationId,name:stationId,code:stationId,description:''})),
    equipment:[origin,target].flatMap(id=>schemeDevices(draft).map(d=>item(id,d)))};
  return compileScheme(directory,suggestScheme(directory,draft));
}
function roundtrip(directory,schemes) {
  const template=stationTemplate(directory,origin,schemes);
  const json=JSON.stringify(template);
  assert.doesNotMatch(json,/hidden|[\u4E00-\u9FFF]|stationId|equipmentId|nodeId|slotId|pointId|scheme-|terminal-|bay-|node-/);
  assert.deepEqual(parseStationTemplate(json),template);
  return template;
}

for (const templateId of ['single','sectioned','double','innerBridge','outerBridge']) {
  test(templateId+' 去身份站型导出及重建只关联目标站设备，保留拓扑、电压、版本和回号',()=>{
    const {directory,scheme}=fixture({templateId,feeders:[2,['single','double'].includes(templateId)?0:2],
      version:2,incoming:true,transformer:'threeWindingTransformer',pt:true,earth:true});
    const before=structuredClone(directory);
    const template=roundtrip(directory);
    const {rows,error}=matchStationTemplate(directory,target,template);
    assert.equal(error,'');
    assert.equal(rows.length,schemeDevices(scheme).length);
    assert.ok(rows.every(r=>r.status==='auto' && r.equipmentId===target+'-'+r.code));
    const result=compileStationTemplate(directory,target,template);
    const [newScheme]=result.schemes;
    assert.deepEqual(result.requests,[]);
    assert.deepEqual(result.issues,[]);
    assert.equal(newScheme.stationId,target);
    assert.notEqual(newScheme.instanceId,scheme.instanceId);
    assert.equal(feeder(newScheme).name,'007');
    assert.deepEqual(stationTemplate(result.directory,target),template);
    assert.deepEqual(validateDirectory(result.directory),[]);
    assert.deepEqual(atStation(result.directory,origin),[scheme]);
    assert.deepEqual(directory,before);
    const srcIds=new Set(schemeNodes(scheme).map(n=>n.nodeId));
    assert.ok(schemeNodes(newScheme).every(n=>!srcIds.has(n.nodeId)));
    assert.ok(schemeDevices(newScheme).every(d=>d.equipmentId.startsWith('west-')));
    assert.equal(result.directory.primaryWiring.devices.length,2*rows.length);
    assert.match(matchStationTemplate(result.directory,target,template).error,/待匹配/);
    assert.throws(()=>compileStationTemplate(result.directory,target,template),/待匹配/);
  });
}

test('混合版本保留显示顺序和槽角色，原站设备、槽标识、点号、手工标签不进入模板',()=>{
  const {scheme,directory}=fixture({first:101});
  const amp=member(directory,origin+'-QF101');
  amp.code='hidden-code';
  amp.slots.push({slotId:'hidden-amps',allowedPointTypes:['analog'],name:'电流',unit:'A',required:false});
  amp.pointBindings.push({bindingId:'hidden-binding',slotId:'hidden-amps',pointId:'hidden-point'});
  feeder(scheme).devices.find(d=>d.role==='breaker').slots=[{role:'current',slotId:'hidden-amps'}];
  directory.primaryWiring.nodes[0].name='hidden-bus';
  const upgradeIds=new Set([feeder(scheme).bayId]);
  const edit=editScheme(directory,scheme,{upgradeIds});
  for (const id of [origin,target]) directory.equipment.push(item(id,{code:'QS101L',kind:'disconnector'}));
  const result=compileScheme(directory,suggestScheme(directory,edit));
  const bays=result.scheme.bays;
  [bays[1],bays[2]]=[bays[2],bays[1]];
  const template=roundtrip(result.directory);
  const copy=compileStationTemplate(result.directory,target,template);
  assert.deepEqual(copy.requests,[{equipmentId:'west-QF101',role:'current'}]);
  assert.deepEqual(copy.schemes[0].bays.map(b=>[b.kind,b.version,b.spares]),[['bus',1,2],['feeder',1,0],['feeder',2,0]]);
  assert.equal(feeder(copy.schemes[0]).name,'102');
  assert.ok(schemeDevices(copy.schemes[0]).every(d=>!d.slots));
  assert.doesNotMatch(JSON.stringify(copy.schemes),/hidden/);
});

test('改选非标准编码、取消选择及拒绝跨站、类型冲突、重复或过期分配',()=>{
  const {directory}=fixture(),template=roundtrip(directory);
  const wrong=member(directory,'west-QF007');
  wrong.code='x7';
  const match=choices=>matchStationTemplate(directory,target,template,choices);
  const {rows,error}=match();
  assert.match(error,/待匹配/);
  const byCode=code=>rows.find(r=>r.code===code);
  const {key,options}=byCode('QF007');
  assert.ok(options.includes(wrong.equipmentId));
  assert.ok(options.every(id=>id.startsWith('west-QF')));
  const choices=new Map([[key,wrong.equipmentId]]);
  assert.equal(match(choices).error,'');
  const copy=compileStationTemplate(directory,target,template,choices);
  assert.ok(copy.issues.some(message=>message.includes('x7')));
  assert.ok(wire(copy.directory,wrong.equipmentId));
  for (const invalid of ['hidden-source-QF007','west-QS007','west-QF008']) {
    choices.set(key,invalid);
    assert.match(match(choices).error,/冲突/);
    assert.throws(()=>compileStationTemplate(directory,target,template,choices),/冲突/);
  }
  choices.set(key,'');
  assert.match(match(choices).error,/待匹配/);
  choices.set('stale','west-QF007');
  assert.match(match(choices).error,/变更/);
  assert.throws(()=>matchStationTemplate(directory,'absent',template),/目标站/);
});

test('间隔区域不符或类型未确认不自动分配，不能利用错误类型强制匹配',()=>{
  const {directory}=fixture(),template=roundtrip(directory);
  for (const [i,id] of ['west-QF007','west-QS007'].entries()) {
    const area={...createArea(target),type:'bay',name:'区域'+i};
    directory.areas.push(area);
    member(directory,id).areaId=area.areaId;
  }
  assert.match(matchStationTemplate(directory,target,template).error,/冲突/);
  member(directory,'west-QF007').areaId='';
  member(directory,'west-QF007').category='general';
  let candidate=matchStationTemplate(directory,target,template).rows.find(r=>r.code==='QF007');
  assert.equal(candidate.status,'missing');
  assert.ok(candidate.options.includes('west-QF007'));
  member(directory,'west-QF007').category='disconnector';
  candidate=matchStationTemplate(directory,target,template).rows.find(r=>r.code==='QF007');
  assert.equal(candidate.status,'missing');
  assert.ok(!candidate.options.includes('west-QF007'));
});

test('已接设备按目标端子实际方向复用，断开、重复占用和不确定的改接不会被默许',()=>{
  const first=fixture({templateId:'sectioned',incoming:true,feeders:[1,1]});
  const template=roundtrip(first.directory);
  const {directory}=compileStationTemplate(first.directory,target,template);
  directory.primaryWiring.schemes.pop();
  for (const d of directory.primaryWiring.devices.filter(d=>d.equipmentId.startsWith('west-'))) {
    const [a,b]=d.terminals;
    [a.nodeId,b.nodeId]=[b.nodeId,a.nodeId];
  }
  const before=structuredClone(directory);
  const next=compileStationTemplate(directory,target,template);
  assert.deepEqual(next.directory.primaryWiring.devices,before.primaryWiring.devices);
  assert.deepEqual(next.directory.primaryWiring.nodes,before.primaryWiring.nodes);
  assert.deepEqual(directory,before);
  const pin=wire(directory,'west-QF007').terminals[0];
  pin.nodeId='';
  assert.match(matchStationTemplate(directory,target,template).error,/待匹配/);
  pin.nodeId=pinIds(directory,'west-QF008')[0];
  assert.throws(()=>compileStationTemplate(directory,target,template),/冲突|重复/);
});

test('导出拒绝跨站、过时方案、已变接点和重复选择',()=>{
  const {directory,scheme}=fixture();
  assert.throws(()=>stationTemplate(directory,target,[scheme]),/本站/);
  assert.throws(()=>stationTemplate(directory,origin,[{...scheme,name:'旧快照'}]),/本站/);
  assert.throws(()=>stationTemplate(directory,origin,[scheme,scheme]),/未重复/);
  wire(directory,origin+'-QF007').terminals[1].nodeId='';
  assert.throws(()=>stationTemplate(directory,origin),/差异/);
});

test('导入严格检查嵌套未知字段、版本、节点引用、供电关系、回路编号和量测需求',()=>{
  const {directory}=fixture(),template=roundtrip(directory);
  assert.throws(()=>parseStationTemplate('x'),/解析/);
  assert.throws(()=>parseStationTemplate('站'.repeat(400000)),/1 MiB/);
  for (const mutate of [
    t=>t.name='source',t=>t.kind='site',t=>t.schemaVersion=2,
    (_,s)=>s.templateId='toString',(_,s)=>s.version=2,(_,s)=>s.name='坏名称',
    (_,s)=>s.bays[0].section=1,(_,s,b)=>b.number='手填名称',(_,s,b)=>b.spares=1,
    (_,s,b)=>b.nodes[0].nodeId='source-node',(_,s,b)=>b.nodes[0].ref=s.bays[0].nodes[0].ref,
    (_,s,b)=>b.nodes[0].voltageV=35000,(_,s,b)=>b.nodes[0].role='__proto__',
    (_,s,b)=>b.devices.pop(),(_,s,b,d)=>d.equipmentId='ep',(_,s,b,d)=>d.kind='breaker',
    (_,s,b,d)=>d.points=['current'],(_,s,b,d)=>d.points=['position','position'],
    (_,s,b,d)=>d.points=['unrecognized'],(_,s,b)=>b.devices[1].pointId='forbidden'
  ]) {
    const copy=structuredClone(template),s=copy.schemes[0],b=feeder(s);
    mutate(copy,s,b,b.devices[0]);
    assert.throws(()=>parseStationTemplate(JSON.stringify(copy)),String(mutate));
    assert.throws(()=>matchStationTemplate(directory,target,copy),String(mutate));
  }
});

test('多个方案共用的母线在目标站只创建一次，独立节点不能因重名被合并',()=>{
  const base=fixture({feeders:[1,0]});
  const other=buildScheme({stationId:origin,templateId:'single',feeders:[1,0],first:201,voltageV:110000});
  for (const sid of [origin,target]) for (const d of schemeDevices(other)) base.directory.equipment.push(item(sid,d));
  const common=base.scheme.bays[0].nodes[0].nodeId;
  other.bays[0].nodes[0].nodeId=common;
  feeder(other).devices[0].terminals[0].nodeId=common;
  const second=compileScheme(base.directory,suggestScheme(base.directory,other));
  const template=roundtrip(second.directory);
  assert.equal(template.schemes[0].bays[0].nodes[0].ref,template.schemes[1].bays[0].nodes[0].ref);
  const {directory,schemes}=compileStationTemplate(second.directory,target,template);
  const [a,b]=schemes.map(s=>s.bays[0].nodes[0].nodeId);
  assert.equal(a,b);
  assert.notEqual(a,common);
  assert.equal(pinIds(directory,'west-QS201')[0],a);
  assert.equal(pinIds(directory,'west-QS007')[0],a);
  assert.deepEqual(stationTemplate(directory,target),template);
  template.schemes[1].bays[0].nodes[0].ref=8;
  const distinct=compileStationTemplate(second.directory,target,template);
  const [c,d]=distinct.schemes.map(s=>s.bays[0].nodes[0].nodeId);
  assert.notEqual(c,d);
  directory.primaryWiring.schemes=atStation(directory,origin);
  assert.throws(()=>compileStationTemplate(directory,target,template),/合并/);
});

test('跨方案建议编码重叠时逐个指定，相同实体只能占一个设备角色',()=>{
  const {directory}=fixture({feeders:[1,0]});
  const template=roundtrip(directory),alias=structuredClone(template.schemes[0]);
  for (const bay of alias.bays) for (const n of bay.nodes) n.ref+=3;
  template.schemes.push(alias);
  const {rows}=matchStationTemplate(directory,target,template);
  assert.equal(rows.length,4);
  assert.ok(rows.every(r=>!r.equipmentId && r.reason.includes('多个方案')));
  const choices=new Map(rows.map(r=>[r.key,'west-'+r.code]));
  assert.throws(()=>compileStationTemplate(directory,target,template,choices),/冲突/);
  for (const r of rows.slice(2)) {
    const d=item(target,{kind:r.kind,code:r.code+'-east'});
    directory.equipment.push(d);
    choices.set(r.key,d.equipmentId);
  }
  const result=compileStationTemplate(directory,target,template,choices);
  assert.equal(result.schemes.length,2);
  assert.equal(new Set(result.schemes.flatMap(schemeDevices).map(d=>d.equipmentId)).size,4);
});

test('110 kV 主变和 10 kV 进线共享局部接点，顺序不影响已接设备，外部支路不受模板控制',()=>{
  const first=fixture({feeders:[0,0],transformer:'transformer',lowV:10000});
  const {directory}=first;
  const low=buildScheme({stationId:origin,templateId:'single',feeders:[1,0],incoming:true,voltageV:10000});
  for (const stationId of [origin,target]) for (const d of schemeDevices(low)) directory.equipment.push(item(stationId,d));
  const shared=pinIds(directory,origin+'-T1')[1];
  const inlet=low.bays.find(b=>b.kind==='incoming');
  inlet.nodes[0].nodeId=shared;
  inlet.devices[0].terminals[0].nodeId=shared;
  const combined=compileScheme(directory,suggestScheme(directory,low),{stationDevices:new Set([origin+'-T1'])});
  const template=roundtrip(combined.directory);
  const copy=compileStationTemplate(combined.directory,target,template);
  const targetLow=pinIds(copy.directory,'west-T1')[1];
  assert.equal(targetLow,pinIds(copy.directory,'west-IN1')[0]);
  assert.deepEqual(stationTemplate(copy.directory,target),template);
  const {directory:prewired}=compileStationTemplate(combined.directory,target,{...template,schemes:template.schemes.slice(1)});
  prewired.primaryWiring.schemes.pop();
  const initial=pinIds(prewired,'west-IN1')[0];
  const rebuilt=compileStationTemplate(prewired,target,template);
  assert.equal(pinIds(rebuilt.directory,'west-T1')[1],initial);
  assert.deepEqual(wire(rebuilt.directory,'west-IN1'),wire(prewired,'west-IN1'));
  prewired.equipment.push(item(target,{code:'ES9',kind:'earthingSwitch'}));
  prewired.primaryWiring.devices.push({equipmentId:'west-ES9',kind:'earthingSwitch',
    terminals:[{number:1,name:'1',terminalId:'t1',nodeId:initial}]});
  assert.throws(()=>compileStationTemplate(prewired,target,template),/不能直接扩建/);
});
