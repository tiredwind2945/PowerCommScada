import test from 'node:test';
import assert from 'node:assert/strict';
import {createEquipment,validateDirectory} from '../features/equipment/model.mjs';
import {createScene,validateScene} from '../features/screens/model.mjs';
import {buildScheme,suggestScheme} from '../features/screens/scheme-compiler.mjs';
import {adoptStandard,schemeDevices,editScheme,schemeDrift} from '../features/screens/scheme-versions.mjs';
import {previewScheme,reviewMeasured} from '../features/screens/scheme-review.mjs';
import {pointTargets,pointDefaults,schemeMatches,bulkPointChoices,withStandardPoints} from '../features/screens/standard-points.mjs';
import {compareGraphs} from '../features/screens/graph-compare.mjs';
import {prepareStation,selectStation} from '../features/screens/station-plan.mjs';
import {auditStation} from '../features/screens/station-audit.mjs';

const projectId='review',stationId='s';
const blank=()=>createScene(projectId,'main','主接线');
const bays=scheme=>scheme.bays.filter(b=>b.kind==='feeder');
const graph=({scene,candidate:directory})=>({projectId,directory,screens:[{scene}]});
function model(options={}) {
  const spec={stationId,templateId:'double',voltageV:110000,incoming:true,feeders:[2,0],...options};
  const equipment=schemeDevices(buildScheme({...spec,version:2})).map(({code,kind})=>({
    ...createEquipment(stationId),equipmentId:code,name:code,code,category:kind
  }));
  const directory={schemaVersion:1,projectId,stations:[{stationId,name:'青溪站',code:'qx',description:''}],areas:[],equipment};
  const draft=buildScheme(spec);
  const preview=()=>previewScheme({stationId,directory,scene:blank(),draft:suggestScheme(directory,draft)});
  return {directory,preview};
}
function reopen({scene,candidate:directory,scheme:previous},options={}) {
  const source=options.resolve?schemeDrift(directory,previous).updated:previous;
  const draft=suggestScheme(directory,editScheme(directory,source,options));
  return previewScheme({stationId,directory,scene,previous,draft,resolve:options.resolve});
}

test('方案版本、间隔、端子和画面一同预览，选择升级后保留旧标识，重复生成无变化',()=>{
  const first=model().preview(),saved=structuredClone(first);
  const [one,two]=bays(first.scheme);
  const next=reopen(first,{upgradeIds:new Set([one.bayId])});
  assert.deepEqual(first,saved);
  assert.equal(next.scheme.instanceId,first.scheme.instanceId);
  assert.deepEqual(bays(next.scheme).map(b=>b.version),[2,1]);
  assert.deepEqual(bays(next.scheme)[1],two);
  assert.deepEqual(next.versions.map(r=>r.action),['方案变更','升级间隔']);
  assert.equal(next.versions[1].elementId,next.connections.find(c=>c.id==='QS101L').elementId);
  assert.deepEqual(next.connections.filter(c=>c.changed).map(c=>c.id),['QS101L']);
  assert.equal(validateScene(next.scene).length,0);
  assert.deepEqual(validateDirectory(next.candidate),[]);
  const changes=compareGraphs(graph(first),graph(next)).rows;
  assert.equal(changes.filter(c=>c.kind==='标准间隔').length,1);
  assert.match(changes.find(c=>c.kind==='接线方案').details[0],/v1.*v2/);
  assert.match(changes.find(c=>c.kind==='标准间隔').details[0],/QS101L/);
  const same=reopen(next);
  assert.deepEqual(same.versions,[]);
  assert.ok(!same.changed && !same.joint);
  assert.deepEqual(same.scene,next.scene);
  const last=reopen(next,{upgradeIds:new Set([two.bayId])});
  assert.deepEqual(last.versions.map(c=>c.action),['升级间隔']);
  assert.deepEqual(bays(last.scheme).map(b=>b.version),[2,2]);
  assert.throws(()=>reopen(next,{upgradeIds:new Set([one.bayId])}),/不支持/);
});

