import test from 'node:test';
import assert from 'node:assert/strict';
import {createEquipment,createArea,validateDirectory} from '../features/equipment/model.mjs';
import {makePrimaryDevice} from '../features/equipment/primary-wiring.mjs';
import {buildScheme,suggestScheme,compileScheme} from '../features/screens/scheme-compiler.mjs';
import {editScheme} from '../features/screens/scheme-versions.mjs';

const spec={stationId:'s',name:'青溪站',templateId:'single',version:1,first:101,feeders:[1,0],
  voltageV:110000,mediumV:35000,lowV:10000};
const build=options=>buildScheme({...spec,...options});
const all=scheme=>scheme.bays.flatMap(b=>b.devices);
const item=({code,kind})=>({...createEquipment('s'),equipmentId:code,name:code,code,category:kind});
function ready(options) {
  const draft=build(options);
  const directory={schemaVersion:1,projectId:'test',stations:['s','other'].map(stationId=>({
    stationId,name:stationId,code:stationId,description:''
  })),areas:[],equipment:all(draft).map(item)};
  return {directory,draft:suggestScheme(directory,draft)};
}
function compile(options) {
  const {draft,directory}=ready(options);
  const result=compileScheme(directory,draft);
  assert.deepEqual(result.issues,[]);
  return result;
}
const device=(directory,id)=>directory.primaryWiring.devices.find(d=>d.equipmentId===id);
const ids=(directory,id)=>[...device(directory,id).terminals].sort((a,b)=>a.number-b.number).map(t=>t.nodeId);
const node=(directory,id)=>directory.primaryWiring.nodes.find(n=>n.nodeId===id);
const buses=scheme=>scheme.bays.filter(b=>b.kind==='bus').map(b=>b.nodes[0].nodeId);

test('双母线共用一个出线中间点，PT、接地和三绕组按一次端子接线',()=>{
  const {directory,draft}=ready({templateId:'double',version:2,incoming:true,pt:true,earth:true,
    transformer:'threeWindingTransformer',feeders:[2,0],spares:[3,0],first:'001'});
  const original=structuredClone({directory,draft});
  const {directory:next,scheme,issues}=compileScheme(directory,draft);
  assert.deepEqual(issues,[]);
  assert.deepEqual({directory,draft},original);
  assert.deepEqual(validateDirectory(next),[]);
  assert.deepEqual(next.primaryWiring.schemes,[scheme]);
  assert.equal(scheme.instanceId,draft.instanceId);
  assert.equal(scheme.version,2);
  assert.equal(scheme.bays[0].spares,3);
  assert.deepEqual(scheme.bays.filter(b=>b.version===2).map(b=>b.name),['001','002']);
  const [a,b]=buses(scheme);
  assert.deepEqual(ids(next,'SEC'),[a,b]);
  const [middle,end]=ids(next,'QF001'),[end2,tail]=ids(next,'QS001L');
  assert.equal(end2,end);
  assert.notEqual(tail,end);
  assert.deepEqual(ids(next,'QS001'),[a,middle]);
  assert.deepEqual(ids(next,'QS001B'),[b,middle]);
  for (const [i,bus] of [[1,a],[2,b]]) {
    assert.equal(ids(next,'IN'+i)[1],bus);
    assert.deepEqual(ids(next,'FU'+i),[bus,...ids(next,'PT'+i)]);
    assert.deepEqual(ids(next,'ES'+i),[bus]);
    const pins=ids(next,'T'+i);
    assert.equal(pins[0],bus);
    assert.deepEqual(pins.map(id=>node(next,id).voltageV),[110000,35000,10000]);
  }
  assert.deepEqual(compileScheme(next,scheme).directory,next);
});

for (const templateId of ['innerBridge','outerBridge']) {
  test(templateId+' 按进线断路器两侧区分桥位，主变低压侧接母线',()=>{
    const {directory,scheme}=compile({templateId,feeders:[1,1],incoming:false,
      transformer:templateId==='innerBridge'?'transformer':'threeWindingTransformer'});
    const incoming=[ids(directory,'IN1'),ids(directory,'IN2')];
    assert.deepEqual(ids(directory,'BR'),incoming.map(pair=>pair[templateId==='innerBridge'?1:0]));
    for (const [i,bus] of buses(scheme).entries()) {
      const pins=ids(directory,'T'+(i+1));
      assert.equal(pins[0],incoming[i][1]);
      assert.equal(pins.at(-1),bus);
      assert.deepEqual(pins.map(id=>node(directory,id).voltageV),
        templateId==='innerBridge'?[110000,10000]:[110000,35000,10000]);
      assert.equal(ids(directory,'QS'+(101+i))[0],bus);
    }
  });
}

