import test from 'node:test';
import assert from 'node:assert/strict';
import {createEquipment,createArea} from '../features/equipment/model.mjs';
import {sceneNavigationItems,validateScene} from '../features/screens/model.mjs';
import {ports,reciprocal} from '../features/screens/electrical-model.mjs';
import {resolveComposition} from '../features/screens/scene-composition.mjs';
import {buildPowerNetwork} from '../features/screens/power-network.mjs';
import {auditStation} from '../features/screens/station-audit.mjs';
import {reversePrimary} from '../features/screens/primary-reverse.mjs';
import {buildScheme,suggestScheme,compileScheme} from '../features/screens/scheme-compiler.mjs';
import {schemeDevices} from '../features/screens/scheme-versions.mjs';
import {planSchemeDrawing} from '../features/screens/scheme-layout.mjs';
import {parallelBusCrossings} from '../features/screens/scheme-crossings.mjs';
import {placeStandardMeasurements} from '../features/screens/standard-measurements.mjs';
import {splitStation,validateSplitSheets} from '../features/screens/station-split.mjs';

const stationId='s';
const blank=()=>({schemaVersion:1,projectId:'p',stations:[{stationId,code:'s',name:'青溪站',description:''}],areas:[],equipment:[]});
const connect=(draft,from,to)=>{
  const id=from.nodeId;
  from.nodeId=to.nodeId;
  for (const d of schemeDevices(draft)) for (const t of d.terminals) if (t.nodeId===id) t.nodeId=to.nodeId;
};
function add(directory,options={},adjust=()=>{}) {
  const draft=buildScheme({stationId,templateId:'single',feeders:[2,0],first:101,voltageV:10000,...options});
  adjust(draft);
  const prefix=directory.primaryWiring?'B'+directory.primaryWiring.schemes.length+'-':'';
  const equipment=schemeDevices(draft).map(d=>{
    d.code=prefix+d.code;
    return {...createEquipment(stationId),code:d.code,name:d.code,equipmentId:d.code,category:d.kind};
  });
  const next={...directory,equipment:[...directory.equipment,...equipment]};
  return compileScheme(next,suggestScheme(next,draft)).directory;
}
const split=(directory,options={})=>splitStation(directory,directory.primaryWiring.schemes,options);
const documents=sheets=>sheets.map(({scene})=>({scene,revisionId:'draft',revisionRowVersion:'4'}));
const measure=(sheet,roles={current:'A',power:'kW',reactive:'kvar',voltage:'kV'})=>{
  const assignments=sheet.scene.elements.filter(e=>e.kind==='breaker').flatMap(({equipmentId})=>
    Object.entries(roles).map(([role,unit])=>({equipmentId,role,slotId:'slot-'+role,binding:{
      pointId:equipmentId+'-'+role,nodeId:'src',unit,property:'value',decimals:2,states:[]
    }})));
  return {...sheet,scene:placeStandardMeasurements(sheet.scene,sheet.plan,assignments).scene};
};

