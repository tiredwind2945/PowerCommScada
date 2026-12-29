import {calibratedFloor} from '../floor-relief.mjs';
import {locationDrawingFloor} from '../location-floor-title.mjs';
import {supportsFloor3D} from './floor-geometry.mjs';

const maxFloors=8;
const calibratedLevels=new Map([['cables','B1'],['1F','1F'],['2F','2F']]);

// A known drawing is identified by its complete calibrated geometry. In
// particular, the SF6 detail sheet does not supply another storey.
function identifyFloor(scene,areas,stationId){
  const background=scene?.cadBackground;
  if(!background||background.stationId!==stationId||!supportsFloor3D(scene))return null;
  const calibration=calibratedFloor(scene);
  if(calibration&&!calibratedLevels.has(calibration))return null;
  const known=calibration&&locationDrawingFloor(calibratedLevels.get(calibration));
  if(!background.areaId)return known?{building:'calibrated',...known}:null;

  // A room must have an explicit floor ancestor. Neither a matching drawing
  // title, the PDF file, nor the area's display order proves a building/level.
  let area=areas.get(background.areaId),floor;
  if(!known&&area?.type!=='floor'&&area?.type!=='room')return null;
  for(let depth=0;area&&area.stationId===stationId&&depth<8;depth++){
    if(area.type==='building'){
      const evidence=[known,locationDrawingFloor(floor?.name||''),locationDrawingFloor(floor?.code||'')].filter(Boolean);
      if(!evidence.length||evidence.some(item=>item.level!==evidence[0].level))return null;
      return {building:'area:'+area.areaId,buildingName:area.name,...evidence[0]};
    }
    if(area.type==='floor'){
      if(floor)return null;
      floor=area;
    }
    area=areas.get(area.parentAreaId);
  }
  return null;
}

// The bundled campus has a single control building. Do not fit another
// building to it merely because a sheet happens to be called "1F".
export function controlBuildingFloors(entries=[],areas=[],stationId,projectId){
  if(!stationId||!projectId)return [];
  const byId=new Map(areas.map(area=>[area.areaId,area]));
  const levels=new Map(),buildings=new Set();
  for(const entry of entries){
    if(entry.overBudget||entry.projectReference||entry.revisionRowVersion!==undefined
      ||entry.stationId!==stationId||entry.scene?.projectId!==projectId||entry.screenId!==entry.scene.screenId)continue;
    const info=identifyFloor(entry.scene,byId,stationId);
    if(!info||info.building!=='calibrated'&&!/^(?:主控通信楼|主控楼|控制楼)$/.test(info.buildingName?.trim()))continue;
    const {level,label,building}=info;
    buildings.add(building);
    levels.set(level,levels.has(level)?null:{screenId:entry.screenId,rowVersion:entry.rowVersion,level,label,building});
  }
  const floors=[...levels.values()].filter(Boolean);
  if(buildings.size!==1||floors.length>maxFloors)return [];
  return floors.sort((a,b)=>(a.level??Infinity)-(b.level??Infinity));
}

export function floorStackEntries({scene,entries=[],areas=[],stationId}){
  if(!stationId||!scene?.screenId)return [];
  const byId=new Map(areas.map(area=>[area.areaId,area]));
  const current=identifyFloor(scene,byId,stationId);
  if(!current)return [];
  const levels=new Map();
  for(const entry of entries){
    if(entry.stationId!==stationId||entry.overBudget||entry.projectReference||entry.revisionRowVersion!==undefined
      ||entry.screenId!==entry.scene?.screenId||entry.scene.projectId!==scene.projectId)continue;
    const info=identifyFloor(entry.scene,byId,stationId);
    if(!info||info.building!==current.building)continue;
    const {level,label}=info;
    // All sheets of an ambiguous level remain separate, including the active
    // one. Do not choose a representative by catalog order.
    levels.set(level,levels.has(level)?null:{screenId:entry.screenId,rowVersion:entry.rowVersion,label,level});
  }
  if(levels.get(current.level)?.screenId!==scene.screenId)return [];
  const result=[...levels.values()].filter(Boolean);
  if(result.length<2||result.length>maxFloors)return [];
  return result.sort((a,b)=>(a.level??Infinity)-(b.level??Infinity));
}

// Retained scenes are discovery data only. Re-read the whole published stack,
// including the active layer, before returning any geometry to the renderer.
export async function authorizeFloorStack(entries,client,revisionId,stationId,signal,currentId){
  signal?.throwIfAborted();
  if(entries.length>maxFloors)throw new Error('三维楼层分离最多支持 8 张位置图。');
  if(!stationId||!revisionId)throw new Error('缺少站点或工程版本。');
  const result=[],encoder=new TextEncoder();
  let cursor=0,bytes=0,failed=false;
  async function load(index){
    const entry=entries[index];
    const {scene,revisionId:revision,rowVersion}=await client.get(entry.screenId,true,signal);
    signal?.throwIfAborted();
    if(failed)return;
    if(revision!==revisionId||rowVersion!==entry.rowVersion||scene?.screenId!==entry.screenId
      ||scene.cadBackground?.stationId!==stationId)throw new Error('楼层图范围或版本已变化，请刷新工程。');
    bytes+=encoder.encode(JSON.stringify(scene)).length;
    if(bytes>16*1024*1024)throw new Error('楼层图读取超过 16 MiB，请拆分工程画面。');
    if(!supportsFloor3D(scene))throw new Error('楼层图缺少可用于三维显示的建筑轮廓。');
    result[index]={...entry,scene};
  }
  // A sibling failure must never mask revoked access to the visible drawing.
  const current=entries.findIndex(entry=>entry.screenId===currentId);
  if(currentId){
    if(current<0)throw Object.assign(new Error('当前图纸已移除。'),{invalidCurrent:true});
    try{await load(current);}
    catch(cause){
      signal?.throwIfAborted();
      throw Object.assign(new Error('当前楼层已无法核对，请刷新工程。',{cause}),{invalidCurrent:true,status:cause.status});
    }
  }
  async function read(){
    while(!failed&&cursor<entries.length){
      const index=cursor++;
      if(index===current)continue;
      try{await load(index);}
      catch(error){failed=true;throw error;}
    }
  }
  await Promise.all([read(),read()]);
  signal?.throwIfAborted();
  return result;
}