test('反向接线和非顺序的端子按实际编号接管，设备与端子标识不变',()=>{
  const options={templateId:'sectioned',feeders:[1,1],incoming:true};
  const {directory}=compile(options);
  delete directory.primaryWiring.schemes;
  for (const d of directory.primaryWiring.devices) {
    const [a,b]=d.terminals;
    [a.nodeId,b.nodeId]=[b.nodeId,a.nodeId];
    d.terminals.reverse();
  }
  const draft=build(options);
  assert.ok(all(suggestScheme(directory,draft)).every(d=>!d.equipmentId));
  for (const d of all(draft)) d.equipmentId=d.code;
  const before=structuredClone(directory);
  const {directory:next,scheme}=compileScheme(directory,draft);
  assert.deepEqual(directory,before);
  assert.deepEqual(next.primaryWiring.devices,before.primaryWiring.devices);
  assert.deepEqual(next.primaryWiring.nodes,before.primaryWiring.nodes);
  assert.deepEqual(ids(next,'SEC'),buses(scheme).reverse());
  assert.deepEqual(compileScheme(next,scheme).directory,next);
  for (const d of all(scheme)) assert.deepEqual(d.terminals.map(t=>t.nodeId),ids(next,d.equipmentId));
});

test('只升级选中的出线，保留量测槽、节点、端子和其他间隔，禁止静默降版',()=>{
  const {directory,draft}=ready({templateId:'double',feeders:[2,0]});
  const equipment=directory.equipment.find(d=>d.code==='QF101');
  equipment.slots=[{slotId:'current',allowedPointTypes:['analog'],required:false,name:'电流',unit:'A'}];
  equipment.pointBindings=[{bindingId:'b',slotId:'current',pointId:'p'}];
  const breaker=all(draft).find(d=>d.code==='QF101');
  breaker.slots=[{role:'current',slotId:'current'}];
  const old=compileScheme(directory,draft);
  const feeders=old.scheme.bays.filter(b=>b.kind==='feeder');
  const upgrade=editScheme(old.directory,old.scheme,{upgradeIds:new Set([feeders[0].bayId])});
  const extra=item(all(upgrade).find(d=>d.role==='lineIsolator'));
  old.directory.equipment.push(extra);
  delete all(upgrade).find(d=>d.equipmentId==='QF101').slots;
  const before=structuredClone(old);
  const {directory:next,scheme}=compileScheme(old.directory,suggestScheme(old.directory,upgrade));
  assert.deepEqual(old,before);
  assert.deepEqual(next.primaryWiring.devices.slice(0,-1),old.directory.primaryWiring.devices);
  assert.deepEqual(next.primaryWiring.nodes.slice(0,-1),old.directory.primaryWiring.nodes);
  assert.deepEqual(next.equipment,old.directory.equipment);
  assert.deepEqual(all(scheme).find(d=>d.equipmentId==='QF101').slots,breaker.slots);
  assert.equal(ids(next,'QS101L')[0],ids(next,'QF101')[1]);
  assert.equal(next.primaryWiring.schemes.length,1);
  assert.equal(scheme.instanceId,old.scheme.instanceId);
  const [one,two]=scheme.bays.filter(b=>b.kind==='feeder');
  assert.equal(one.bayId,feeders[0].bayId);
  assert.equal(one.version,2);
  assert.deepEqual(two,feeders[1]);
  assert.throws(()=>compileScheme(next,old.scheme),/降版/);
});

test('仅推荐本站同码同类的未接设备，跨站、重复、类型错误和跨间隔阻止编译',()=>{
  const options={feeders:[2,0]},draft=build(options);
  const {directory}=ready(options);
  const first=directory.equipment.find(d=>d.code==='QS101');
  directory.equipment.push({...first,equipmentId:'remote',stationId:'other'});
  first.code=' qs101 ';
  assert.equal(all(suggestScheme(directory,draft))[0].equipmentId,'QS101');
  const dup={...first,equipmentId:'dup'};
  directory.equipment.push(dup);
  assert.equal(all(suggestScheme(directory,draft))[0].equipmentId,'');
  directory.equipment.pop();
  const selected=suggestScheme(directory,draft);
  for (const [id,reason] of [['remote',/本站/],['QS102',/重复选择/],['QF101',/类型/]]) {
    all(selected)[0].equipmentId=id;
    assert.throws(()=>compileScheme(directory,selected),reason);
  }
  directory.areas=['left','right'].map(areaId=>({...createArea('s'),areaId,type:'bay'}));
  first.areaId='left';
  directory.equipment.find(d=>d.code==='QF101').areaId='right';
  assert.equal(all(suggestScheme(directory,draft))[0].equipmentId,'');
  all(selected)[0].equipmentId='QS101';
  assert.throws(()=>compileScheme(directory,selected),/分属不同间隔/);
});

