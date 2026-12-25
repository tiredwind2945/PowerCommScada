import {validateDirectory} from '../equipment/model.mjs';
import {semanticEqual} from './common-selection-value.mjs';
import {compileScheme} from './scheme-compiler.mjs';
import {planSchemeDrawing,schemePointPlan} from './scheme-layout.mjs';
import {schemeDevices,replaceScheme,withSchemeSlots,versionChanges,schemeDrift} from './scheme-versions.mjs';
import {connectionRows} from './standard-editor.mjs';

function protectEnds(scene,directory,scheme) {
  const endpoints=new Map();
  const prior=new Map(directory.primaryWiring?.devices.map(d=>[d.equipmentId,d]));
  for (const b of scheme.bays) {
    if (b.kind!=='feeder' || b.version!==2) continue;
    const id=b.nodes.find(n=>n.role==='end').nodeId;
    const line=b.devices.find(d=>d.role==='lineIsolator');
    if (!prior.get(line.equipmentId)?.terminals.some(t=>t.nodeId===id)) endpoints.set(id,b.name);
  }
  if (!endpoints.size) return;
  const anchors=new Map(scene.elements.filter(e=>e.primaryRef?.role==='node' && endpoints.has(e.primaryRef.nodeId))
    .map(e=>[e.id,endpoints.get(e.primaryRef.nodeId)]));
  for (const wire of scene.elements) {
    if (wire.kind!=='wire' || wire.primaryRef) continue;
    const name=anchors.get(wire.startAnchor?.elementId) || anchors.get(wire.endAnchor?.elementId);
    if (name) throw Error(name+' 回线路侧已有手工接线，请先核对或保留此间隔原版本。');
  }
}

export function reviewMeasured(directory,result) {
  const scheme=withSchemeSlots(result.scheme,result.scene,result.candidate);
  const candidate=replaceScheme(result.candidate,scheme);
  const invalid=validateDirectory(candidate)[0];
  if (invalid) throw Error(invalid);
  const symbol=new Map(result.connections.map(c=>[c.id,c.elementId]));
  const versions=versionChanges(result.previous,scheme,candidate).map(row=>{
    const bay=scheme.bays.find(b=>b.bayId===row.bayId);
    const device=bay?.devices.find(d=>d.role==='lineIsolator') || bay?.devices[0];
    return {...row,elementId:symbol.get(device?.equipmentId)};
  });
  return {...result,scheme,candidate,versions,joint:!semanticEqual(directory,candidate)};
}

export function previewScheme({directory,stationId,scene,draft,previous,mode='append',layers,resolve=false,detach=false}) {
  let working=directory,baseline=previous;
  if (previous) {
    const w=directory.primaryWiring;
    const actual=w?.schemes?.find(s=>s.instanceId===previous.instanceId);
    if (previous.stationId!==stationId || !semanticEqual(actual,previous)) throw Error('方案已变化，请重新读取。');
    if (detach) {
      const schemes=w.schemes.filter(s=>s.instanceId!==previous.instanceId);
      const candidate={...directory,primaryWiring:{...w,schemes}};
      return {candidate,scene,previous,joint:true,changed:false,versions:versionChanges(previous,null),
        issues:['仅解除版本关联，保留一次模型、设备、画面和测点绑定。'],changes:[],connections:[],
        deviceCount:0,nodeCount:0,connected:0};
    }
    const drift=schemeDrift(directory,previous);
    if (drift.changes.length) {
      if (!resolve || !drift.updated) throw Error(drift.conflict || '请先确认一次接线差异。');
      baseline=drift.updated;
      working=replaceScheme(directory,baseline);
    }
    if (draft.instanceId!==previous.instanceId) throw Error('待更新的方案实例不一致。');
  }
  if (draft.stationId!==stationId) throw Error('待生成方案与本站不一致。');
  const compiled=compileScheme(working,draft);
  const {scheme,directory:candidate}=compiled;
  protectEnds(scene,directory,scheme);
  const output=planSchemeDrawing(scene,candidate,scheme,{layers,mode,previous:baseline});
  const ids=schemeDevices(scheme).map(d=>d.equipmentId);
  const connections=connectionRows(directory,candidate,stationId,output.scene,ids);
  return reviewMeasured(directory,{...output,scheme,previous,plan:schemePointPlan(scheme),candidate,connections,
    issues:[...compiled.issues,...output.issues],changed:!semanticEqual(scene,output.scene)});
}