for (const templateId of ['single','sectioned','double','innerBridge','outerBridge']) {
  test(templateId+' 拆图保留所有接点和设备，量测、反向建模、互指和运行拓扑均可用',async()=>{
    const second=!['single','double'].includes(templateId);
    const directory=add(blank(),{templateId,incoming:true,pt:true,earth:true,
      transformer:'threeWindingTransformer',version:2,voltageV:110000,feeders:[3,second?2:0]});
    const saved=structuredClone(directory),{devices,nodes}=directory.primaryWiring;
    const {sheets,links,connected,nodeCount,deviceCount}=split(directory,{maxFeeders:2,screenIds:['overview']});
    assert.deepEqual(directory,saved);
    assert.equal(sheets.length,second?4:3);
    assert.equal(sheets[0].scene.screenId,'overview');
    assert.equal(sheets[0].kind,'overview');
    assert.equal(deviceCount,devices.length);
    assert.equal(nodeCount,nodes.length);
    assert.equal(connected,devices.flatMap(d=>d.terminals).length);
    assert.equal(links.length,templateId==='double'?4:sheets.length-1);
    const records=documents(sheets);
    const coverage=auditStation(records,directory,stationId).coverage;
    assert.deepEqual(coverage,{devices:deviceCount,deviceCount,nodes:nodeCount,nodeCount,leads:connected,leadCount:connected});
    const network=buildPowerNetwork(records,directory);
    assert.deepEqual(network.issues,[]);
    assert.deepEqual(buildPowerNetwork(records).issues,[]);
    assert.equal(network.items.filter(i=>i.equipmentId).length,deviceCount);
    for (const {scene} of sheets) {
      assert.deepEqual(validateScene(scene),[]);
      const reverse=reversePrimary(scene,directory,stationId);
      assert.deepEqual(reverse.issues,[]);
      assert.deepEqual(reverse.wiring,directory.primaryWiring);
      assert.equal(sceneNavigationItems(scene).length,sheets.length-1);
      for (const port of ports(scene)) {
        const peer=records.find(d=>d.scene.screenId===port.linkScreenId);
        assert(reciprocal(scene,port,peer.scene));
        assert.equal(port.electrical.voltageV,templateId.endsWith('Bridge')?10000:110000);
      }
    }
    for (const page of sheets.slice(1)) {
      assert.equal(page.kind,'feeders');
      assert.equal(page.plan.tieId,undefined);
      const count=page.plan.sections[0].feeders.length;
      assert.equal(parallelBusCrossings(page.scene.elements).size,templateId==='double'?count:0);
    }
    const measured=sheets.map(s=>measure(s));
    validateSplitSheets(measured);
    const docs=documents(measured);
    const composition=await resolveComposition(docs.at(-1),{get:async id=>docs.find(d=>d.scene.screenId===id)});
    assert.equal(composition.documents.length,sheets.length);
    assert.equal(composition.points,devices.filter(d=>d.kind==='breaker').length*4);
  });
}

test('方案间共享母线按真实节点复用，不按重名节点或相同电压误接',()=>{
  const first=add(blank(),{name:'站用一',feeders:[2,0]});
  const left=first.primaryWiring.schemes[0].bays[0].nodes[0];
  const second=add(first,{name:'站用二',first:201},d=>connect(d,d.bays[0].nodes[0],left));
  const {sheets,links}=split(second);
  assert.deepEqual(sheets.map(s=>s.kind),['overview','main','feeders','main','feeders']);
  assert.equal(sheets[0].scheme,null);
  assert.deepEqual(links.map(l=>l.nodeId),[left.nodeId,left.nodeId,left.nodeId]);
  assert.deepEqual(buildPowerNetwork(documents(sheets),second).issues,[]);
  const independent=split(add(first,{name:'站用二',first:201}));
  assert.equal(independent.links.length,2);
  assert.notEqual(independent.links[0].nodeId,independent.links[1].nodeId);
});

test('主变低压侧与两个进线方案共享接点时端口连续，主变高压侧不接入该链',()=>{
  const directory=add(blank(),{name:'高压',voltageV:110000,transformer:'threeWindingTransformer',feeders:[0,0]});
  let current=directory;
  const low=directory.primaryWiring.schemes[0].bays.find(b=>b.kind==='transformer').nodes.find(n=>n.role==='low');
  for (const n of [1,2]) {
    current=add(current,{incoming:true,first:100*n+1});
    const w=current.primaryWiring,scheme=w.schemes.at(-1);
    const source=scheme.bays.find(b=>b.kind==='incoming').nodes[0];
    w.nodes=w.nodes.filter(n=>n.nodeId!==source.nodeId);
    for (const device of w.devices) for (const t of device.terminals) if (t.nodeId===source.nodeId) t.nodeId=low.nodeId;
    connect(scheme,source,low);
  }
  const {sheets,links}=split(current);
  assert.equal(links.filter(l=>l.nodeId===low.nodeId).length,2);
  assert(links.every(l=>l.voltageV===10000));
  assert.deepEqual(buildPowerNetwork(documents(sheets),current).issues,[]);
  validateSplitSheets(sheets.map(s=>measure(s)));
});