test('旧版 10 kV 分段识别保留端子和回路，命名与解除关联只更新目录并参与联合操作',()=>{
  const first=model({templateId:'sectioned',voltageV:10000,feeders:[2,1]}).preview();
  const directory=structuredClone(first.candidate);
  delete directory.primaryWiring.schemes;
  const scene=first.scene;
  const adopted=adoptStandard(directory,stationId,scene,'旧主接线');
  assert.deepEqual(bays(adopted).map(b=>b.name),['101','102','103']);
  const saved=previewScheme({directory,stationId,scene,draft:editScheme(directory,adopted)});
  assert.equal(saved.joint,true);
  assert.equal(saved.changed,false);
  assert.deepEqual(saved.scene,scene);
  assert.deepEqual(saved.candidate.primaryWiring.devices,directory.primaryWiring.devices);
  const named=reopen(saved,{name:'二期主接线'});
  assert.deepEqual(named.versions.map(row=>row.action),['方案变更']);
  const detached=previewScheme({stationId,directory:named.candidate,scene,previous:named.scheme,detach:true});
  assert.deepEqual(detached.candidate.primaryWiring,{...directory.primaryWiring,schemes:[]});
  assert.deepEqual(detached.scene,scene);
  assert.deepEqual(detached.versions.map(c=>c.action),['解除方案']);
  const source={base:{directory:named.candidate,rowVersion:'4'},records:[{scene,rowVersion:'2'}],points:new Map()};
  const plan=prepareStation(source,stationId,{kind:'standard',candidate:detached.candidate,local:scene,
    merged:detached.scene,standardChanges:detached.versions});
  const selection=selectStation(plan);
  assert.deepEqual(selection.blockers,[]);
  assert.equal(selection.ready,true);
  assert.deepEqual(selection.updated.map(p=>p.scene),[scene]);
  assert.throws(()=>previewScheme({stationId,directory:named.candidate,scene,previous:saved.scheme,detach:true}),/变化/);
});

test('一次端子独立换点需要明确认可，节点拆分、断开和线路侧外接均阻止升级',()=>{
  const first=model().preview(),{candidate,scheme}=first,w=candidate.primaryWiring;
  const pin=(id,n)=>w.devices.find(d=>d.equipmentId===id).terminals[n-1];
  const end=pin('QF101',2).nodeId;
  const original=w.nodes.find(n=>n.nodeId===end);
  w.nodes.push({...original,nodeId:'other',name:'替换接点'});
  pin('QF101',2).nodeId='other';
  const drift=schemeDrift(candidate,scheme);
  assert.ok(drift.updated && !drift.conflict);
  assert.match(drift.changes[0].detail,/替换接点/);
  assert.ok(auditStation([],candidate,stationId).issues.some(i=>i.code==='schemeDrift'));
  assert.throws(()=>reopen(first),/确认现有接线/);
  const resolved=reopen({...first,scene:blank()},{resolve:true});
  assert.deepEqual(schemeDrift(resolved.candidate,resolved.scheme).changes,[]);
  assert.equal(resolved.candidate.primaryWiring.devices.find(d=>d.equipmentId==='QF101').terminals[1].nodeId,'other');
  assert.equal(resolved.versions[0].action,'更新间隔');
  pin('QF101',2).nodeId=end;
  pin('QS101B',2).nodeId='other';
  assert.match(schemeDrift(candidate,scheme).conflict,/拆分/);
  pin('QS101B',2).nodeId='';
  assert.match(schemeDrift(candidate,scheme).conflict,/断开/);
  const live=model().preview(),upgradeIds=new Set([bays(live.scheme)[0].bayId]);
  const id=bays(live.scheme)[0].nodes.find(n=>n.role==='end').nodeId;
  const anchor=live.scene.elements.find(e=>e.primaryRef?.role==='node' && e.primaryRef.nodeId===id);
  live.scene.elements.push({kind:'wire',startAnchor:{elementId:anchor.id,terminal:1}});
  assert.throws(()=>reopen(live,{upgradeIds}),/手工接线/);
});

