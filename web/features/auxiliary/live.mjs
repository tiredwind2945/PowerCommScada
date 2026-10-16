import {subscribePage} from '../data/live.mjs';
// The station overview has a separate bounded budget. Each request/socket
// retains the existing 32-point contract and independent server authorization.
export function subscribeAuxiliaryPoints(context,onUpdate,onError,subscribe=subscribePage){
  if(context.points.length>128){onError(new Error('辅控总览最多读取 128 个点位。'));return ()=>{};}
  const groups=[],stops=[];let stopped=false;
  const stop=()=>{stopped=true;for(const release of stops)release();};
  for(let offset=0;offset<context.points.length&&!stopped;offset+=32){
    const index=groups.length;groups.push({});
    const release=subscribe({...context,points:context.points.slice(offset,offset+32)},values=>{if(!stopped){groups[index]=values;onUpdate(Object.assign({},...groups));}},error=>{
      if(stopped)return;
      if([401,403,409,413,502].includes(error.status)){stop();onUpdate({});}
      onError(error);
    });
    stops.push(release);if(stopped)release();
  }
  return stop;
}