test('保留同站同电压重名节点，提示但不隐式并接',()=>{
  const {directory,draft}=ready();
  const existing={nodeId:'old',name:'母线',kind:'busbar',stationId:'s',voltageV:spec.voltageV};
  directory.primaryWiring={schemaVersion:1,devices:[],nodes:[existing]};
  const {directory:next,scheme,issues}=compileScheme(directory,draft);
  assert.match(issues.join(''),/重名/);
  assert.notEqual(buses(scheme)[0],existing.nodeId);
  assert.deepEqual(node(next,'old'),existing);
  assert.equal(ids(next,'QS101')[0],buses(scheme)[0]);
});

test('禁止接管其他方案的设备、未经确认的断线和跨接线扩建',()=>{
  const {directory,scheme}=compile();
  assert.throws(()=>compileScheme(directory,{...scheme,instanceId:'copy'}),/其他方案/);
  const broken=structuredClone(directory);
  device(broken,'QF101').terminals[1].nodeId='';
  assert.throws(()=>compileScheme(broken,scheme),/接线差异/);
  const bayId=scheme.bays.find(b=>b.kind==='feeder').bayId;
  const proposal=editScheme(directory,scheme,{upgradeIds:new Set([bayId])});
  const line=makePrimaryDevice('line','feederLine');
  line.terminals[0].nodeId=ids(directory,'QF101')[1];
  directory.equipment.push(item({code:'line',kind:'feederLine'}),item({code:'QS101L',kind:'disconnector'}));
  directory.primaryWiring.devices.push(line,makePrimaryDevice('QS101L','disconnector'));
  const draft=suggestScheme(directory,proposal);
  assert.throws(()=>compileScheme(directory,draft),/不能直接扩建/);
  assert.deepEqual(ids(directory,'QS101L'),['','']);
});

test('拒绝非法容量、空方案、缺少主变的桥接及错误绕组顺序',()=>{
  assert.throws(()=>build({feeders:[0,0]}),/至少选择/);
  assert.throws(()=>build({spares:[52]}),/预留/);
  assert.throws(()=>build({templateId:'innerBridge',transformer:'none'}),/主变/);
  assert.throws(()=>build({transformer:'threeWindingTransformer',mediumV:10000}),/递减/);
  const {draft,directory}=ready({transformer:'threeWindingTransformer'});
  all(draft).find(d=>d.code==='T1').terminals.reverse();
  assert.throws(()=>compileScheme(directory,draft),/端子标识或接点/);
  const full=ready();
  full.directory.primaryWiring={schemaVersion:1,devices:[],nodes:Array.from({length:512},(_,i)=>({
    nodeId:'id'+i,name:'节点'+i,kind:'junction',stationId:'s',voltageV:10000
  }))};
  assert.throws(()=>compileScheme(full.directory,full.draft),/512/);
});

test('两段母线方向不明时拒绝猜测，不并联新增分段或进线断路器',()=>{
  const options={templateId:'sectioned',feeders:[0,0]};
  const {directory}=compile(options);
  delete directory.primaryWiring.schemes;
  const tie=build(options);
  all(tie)[0].equipmentId='SEC';
  assert.throws(()=>compileScheme(directory,tie),/方向不唯一/);
  const {directory:prior,scheme}=compile({...options,incoming:true});
  delete prior.primaryWiring.schemes;
  for (const target of ['SEC','IN1']) {
    const replacement=structuredClone(scheme);
    const d=all(replacement).find(d=>d.equipmentId===target);
    d.equipmentId='new'+target;
    d.terminals.forEach(t=>t.terminalId='');
    prior.equipment.push(item({code:d.equipmentId,kind:'breaker'}));
    assert.throws(()=>compileScheme(prior,replacement),/已有断路器|已有直连断路器/);
  }
});
