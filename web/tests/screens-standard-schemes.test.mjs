import test from 'node:test';
import assert from 'node:assert/strict';
import {compileStandard,recognizeStandard,suggestStandard} from '../features/screens/standard-schemes.mjs';
import {validateDirectory} from '../features/equipment/model.mjs';
import {makePrimaryDevice,emptyWiring} from '../features/equipment/primary-wiring.mjs';

const site='qx';
const entry=(id,category,code=id,stationId=site)=>({
  equipmentId:id,code,stationId,name:'设备 '+id,category,areaId:'',configurationStatus:'pending',
  description:'',slots:[],pointBindings:[],attributeDefinitions:[],attributeValues:[]
});
function catalogue(count=13) {
  const equipment=[entry('in1','breaker'),entry('in2','breaker'),entry('sec','breaker')];
  for (let i=101;i<101+count;i++) equipment.push(entry('qs'+i,'disconnector'),entry('qf'+i,'breaker'));
  return {schemaVersion:1,projectId:'p',stations:[site,'other'].map(stationId=>
    ({stationId,name:stationId,code:stationId,description:''})),areas:[],equipment};
}
const blank=(...sizes)=>({tieId:'',sections:sizes.map(size=>({nodeId:'',incoming:{equipmentId:''},
  feeders:Array.from({length:size},()=>({isolatorId:'',breakerId:''})),spares:0}))});
const compiled=(...sizes)=>{
  const d=catalogue();
  return compileStandard(d,site,suggestStandard(d,site,blank(...sizes)));
};
const device=(d,id)=>d.primaryWiring.devices.find(x=>x.equipmentId===id);
const node=(d,id)=>d.primaryWiring.nodes.find(x=>x.nodeId===id);
const connections=d=>new Map(d.primaryWiring.devices.map(item=>[item.equipmentId,
  [...item.terminals].sort((a,b)=>a.number-b.number).map(t=>t.nodeId)]));

test('two bus sections and 12 bays compile to the 54 explicit connections with no inferred supply',()=>{
  const directory=catalogue(),before=structuredClone(directory),input=blank(6,6);
  const suggested=suggestStandard(directory,site,input);
  const {directory:d,plan,issues}=compileStandard(directory,site,suggested);
  assert.deepEqual(input,blank(6,6));
  assert.deepEqual(directory,before);
  assert.deepEqual(issues,[]);
  assert.deepEqual(validateDirectory(d),[]);
  assert.equal(d.primaryWiring.nodes.length,28);
  assert.equal(d.primaryWiring.devices.length,27);
  const actual=connections(d);
  const [a,b]=plan.sections;
  assert.deepEqual(actual.get('sec'),[a.nodeId,b.nodeId]);
  assert.equal(node(d,a.nodeId).kind,'busbar');
  assert.equal(node(d,b.nodeId).voltageV,10000);
  assert(d.primaryWiring.nodes.every(n=>!n.electrical && n.stationId===site));
  let code=101;
  for (const [i,section] of plan.sections.entries()) {
    assert.deepEqual(actual.get('in'+(i+1)),[section.incoming.sourceId,section.nodeId]);
    for (const f of section.feeders) {
      assert.equal(f.number,String(code));
      assert.deepEqual(actual.get('qs'+code),[section.nodeId,f.middleId]);
      assert.deepEqual(actual.get('qf'+code),[f.middleId,f.endId]);
      code++;
    }
  }
  assert.equal(code,113);
  assert.equal(compileStandard(d,site,suggested).directory,d);
  const recognized=recognizeStandard(d,site);
  assert.deepEqual(recognized.sections,plan.sections);
  assert.equal(compileStandard(d,site,recognized).directory,d);
});

test('adding one whole bay keeps all prior IDs, unselected wiring, edits and attachment order',()=>{
  const {directory:d,plan}=compiled(6,6);
  node(d,plan.sections[0].nodeId).name='Ⅰ段（手工）';
  device(d,'qf102').terminals[0].name='上侧';
  const old=structuredClone(d);
  const input=recognizeStandard(d,site);
  input.sections[1].feeders.push({});
  const {directory:next,plan:expanded}=compileStandard(d,site,suggestStandard(d,site,input));
  assert.deepEqual(d,old);
  assert.equal(next.primaryWiring.devices.length,29);
  assert.equal(next.primaryWiring.nodes.length,30);
  assert.deepEqual(next.primaryWiring.devices.slice(0,27),old.primaryWiring.devices);
  assert.deepEqual(next.primaryWiring.nodes.slice(0,28),old.primaryWiring.nodes);
  const bay=expanded.sections[1].feeders.at(-1);
  assert.equal(bay.breakerId,'qf113');
  assert.deepEqual(connections(next).get('qs113'),[expanded.sections[1].nodeId,bay.middleId]);
  expanded.sections[0].feeders.splice(1,2);
  expanded.sections[1].feeders.reverse();
  expanded.sections[0].name='不应用重命名';
  const again=compileStandard(next,site,expanded);
  assert.equal(again.directory,next);
  assert.equal(again.plan.sections[0].name,'Ⅰ段（手工）');
  assert.equal(again.issues.length,1);
  assert.match(again.issues[0],/2 个设备接入/);
});

