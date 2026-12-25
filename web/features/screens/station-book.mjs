import {validateDirectory} from '../equipment/model.mjs';
import {createScene} from './model.mjs';
import {atStation,schemeDevices,withSchemeSlots,replaceScheme} from './scheme-versions.mjs';
import {stationTemplate,compileStationTemplate} from './station-template.mjs';
import {splitStation,validateSplitSheets} from './station-split.mjs';
import {pointDefaults,pointTargets} from './standard-points.mjs';
import {auditStation} from './station-audit.mjs';
import {assertPointReview} from './standard-point-review.mjs';

const fail=message=>{throw Error(message);};
const bytes=value=>new TextEncoder().encode(JSON.stringify(value)).length;

export function planStationBook(directory,stationId,{template,schemes,choices,maxFeeders,prefix,screenIds}={}) {
  const excludedPoints=new Set();
  let candidate=directory,requests=[],issues=[];
  if (template) {
    const compiled=compileStationTemplate(directory,stationId,template,choices);
    ({directory:candidate,schemes,requests,issues}=compiled);
    // In this project a slot may refer to another station's point. Never
    // carry it over just because the destination slot also resolves.
    for (const d of directory.equipment) if (d.stationId!==stationId)
      for (const b of d.pointBindings) excludedPoints.add(b.pointId);
  } else {
    schemes??=atStation(directory,stationId);
    stationTemplate(directory,stationId,schemes);
    for (const d of schemes.flatMap(schemeDevices))
      for (const {role} of d.slots || []) requests.push({equipmentId:d.equipmentId,role});
  }
  const covered=new Set(schemes.flatMap(schemeDevices).map(d=>d.equipmentId));
  const stationDevices=new Set(directory.equipment.filter(d=>d.stationId===stationId).map(d=>d.equipmentId));
  const outside=candidate.primaryWiring.devices.filter(d=>stationDevices.has(d.equipmentId) && !covered.has(d.equipmentId));
  if (outside.length) issues.push('目标站另有 '+outside.length+' 台一次设备不在所选方案中，本次不生成对应图元。');
  const drawing=splitStation(candidate,schemes,{maxFeeders,prefix,screenIds});
  const requirements=new Map();
  for (const {equipmentId,role} of requests) {
    if (!requirements.has(equipmentId)) requirements.set(equipmentId,new Set());
    requirements.get(equipmentId).add(role);
  }
  // This index is only used for matching point identities and contact
  // semantics across pages. Each sheet owns its own drawing and limits.
  const result={...drawing,stationId,candidate,schemes,requirements,excludedPoints,requests,
    scene:{projectId:directory.projectId,elements:drawing.sheets.flatMap(s=>s.scene.elements)},
    connections:drawing.sheets.flatMap(s=>s.connections),issues:[...issues,...drawing.issues],changes:[]};
  const targets=pointTargets(result);
  const included=targets.filter(t=>t.requested);
  if (included.length!==requirements.size) fail('部分模板测点未找到对应的一次设备，请核对拆图范围。');
  result.initialConfig=requests.length?{templateOnly:true,scopes:new Set(included.map(t=>t.scope)),
    roles:new Set(requests.map(r=>r.role)),choices:new Map()}:pointDefaults(targets);
  return result;
}

export function measureStationBook(result) {
  validateSplitSheets(result.sheets);
  let candidate=result.candidate;
  const schemes=result.schemes.map(scheme=>{
    const next=withSchemeSlots(scheme,result.scene,candidate);
    candidate=replaceScheme(candidate,next);
    return next;
  });
  const error=validateDirectory(candidate)[0];
  if (error) fail(error);
  return {...result,candidate,schemes};
}

// New pages have no saved counterpart. Virtual empty pages provide the
// station audit with an origin only. No placeholders are sent or saved.
export function stationBookReview(source,result) {
  const {sheets,candidate,stationId,pointReview}=result;
  const {page,records,base,points}=source;
  if (base.rowVersion==='0' || !base.directory?.stations.some(s=>s.stationId===stationId))
    fail('请先保存目标站设备目录。');
  if (!page.complete || page.projectId!==candidate.projectId || page.screens.length!==records.length)
    fail('未取得完整的工程草稿，无法联合新建。');
  assertPointReview(pointReview,points);
  validateSplitSheets(sheets);
  const proposed=new Map(),seen=new Set(records.map(r=>r.scene.screenId)),names=new Set(records.map(r=>r.scene.name));
  const updated=sheets.map(({scene})=>{
    if (seen.has(scene.screenId)) fail('新图标识与已有画面重复，请重新生成。');
    if (names.has(scene.name)) fail('已存在同名画面“'+scene.name+'”，请修改画面前缀。');
    names.add(scene.name);
    proposed.set(scene.screenId,scene);
    return {scene,rowVersion:'0'};
  });
  if (records.length+updated.length>100 || [...records,...updated].reduce((n,r)=>n+bytes(r.scene),0)>16*1024*1024)
    fail('新建后将超过 100 张或 16 MiB 的修订容量，请减少方案或画面内容。');
  if (bytes(candidate)>2*1024*1024) fail('新建后的目录超过 2 MiB，请减少方案。');
  if (bytes({schemaVersion:1,projectId:page.projectId,revisionId:page.revisionId,operationId:'0'.repeat(36),
      expectedRevisionRowVersion:page.revisionRowVersion,
      screens:updated.map(({scene})=>({scene,expectedScreenRowVersion:'0'})),
      wiringUpdate:{schemaVersion:1,expectedDirectoryRowVersion:base.rowVersion,directory:candidate,createScreens:true}})>8*1024*1024)
    fail('目录与拆图合计超过 8 MiB，请减少本次方案或量测。');
  const origins=updated.map(({scene})=>({revisionId:page.revisionId,revisionRowVersion:page.revisionRowVersion,
    scene:createScene(page.projectId,scene.screenId,scene.name)}));
  const report=auditStation([...records,...origins],base.directory,stationId,{candidate,points,proposed});
  const blockers=report.issues.filter(i=>i.severity==='error');
  return {joint:true,createScreens:true,ready:!blockers.length,report,updated,candidate,pointReview,blockers};
}
