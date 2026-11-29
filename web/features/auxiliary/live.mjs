import {subscribePage} from '../data/live.mjs';
import {auxiliaryPointBudget} from './point-budget.mjs';
// Acquisition and calculated points use their respective authenticated point sets.
export function subscribeAuxiliaryPoints(context,onUpdate,onError,subscribe=subscribePage,timers=globalThis){
  if(context.points.length>auxiliaryPointBudget){onError(new Error(`当前辅控视图最多读取 ${auxiliaryPointBudget} 个点位，请按模块或设备分页查看。`));return ()=>{};}
  const groups=[],stops=[];let stopped=false,pending=null;
  const cancel=()=>{if(pending!==null)timers.clearTimeout(pending);pending=null;};
  const emit=()=>{pending=null;if(!stopped)onUpdate(Object.assign({},...groups));};
  const stop=()=>{stopped=true;cancel();for(const release of stops)release();};
  const acquired=[],calculated=[];
  for(const point of context.points)(point.sourceStatus==='calculated'?calculated:acquired).push(point);
  const pointSets=[];
  for(let offset=0;offset<acquired.length;offset+=32)pointSets.push(acquired.slice(offset,offset+32));
  for(let offset=0;offset<calculated.length;offset+=64)pointSets.push(calculated.slice(offset,offset+64));
  for(const points of pointSets){
    if(stopped)break;
    const index=groups.length;groups.push({});
    const release=subscribe({...context,points,webSocketFirst:true},values=>{if(!stopped){
      groups[index]=values;
      // Only the latest display snapshot is coalesced (one slot, at most 100ms).
      // Clear/unconfirmed/stale/bad-quality data bypasses it, as does revocation.
      const uncertain=!Object.keys(values).length||Object.values(values).some(value=>!value.confirmed||value.state&&
        (value.state.availability!=='current'||value.state.point?.quality?.validity!=='good'||
          value.state.point?.quality?.freshness!=='fresh'||value.state.point?.quality?.test||value.state.point?.quality?.substituted));
      if(uncertain){cancel();emit();}else if(pending===null)pending=timers.setTimeout(emit,100);
    }},error=>{
      if(stopped)return;
      if([401,403,409,413,502].includes(error.status)){stop();onUpdate({});}
      onError(error);
    });
    stops.push(release);if(stopped)release();
  }
  return stop;
}