test('single bus, asymmetric sections, empty columns and optional incomers create no phantom devices',()=>{
  const d=catalogue();
  assert.equal(recognizeStandard(d,site),null);
  const input=blank(0);
  Object.assign(input.sections[0],{incoming:null,name:'配电母线',spares:6});
  const {directory:only}=compileStandard(d,site,input);
  assert.equal(only.primaryWiring.nodes.length,1);
  assert.equal(only.primaryWiring.devices.length,0);
  const recognized=recognizeStandard(only,site);
  assert.equal(recognized.sections[0].name,'配电母线');
  assert.equal(recognized.sections[0].incoming,null);
  assert.equal(recognized.sections[0].spares,0);
  const {directory:asym}=compiled(3,1);
  assert.deepEqual(recognizeStandard(asym,site).sections.map(s=>s.feeders.length),[3,1]);
  const single=compiled(3);
  assert.equal(single.plan.tieId,'');
  assert.equal(single.directory.primaryWiring.devices.length,7);
});

test('reversed physical terminals, unordered arrays, nonstandard IDs and unrelated equipment survive recognition',()=>{
  const {directory:d,plan}=compiled(2,1);
  for (const dev of d.primaryWiring.devices) {
    const [a,b]=dev.terminals;
    [a.nodeId,b.nodeId]=[b.nodeId,a.nodeId];
    dev.terminals.reverse();
  }
  d.equipment.find(e=>e.equipmentId==='qf102').code='出线二';
  d.primaryWiring.nodes.reverse();
  d.primaryWiring.nodes.push({nodeId:'h',name:'高压母线',voltageV:110000,kind:'busbar',stationId:site});
  d.equipment.push(entry('g','generator'));
  const generation=makePrimaryDevice('g','generator');
  generation.terminals[0].nodeId='h';
  d.primaryWiring.devices.push(generation);
  const original=structuredClone(d);
  assert.equal(compileStandard(d,site,plan).directory,d);
  const actual=recognizeStandard(d,site);
  assert.equal(actual.sections[0].nodeId,plan.sections[1].nodeId);
  assert.equal(actual.sections[0].incoming.equipmentId,'in2');
  assert.equal(actual.sections[0].feeders[0].isolatorId,'qs103');
  assert.equal(compileStandard(d,site,actual).directory,d);
  assert.deepEqual(d,original);
});

test('a partial model only fills provably open terminals with the original IDs and names',()=>{
  const {directory:d,plan}=compiled(2);
  const t=device(d,'qf102').terminals[0];
  const {terminalId}=t;
  t.nodeId='';
  t.name='进线侧';
  const {directory:complete}=compileStandard(d,site,plan);
  assert.deepEqual(device(complete,'qf102').terminals[0],{terminalId,number:1,name:'进线侧',nodeId:plan.sections[0].feeders[1].middleId});
  assert.equal(t.nodeId,'');
  const f=plan.sections[0].feeders[1];
  f.middleId='';f.endId='';
  device(d,'qs102').terminals[1].nodeId='';
  assert.throws(()=>compileStandard(d,site,plan),/方向不明确/);
});

test('an ambiguous supply, tie or internal branch cannot be selected silently',()=>{
  const {directory:d,plan}=compiled(1,1);
  const extra=makePrimaryDevice('qf103','breaker');
  d.primaryWiring.devices.push(extra);
  const [a,b]=plan.sections;
  extra.terminals[0].nodeId=a.nodeId;
  extra.terminals[1].nodeId=b.nodeId;
  assert.throws(()=>recognizeStandard(d,site),/唯一的分段/);
  extra.terminals[1].nodeId=a.incoming.sourceId;
  assert.throws(()=>recognizeStandard(d,site),/唯一识别进线/);
  extra.terminals[1].nodeId=a.feeders[0].middleId;
  assert.throws(()=>compileStandard(d,site,plan),/另有设备/);
  assert.throws(()=>recognizeStandard(d,site),/出线断路器/);
});

