import {maxForwardControlActions,maxForwardControlChannelModes,maxForwardControlRoutes,maxForwardControlRouteBytes} from './control-capacity.mjs';
import {LocalControlHttpError,createLocalControlRequest} from './local-control-http.mjs';
const endpoint='/api/forward-local/v1/control-routes';
export const maxControlRoutes=maxForwardControlRoutes;
export const maxControlRoutePackageBytes=maxForwardControlRouteBytes+1024;
const id=/^[A-Za-z0-9][A-Za-z0-9_.:-]{0,63}$/;
const sha=/^[a-f0-9]{64}$/;
const numerals=/^(0|[1-9][0-9]{0,19})$/;
export const routeLabels={open:'遥控分',close:'遥控合',setpoint:'遥调（短浮点）'};
const action=value=>typeof value==='string'&&Object.hasOwn(routeLabels,value);
const identifier=value=>typeof value==='string'&&id.test(value);
const version=(value,limit=9223372036854775807n)=>typeof value==='string'&&numerals.test(value)&&BigInt(value)<=limit;
const sourceVersion=value=>version(value,18446744073709551615n)&&value!=='0';
const draftSha=value=>value===''||typeof value==='string'&&sha.test(value);
const text=(value,max)=>typeof value==='string'&&value.length<=max;
const integer=(value,limit)=>Number.isInteger(value)&&value>0&&value<=limit;
const record=value=>!!value&&typeof value==='object'&&!Array.isArray(value);
const keys=(value,names)=>record(value)&&Object.keys(value).length===names.length&&names.every(name=>Object.hasOwn(value,name));
const routeKeys=['ca','ioa','peer','point','target','action','enabled','project','revision','sourceGeneration','unit'];
const directRouteKeys=[...routeKeys,'upstreamMode'];
const permissionKeys=['edit','publish','export','import','rollback'];

export function validateControlRoute(route) {
  return (keys(route,routeKeys)||keys(route,directRouteKeys)&&route.upstreamMode==='direct')&&integer(route.ca,65535)&&integer(route.ioa,16777215)&&identifier(route.peer)
    &&identifier(route.point)&&identifier(route.target)&&action(route.action)&&typeof route.enabled==='boolean'
    &&route.project==='local-project'&&identifier(route.revision)&&sourceVersion(route.sourceGeneration)
    &&text(route.unit,32)&&(route.action==='setpoint'?!!route.unit:!route.unit);
}
const targetValid=value=>record(value)&&identifier(value.targetId)&&identifier(value.equipmentId)&&identifier(value.pointId)
  &&action(value.action)&&identifier(value.revision)&&sourceVersion(value.sourceGeneration)&&text(value.unit,32)
  &&(value.action==='setpoint'?!!value.unit:!value.unit);
const validModes=value=>value===undefined||record(value)&&Object.keys(value).length<=maxForwardControlChannelModes
  &&Object.entries(value).every(([ca,mode])=>/^[1-9][0-9]{0,4}$/.test(ca)&&Number(ca)<=65535
    &&['direct','selectBeforeExecute'].includes(mode));
export const sameChannelModes=(a={},b={})=>Object.keys(a).length===Object.keys(b).length
  &&Object.entries(a).every(([ca,mode])=>mode===b[ca]);
export function inheritChannelMode(route,channelModes) {
  const mode=channelModes?.[route.ca];
  if(!mode)return route;
  const {upstreamMode,...legacy}=route;
  return mode==='direct'?{...legacy,upstreamMode:'direct'}:legacy;
}
export function applyChannelMode(rows,ca,mode) {
  return rows.map(row=>row.ca===ca?inheritChannelMode(row,{[ca]:mode}):row);
}
const routeList=value=>Array.isArray(value)&&value.length<=maxControlRoutes&&value.every(validateControlRoute);
export const sameControlRoutes=(left,right)=>routeList(left)&&routeList(right)&&left.length===right.length
  &&left.every((item,index)=>directRouteKeys.every(key=>item[key]===right[index][key]));