test('双母线两把隔离与新增线路隔离纳入配点，确认的槽随间隔升级，采集来源留在图面',()=>{
  const {directory,preview}=model();
  const device=directory.equipment.find(e=>e.equipmentId==='QF101');
  device.slots=[{slotId:'amp',name:'电流',allowedPointTypes:['analog'],required:true,unit:'A'}];
  device.pointBindings=[{bindingId:'bind',slotId:'amp',pointId:'real-point'}];
  const points=new Map([['real-point',{pointId:'real-point',type:'analog',unit:'A',name:'电流',nodes:['east']} ]]);
  const first=preview(),targets=pointTargets(first),config=pointDefaults(targets);
  assert.equal(targets.filter(t=>t.scope==='isolator').length,4);
  const rows=schemeMatches(first,stationId,targets,config,points);
  config.choices=bulkPointChoices(rows,config.choices);
  const selected=reviewMeasured(directory,withStandardPoints(first,stationId,config,points));
  const slot=s=>schemeDevices(s).find(d=>d.equipmentId==='QF101').slots;
  assert.deepEqual(slot(selected.scheme),[{slotId:'amp',role:'current'}]);
  assert.doesNotMatch(JSON.stringify(selected.scheme),/real-point|east/);
  const updated=reopen(selected,{upgradeIds:new Set([bays(first.scheme)[0].bayId])});
  assert.deepEqual(slot(updated.scheme),slot(selected.scheme));
  assert.equal(pointTargets(updated).filter(t=>t.scope==='isolator').length,5);
  assert.deepEqual(updated.scene.elements.find(e=>e.binding).binding,selected.scene.elements.find(e=>e.binding).binding);
});

test('纳管旧图并直接升级也要保护已有手工线路，已纳管的设备不能重复建方案',()=>{
  const {scene,candidate,scheme}=model({templateId:'single',voltageV:10000}).preview();
  assert.throws(()=>adoptStandard(candidate,stationId,scene),/已有方案/);
  const directory=structuredClone(candidate);
  delete directory.primaryWiring.schemes;
  const old=adoptStandard(directory,stationId,scene);
  const draft=suggestScheme(directory,editScheme(directory,old,{upgradeIds:new Set([bays(old)[0].bayId])}));
  const end=bays(scheme)[0].nodes.find(n=>n.role==='end').nodeId;
  const anchor=scene.elements.find(e=>e.primaryRef?.role==='node' && e.primaryRef.nodeId===end);
  scene.elements.push({kind:'wire',endAnchor:{elementId:anchor.id,terminal:1}});
  assert.throws(()=>previewScheme({directory,scene,draft,stationId}),/手工接线/);
});

test('复用方案只匹配同一设备的已确认槽，仍需核对来源，槽用途变化不得回退到其他同名槽',()=>{
  const {directory,preview}=model();
  const device=directory.equipment.find(e=>e.equipmentId==='QF101');
  const points=new Map();
  for (const slotId of ['amp','aux']) {
    const pointId='point-'+slotId;
    device.slots.push({slotId,name:'电流',allowedPointTypes:['analog'],required:true,unit:'A'});
    device.pointBindings.push({bindingId:'bind-'+slotId,slotId,pointId});
    points.set(pointId,{pointId,type:'analog',unit:'A',name:'电流',nodes:['east']});
  }
  const first=preview();
  const targets=pointTargets(first),config=pointDefaults(targets);
  const row=()=>schemeMatches(first,stationId,targets,config,points).find(r=>r.key==='QF101/current');
  assert.equal(row().status,'choose');
  const member=schemeDevices(first.scheme).find(d=>d.equipmentId==='QF101');
  member.slots=[{role:'current',slotId:'amp'}];
  assert.equal(row().assignment.slotId,'amp');
  points.get('point-amp').nodes.push('west');
  assert.equal(row().status,'choose');
  assert.equal(row().options.length,2);
  device.slots[0].name='辅助';
  assert.equal(row().status,'conflict');
  assert.equal(row().options.length,0);
});