test('manual equipment, node and endpoint choices cannot retarget other bays, voltages or stations',()=>{
  const {directory:d,plan}=compiled(1,1);
  d.equipment.push(entry('foreign','breaker','qf999','other'));
  d.primaryWiring.nodes.push({nodeId:'high',kind:'busbar',voltageV:110000,stationId:site,name:'高压'});
  const check=(edit,pattern)=>{
    const candidate=structuredClone(plan);
    edit(candidate,candidate.sections[0],candidate.sections[1]);
    assert.throws(()=>compileStandard(d,site,candidate),pattern);
  };
  check((p)=>{p.tieId='foreign';},/本站/);
  check((p)=>{p.tieId='qs101';},/不是断路器/);
  check((p)=>{p.tieId='in1';},/重复选择设备/);
  check((p,a,b)=>{a.nodeId=b.nodeId;},/重复使用节点/);
  check((p,a)=>{a.nodeId='high';},/10 kV/);
  check((p,a,b)=>{[a.feeders,b.feeders]=[b.feeders,a.feeders];},/原接线冲突/);
  check((p,a,b)=>{a.feeders[0].endId=b.incoming.sourceId;},/重复使用节点/);
  check((p,a)=>{a.spares=-1;},/预留间隔/);
  check((p,a,b)=>{b.feeders[0].number=a.feeders[0].number;},/编号.*重复/);
  check((p,a)=>{a.feeders[0].number='abc';},/编号须/);
  check((p,a)=>{a.feeders[0].number='';},/编号须/);
  check(p=>{p.sections.pop();},/不设置分段开关/);
});

test('matching requires a unique normalized code, role, station and compatible bay assignment',()=>{
  const d=catalogue();
  d.equipment.push(entry('foreign','breaker','qf101','other'));
  d.equipment.find(e=>e.equipmentId==='qf101').code=' QF101 ';
  d.equipment.push(entry('duplicate','breaker','IN1'));
  d.equipment.find(e=>e.equipmentId==='qs102').category='breaker';
  const changed=d.equipment.find(e=>e.equipmentId==='qf102');
  changed.name='QF102';changed.code='';
  const input=blank(2);
  const s=suggestStandard(d,site,input).sections[0];
  assert.equal(s.incoming.equipmentId,'');
  assert.equal(s.feeders[0].breakerId,'qf101');
  assert.equal(s.feeders[1].breakerId,'');
  assert.equal(s.feeders[1].isolatorId,'');
  d.areas=[{areaId:'a',type:'bay'},{areaId:'b',type:'bay'}];
  d.equipment.find(e=>e.equipmentId==='qf101').areaId='a';
  d.equipment.find(e=>e.equipmentId==='qs101').areaId='b';
  const suggestion=suggestStandard(d,site,input).sections[0].feeders[0];
  assert.equal(suggestion.isolatorId,'');
  assert.equal(suggestion.breakerId,'');
  input.sections[0].incoming=null;
  input.sections[0].feeders=[{isolatorId:'qs101',breakerId:'qf101'}];
  assert.throws(()=>compileStandard(d,site,input),/分属不同间隔/);
});

test('explicit choices, shifted numbering, leading zeroes and devices with existing wiring are respected',()=>{
  const d=catalogue();
  const input=blank(2);
  input.sections[0].feeders[0].number='007';
  input.sections[0].feeders[1].breakerId='qf111';
  d.equipment.push(entry('b','breaker','QF007'),entry('q','disconnector','QS007'));
  const plan=suggestStandard(d,site,input,104);
  const [a,b]=plan.sections[0].feeders;
  assert.equal(a.breakerId,'b');assert.equal(a.isolatorId,'q');
  assert.equal(b.isolatorId,'');
  assert.equal(b.breakerId,'qf111');
  b.isolatorId='qs105';
  const wired=compileStandard(d,site,plan);
  assert(wired.issues.some(message=>message.includes('qf111')));
  assert.equal(wired.plan.sections[0].feeders[1].number,'105');
  assert.equal(suggestStandard(wired.directory,site,blank(1)).sections[0].incoming.equipmentId,'');
});

test('changing a role cannot silently parallel an existing tie, incomer or another bay',()=>{
  const {directory:d,plan}=compiled(1,1);
  assert.throws(()=>compileStandard(d,site,{...plan,tieId:'qf109'}),/已有分段/);
  const section=plan.sections[0];
  const previous=section.incoming;
  section.incoming={equipmentId:'qf109',sourceId:'',sourceName:'备用进线侧'};
  assert.throws(()=>compileStandard(d,site,plan),/第二路进线/);
  section.incoming=previous;
  const endId=section.feeders[0].endId;
  section.feeders=[{number:'109',isolatorId:'qs109',breakerId:'qf109',endId}];
  assert.throws(()=>compileStandard(d,site,plan),/其他断路器/);
  assert.equal(d.primaryWiring.devices.length,7);
});

test('duplicate names and whole directory capacity are checked before returning candidate wiring',()=>{
  const d=catalogue();
  d.primaryWiring=emptyWiring();
  d.primaryWiring.nodes.push({stationId:site,name:'母线',kind:'busbar',voltageV:10000,nodeId:'existing'});
  const plan=suggestStandard(d,site,blank(1));
  assert.throws(()=>compileStandard(d,site,plan),/重名/);
  plan.sections[0].nodeId='existing';
  for (let i=1;i<511;i++) d.primaryWiring.nodes.push({stationId:'other',name:'J'+i,kind:'junction',voltageV:10000,nodeId:'N'+i});
  assert.throws(()=>compileStandard(d,site,plan),/512/);
  assert.equal(d.primaryWiring.nodes.length,511);
  assert.equal(d.primaryWiring.devices.length,0);
});