const permissions=value=>record(value)&&permissionKeys.every(key=>typeof value[key]==='boolean');
export function checkedControlRouteSnapshot(value) {
  if(!record(value)||value.ok===false||value.schemaVersion!==1||typeof value.available!=='boolean'||value.active!==false
    ||(value.runtimeApplyState!==undefined&&!['active','disabled','unknown','notApplied'].includes(value.runtimeApplyState))
    ||!validModes(value.publishedModes)||!validModes(value.draftModes)||!version(value.generation)||!draftSha(value.draftSha256)||!routeList(value.published)||!Array.isArray(value.targets)||value.targets.length>maxForwardControlActions
    ||!value.targets.every(targetValid)||new Set(value.targets.map(target=>target.targetId)).size!==value.targets.length
    ||(value.draft===null?value.draftSha256!=='':!routeList(value.draft)||!value.draftSha256)
    ||!permissions(value.permissions)
    ||value.project!=='local-project'||value.available&&!identifier(value.targetRevision)
    ||!value.available&&!text(value.targetRevision,64)
    ||!value.available&&(value.targets.length||value.published.length||value.draft!==null))
    throw Error('控制路由状态无法核验，请重新读取。');
  return value;
}
export function checkedControlRoutePackage(value) {
  const names=['schemaVersion','project','generation','sha256','routes'];
  if((!keys(value,names)&&!keys(value,[...names,'channelModes']))||!validModes(value?.channelModes)||value.schemaVersion!==1
    ||value.project!=='local-project'||!validModes(value.publishedModes)||!validModes(value.draftModes)||!version(value.generation)||typeof value.sha256!=='string'||!sha.test(value.sha256)
    ||!routeList(value.routes))throw Error('不是可识别的本机控制路由备份包。');
  return value;
}
export function makeControlRoute(form,target,project='local-project') {
  if(!targetValid(target))throw Error('请先选择已发布的控制目标。');
  const number=value=>typeof value==='number'?value:typeof value==='string'&&/^[0-9]+$/.test(value.trim())?Number(value):NaN;
  const route={ca:number(form.ca),ioa:number(form.ioa),peer:form.peer.trim(),point:form.point.trim(),target:target.targetId,
    action:target.action,enabled:form.enabled===true,project,revision:target.revision,sourceGeneration:target.sourceGeneration,unit:target.unit};
  if(Object.hasOwn(form,'upstreamMode'))route.upstreamMode=form.upstreamMode;
  if(!validateControlRoute(route))throw Error('请核对主站和点位 ID、CA（1–65535）与 IOA（1–16777215）。');
  return route;
}
export function controlRouteDraftIssue(routes,targets) {
  if(!routeList(routes))return `控制路由格式无效，最多可保存 ${maxControlRoutes} 条。`;
  const byTarget=new Map(targets.map(target=>[target.targetId,target])), keysSet=new Set(), byWire=new Map(), byPoint=new Map();
  for(const [index,route] of routes.entries()){
    const target=byTarget.get(route.target);
    if(!target||route.action!==target.action||route.revision!==target.revision||route.sourceGeneration!==target.sourceGeneration||route.unit!==target.unit)
      return `第 ${index+1} 条的目标版本已变化，请重新选择已发布的控制目标。`;
    const wire=[route.peer,route.ca,route.ioa,route.action==='setpoint'?50:45].join('/');
    const point=`${route.peer}/${route.point}`;
    const binding=`${point}/${target.equipmentId}/${target.pointId}`;
    const wireBinding=`${binding}/${route.upstreamMode??'select'}`;
    const unique=`${wire}/${route.action}`;
    if(keysSet.has(unique)||byWire.has(wire)&&byWire.get(wire)!==wireBinding||byPoint.has(point)&&byPoint.get(point)!==wire)
      return `第 ${index+1} 条与其他路由的点位或地址绑定冲突。`;
    keysSet.add(unique);byWire.set(wire,wireBinding);byPoint.set(point,wire);
  }
  return '';
}
export function createLocalControlRouteClient({csrfToken,fetchImpl}={}) {
  const send=createLocalControlRequest({endpoint,csrfToken,fetchImpl});
  async function request(part='',body,signal){
    const value=await send(part,body,signal);
    try{return part==='/backup'?checkedControlRoutePackage(value):checkedControlRouteSnapshot(value);}
    catch(error){throw new LocalControlHttpError(error.message,{status:200,unknown:body!==undefined});}
  }
  const mutation=(part,state,payload,signal)=>request(part,{schemaVersion:1,expectedGeneration:state.generation,draftSha256:state.draftSha256,...payload},signal);
  return {
    read:signal=>request('',undefined,signal),
    saveDraft:(state,routes,signal,channelModes)=>mutation('/draft',state,{routes,...(channelModes===undefined?{}:{channelModes})},signal),
    publish:(state,signal)=>mutation('/publish',state,{activationPolicy:'local104OnActivation'},signal),
    retryApply:(state,signal)=>request('/retry-apply',{schemaVersion:1,expectedGeneration:state.generation},signal),
    rollback:(state,signal)=>mutation('/rollback',state,{},signal),
    importDraft:(state,content,signal)=>mutation('/import',state,{package:checkedControlRoutePackage(content)},signal),
    exportPublished:signal=>request('/backup',undefined,signal)
  };
}