test('分区以间隔上级为界，混合版本保留原出线顺序和末端隔离开关',()=>{
  const directory=add(blank(),{feeders:[4,0]},draft=>{
    const f=draft.bays.find(b=>b.kind==='feeder');
    const other=buildScheme({stationId,templateId:'single',voltageV:10000,feeders:[1,0],version:2});
    connect(other,other.bays[0].nodes[0],draft.bays[0].nodes[0]);
    draft.bays[draft.bays.indexOf(f)]=other.bays.at(-1);
    draft.version=2;
  });
  for (const id of ['东','西']) {
    const zone={...createArea(stationId),areaId:id==='东'?'east':'west',name:id+'区'};
    directory.areas.push(zone);
    for (const n of id==='东'?[101,102]:[103,104]) {
      const bay={...createArea(stationId,zone.areaId),areaId:'bay'+n,type:'bay'};
      directory.areas.push(bay);
      for (const d of directory.equipment) if (d.code.includes(String(n))) d.areaId=bay.areaId;
    }
  }
  const {sheets}=split(directory);
  assert.equal(sheets.length,3);
  assert.match(sheets[1].title,/东区.*101～102/);
  assert.match(sheets[2].title,/西区.*103～104/);
  assert.equal(sheets[1].plan.sections[0].feeders[0].lineIsolatorId,'QS101L');
  assert.equal(sheets[1].plan.sections[0].feeders[1].lineIsolatorId,undefined);
});

test('局部布局不依赖可容纳全站的单图，页数、连通分量及合计订阅分别限额',()=>{
  const directory=add(blank(),{feeders:[51,16],templateId:'sectioned',version:1});
  const {sheets}=split(directory,{maxFeeders:51});
  assert.equal(sheets.length,4);
  assert.deepEqual(sheets.slice(1).map(s=>s.plan.sections[0].feeders.length),[49,2,16]);
  assert.throws(()=>planSchemeDrawing(sheets[0].scene,directory,directory.primaryWiring.schemes[0]),/10000/);
  assert.throws(()=>validateSplitSheets(sheets.map(s=>measure(s))),/256/);
  assert.throws(()=>split(directory,{maxFeeders:6}),/9 张/);
  assert.throws(()=>split(directory,{maxFeeders:2}),/16 张/);
  assert.throws(()=>split(directory,{maxFeeders:0}),/每图/);
  assert.throws(()=>split(directory,{maxFeeders:10,screenIds:['same','same']}),/重复/);
});

test('阻止同电压端口交换、遗漏对端及已有方案接线漂移',()=>{
  const directory=add(blank(),{templateId:'double'});
  const {sheets}=split(directory);
  const [root,child]=sheets;
  assert.throws(()=>validateSplitSheets([root]),/导航|端口/);
  const [a,b]=ports(root.scene),[x,y]=ports(child.scene);
  a.electrical.peerId=y.id;
  y.electrical.peerId=a.id;
  b.electrical.peerId=x.id;
  x.electrical.peerId=b.id;
  assert(reciprocal(root.scene,a,child.scene));
  assert.throws(()=>validateSplitSheets(sheets),/同一一次节点/);
  directory.primaryWiring.devices[0].terminals[0].nodeId='';
  assert.throws(()=>split(directory),/接线已变化/);
});

test('双母线 48 回拆成 9 张图、16 对端口，预留列仅在最后一页分配',()=>{
  const directory=add(blank(),{templateId:'double',feeders:[48,0],version:2,spares:[1,2]});
  const {sheets,links}=split(directory);
  assert.equal(sheets.length,9);
  assert.equal(links.length,16);
  assert.equal(ports(sheets[0].scene).length,16);
  assert.deepEqual(sheets.slice(1).map(s=>s.plan.sections[0].spares),[0,0,0,0,0,0,0,3]);
  assert.deepEqual(buildPowerNetwork(documents(sheets),directory).issues,[]);
  assert.throws(()=>split(directory,{maxFeeders:5}),/16 个跨图端口/);
  const limited=split(directory,{maxFeeders:51});
  assert.equal(limited.sheets.length,3);
  assert(limited.issues.some(message=>message.includes('预留列')));
  assert.equal(directory.primaryWiring.schemes[0].bays[0].spares,1);
});
