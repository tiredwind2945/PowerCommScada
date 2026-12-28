import {subscribePage} from '../data/live.mjs';
import {auxiliaryPointBudget} from './point-budget.mjs';
// Acquisition and calculated points use their respective authenticated point sets.
export function subscribeAuxiliaryPoints(context,onUpdate,onError,subscribe=subscribePage,timers=globalThis){
  if(context.points.length>auxiliaryPointBudget){onError(new Error(`当前辅控视图最多读取 ${auxiliaryPointBudget} 个点位，请按模块或设备分页查看。`));return ()=>{};}
  const groups=[],stops=[];let stopped=false,pending=null,nextPaint=0;
  const interval=100;
  const canPaint=typeof timers.requestAnimationFrame==='function'&&typeof timers.cancelAnimationFrame==='function'
    &&typeof timers.performance?.now==='function';
  const cancel=()=>{
    if(!pending)return;
    const slot=pending;pending=null;
    timers.clearTimeout(slot.timer);
    if(slot.frame!==null)timers.cancelAnimationFrame(slot.frame);
  };
  const emit=()=>{if(!stopped)onUpdate(Object.assign({},...groups));};
  function schedule(){
    if(pending)return;
    const slot={frame:null,timer:null};pending=slot;
    const deliver=()=>{
      if(stopped||pending!==slot)return;
      cancel();
      if(canPaint)nextPaint=timers.performance.now()+interval;
      emit();
    };
    // A sparse update can reach the next paint. During a burst, wait only
    // for the remainder of the 100ms interval. Keep one deadline even if
    // the browser suspends animation frames, and never run a frame loop.
    const remaining=canPaint?Math.max(0,Math.ceil(nextPaint-timers.performance.now())):interval;
    slot.timer=timers.setTimeout(deliver,remaining||interval);
    if(!remaining)slot.frame=timers.requestAnimationFrame(deliver);
  }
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
      const previous=groups[index];groups[index]=values;
      // Only the latest display snapshot is coalesced (one slot, at most 100ms).
      // Clear/unconfirmed/stale/bad-quality data bypasses it, as does revocation.
      // A point that remains absent must not turn every group update into a redraw.
      const entries=Object.entries(values);
      const uncertain=!entries.length||entries.some(([key,value])=>!value.confirmed||
        value.state===null&&previous[key]?.state!==null||value.state&&
        (value.state.availability!=='current'||value.state.point?.quality?.validity!=='good'||
          value.state.point?.quality?.freshness!=='fresh'||value.state.point?.quality?.test||value.state.point?.quality?.substituted));
      if(uncertain){cancel();emit();}else schedule();
    }},error=>{
      if(stopped)return;
      if([401,403,409,413,502].includes(error.status)){stop();onUpdate({});}
      onError(error);
    });
    stops.push(release);if(stopped)release();
  }
  return stop;
}
