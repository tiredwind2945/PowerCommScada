import test from 'node:test';
import assert from 'node:assert/strict';
import {validateDirectory} from '../features/equipment/model.mjs';
import {primaryWiringErrors} from '../features/equipment/primary-wiring.mjs';

function fixture() {
  const stationId='s', equipmentId='d';
  const terminals=[{terminalId:'high',nodeId:'bus'},{terminalId:'low',nodeId:'end'}];
  const devices=[{equipmentId,role:'breaker',terminals,slots:[{role:'position',slotId:'signal'}]}];
  const bays=[
    {bayId:'f1',name:'出线',kind:'feeder',version:2,section:1,spares:0,nodes:[{role:'end',nodeId:'end'}],devices},
    {bayId:'b1',name:'母线',kind:'bus',version:1,section:0,spares:1,nodes:[{role:'bus',nodeId:'bus'}],devices:[]}
  ];
  return {schemaVersion:1,projectId:'p',areas:[],
    stations:[stationId,'other'].map(id=>({stationId:id,name:id,code:id,description:''})),
    equipment:[{stationId,equipmentId,areaId:'',name:'101',code:'101',category:'breaker',description:'',
      configurationStatus:'pending',attributeDefinitions:[],attributeValues:[],pointBindings:[],
      slots:['signal','extra'].map(slotId=>({slotId,name:slotId,allowedPointTypes:['single_point'],unit:'',required:true}))}],
    primaryWiring:{schemaVersion:1,
      nodes:['bus','end','aux'].map(nodeId=>({stationId,nodeId,name:nodeId,kind:nodeId==='bus'?'busbar':'junction',voltageV:10000})),
      devices:[{equipmentId,kind:'breaker',terminals:terminals.map((t,i)=>({...t,number:i+1,name:t.terminalId}))}],
      schemes:[{schemaVersion:1,instanceId:'plan',stationId,templateId:'double',version:2,name:'双母线',bays}]}
  };
}

test('方案快照允许跨间隔端子、跨实例共享母线和手工改线，兼容缺省及空数组',()=>{
  const directory=fixture(),w=directory.primaryWiring;
  const s=w.schemes[0],d=s.bays[0].devices[0];
  w.schemes.push({...s,instanceId:'other',version:1,bays:[structuredClone(s.bays[1])]});
  assert.deepEqual(validateDirectory(directory),[]);
  w.devices[0].terminals[1].nodeId='aux';
  assert.deepEqual(validateDirectory(directory),[]);
  w.devices[0].terminals[1].nodeId='';
  d.slots=[];
  assert.deepEqual(validateDirectory(directory),[]);
  delete d.slots;
  assert.deepEqual(validateDirectory(directory),[]);
  w.schemes=[];
  assert.deepEqual(validateDirectory(directory),[]);
  delete w.schemes;
  assert.deepEqual(validateDirectory(directory),[]);
});

function reject(...mutations) {
  for (const mutate of mutations) {
    const directory=fixture(),w=directory.primaryWiring,s=w.schemes[0],b=s.bays[0],d=b.devices[0];
    mutate({directory,w,s,b,d});
    assert.ok(primaryWiringErrors(directory).length, String(mutate));
    assert.ok(validateDirectory(directory).length, String(mutate));
  }
}

test('方案及间隔校验结构、枚举、版本和容量',()=>reject(
  ({w})=>w.schemes=null,({w})=>w.schemes=[null],({w})=>w.schemes=[{}],
  ({s})=>s.schemaVersion=2,({s})=>s.version=1,({s})=>s.instanceId='bad id',
  ({s})=>s.templateId='unknown',({s})=>s.name=' ',({s})=>s.name='a\n',({s})=>s.unknown=true,
  ({s})=>s.bays=[],({s})=>s.bays=[null],({b})=>b.kind='unknown',({b})=>b.bayId='b1',
  ({b})=>b.version=3,({b})=>b.section=true,({b})=>b.spares=52,({b})=>b.spares=1.5,
  ({b})=>delete b.spares,({b})=>b.nodes=null,({b})=>b.devices=[null],
  ({b})=>b.nodes[0].name='unknown',({d})=>d.kind='breaker',({d})=>d.terminals[0].extra=true,
  ({d})=>d.slots[0].pointId='direct',({d})=>d.slots=null,
  ({w,s})=>w.schemes=Array.from({length:65},(_,i)=>({...s,instanceId:'plan'+i,version:1,bays:[s.bays[1]]})),
  ({s,b})=>s.bays=Array.from({length:257},(_,i)=>({...b,bayId:'f'+i,nodes:[],devices:[]}))
));

test('方案只能使用本站一次设备、方案所属节点、完整端子和本设备量测槽',()=>reject(
  ({w,s})=>w.schemes.push({...s,version:1,bays:[s.bays[1]]}),
  ({w,s})=>w.schemes.push({...s,instanceId:'second'}),
  ({s})=>s.stationId='other',({s})=>s.stationId='missing',({w})=>w.devices=[],
  ({w,directory})=>{w.nodes.forEach(n=>n.stationId='other');directory.equipment[0].stationId='other';},
  ({w,directory})=>{w.devices[0].terminals.forEach(t=>t.nodeId='');directory.equipment[0].stationId='other';},
  ({b})=>b.nodes.push({role:'end',nodeId:'aux'}),({b})=>b.nodes.push({role:'tap',nodeId:'bus'}),
  ({b})=>b.nodes[0].nodeId='missing',({b})=>b.nodes[0].role='invalid role',
  ({b,d})=>b.devices.push({...d,role:'other'}),({d})=>d.role='',({d})=>d.equipmentId='missing',
  ({d})=>d.terminals.pop(),({d})=>d.terminals[1].terminalId='unknown',({d})=>d.terminals[1].terminalId='high',
  ({d})=>d.terminals[1].nodeId='aux',({d})=>d.terminals[1].nodeId='bus',({d})=>d.terminals[1].nodeId='',
  ({d})=>d.slots[0].role='other',({d})=>d.slots[0].slotId='missing',
  ({d})=>d.slots.push({role:'current',slotId:'signal'}),({d})=>d.slots.push({role:'position',slotId:'extra'})
));
