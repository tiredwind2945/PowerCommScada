import fs from 'node:fs';
import path from 'node:path';
import {createHash,randomUUID} from 'node:crypto';
import {createSetupClient,emptySetup,newSource} from '../../../web/features/project/setup-client.mjs';
import {createEngineeringWorkflow} from '../../../web/features/project/workflow.mjs';
import {createEquipmentClient} from '../../../web/features/equipment/client.mjs';
import {createScreenClient} from '../../../web/features/screens/client.mjs';
import {createAlarmClient} from '../../../web/features/alarms/client.mjs';
import {createControlClient} from '../../../web/features/control/client.mjs';
import {pointCsv} from './catalog.mjs';
import {locationScenes} from './scenes.mjs';
import {configureDemoCards} from './card-config.mjs';
const root=path.resolve(process.argv[2]),manifest=JSON.parse(fs.readFileSync(path.join(root,'manifest.json'))),secrets=JSON.parse(fs.readFileSync(path.join(root,'secrets.json')));
const origin=manifest.origin,projectId=manifest.projectId;let revisionId='auxiliary-demo-v1';let cookie='',csrfToken='';
async function fetcher(url,options={}){
  const response=await fetch(new URL(url,origin),{...options,headers:{Origin:origin,...options.headers,...(cookie?{Cookie:cookie}:{})},signal:options.signal||AbortSignal.timeout(30000)});
  const raw=response.headers.getSetCookie().find(v=>v.startsWith('__Secure-PowerCommSCADA-Session='));if(raw)cookie=raw.split(';')[0];return response;
}
async function api(url,body,method='POST'){
  const response=await fetcher(url,body?{method,headers:{'Content-Type':'application/json','X-CSRF-Token':csrfToken},body:JSON.stringify(body)}:{});
  const result=await response.json();if(!response.ok)throw Error(`${url}: ${response.status} ${result.code||''} ${result.message||''}`);return result;
}
async function login(password){const auth=await api('/api/v1/auth/login',{schemaVersion:'1',username:'admin',password});csrfToken=auth.csrfToken;return auth;}
let auth=await login(fs.existsSync(path.join(root,'password-changed'))?secrets.loginPassword:secrets.bootstrapPassword);
if(auth.user.passwordChangeRequired){await api('/api/v1/auth/password',{schemaVersion:'1',currentPassword:secrets.bootstrapPassword,newPassword:secrets.loginPassword});fs.writeFileSync(path.join(root,'password-changed'),'1',{mode:0o600});await login(secrets.loginPassword);}
const clients={projectId,revisionId,csrfToken},flow=createEngineeringWorkflow({projectId,csrfToken,fetchImpl:fetcher,makeId:p=>p+'-'+randomUUID()});
const current=async()=>(await api('/api/v1/projects?limit=20')).projects.find(p=>p.projectId===projectId);
if((await current()).activeRevisionId){
  const published=await createEquipmentClient(clients,fetcher).published();const accepted=JSON.parse(fs.readFileSync(path.join(root,'provisioned.json'))).revisionId;if(published.revisionId!==accepted||published.directory.equipment.length!==manifest.devices.length)throw Error('Existing demo has changed; refusing to overwrite it');
  revisionId=published.revisionId;console.log('Existing published demo preserved.');
}else{
  console.log('Creating auxiliary engineering inputs through authorized APIs…');
  const setupClient=createSetupClient({projectId,csrfToken,fetchImpl:fetcher});
  let setupState;
  try{setupState=await setupClient.read(revisionId);}catch(e){if(e.status!==404)throw e;await setupClient.initialize({revisionId,expectedProjectRowVersion:(await current()).rowVersion,name:manifest.name,scheme:'auxiliary'});setupState=await setupClient.read(revisionId);}
  // A partial initial setup is retained for diagnosis; never replay uncertain writes.
  if(setupState.setupRowVersion!=='1')throw Error('Incomplete prior provisioning retained. Use a new --state-dir to create a fresh demo.');
  const setup=emptySetup(projectId);
  fs.mkdirSync(path.join(root,'point-tables'),{recursive:true});
  for(const channel of manifest.channels){
    const csv=pointCsv(manifest.points.filter(p=>p.channelId===channel.channelId));fs.writeFileSync(path.join(root,'point-tables',channel.module+'.csv'),csv);
    const bytes=Buffer.from(csv),source=Object.assign(newSource(),{channelId:channel.channelId,name:manifest.modules[channel.module]+'采集模拟器',nodeId:manifest.nodeId,remoteAddress:'127.0.0.1',port:channel.port,commonAddress:1,stationCode:'BS-110',stationName:'北山 110kV 变电站（本机模拟）',category:channel.module,vendor:'PowerComm IEC104 本机协议模拟器'});
    source.files=[{fileId:'points-'+channel.module,name:manifest.modules[channel.module]+'点表.csv',format:'csv',contentBase64:bytes.toString('base64'),sha256:createHash('sha256').update(bytes).digest('hex'),sheetName:'',headerRow:1,mapping:{},defaults:{}}];setup.sources.push(source);
  }
  await setupClient.save({revisionId,expectedRevisionRowVersion:setupState.revisionRowVersion,expectedSetupRowVersion:setupState.setupRowVersion,setup});setupState=await setupClient.read(revisionId);
  const fields={revisionId,expectedRevisionRowVersion:setupState.revisionRowVersion,expectedSetupRowVersion:setupState.setupRowVersion},plan=await setupClient.plan(fields);
  if(!plan.ready)throw Error(JSON.stringify(plan.issues));await setupClient.generate({...fields,planSha256:plan.planSha256,planToken:plan.planToken,planCreatedAtUtc:plan.planCreatedAtUtc});
  const equipmentClient=createEquipmentClient(clients,fetcher);let equipment=await equipmentClient.draft(),directory=equipment.directory;
  const rooms=[...new Set(manifest.devices.map(d=>`${d.floor}:${d.room}`))];
  directory.areas=rooms.map((room,i)=>({areaId:'room-'+i,stationId:directory.stations[0].stationId,parentAreaId:'',type:'room',code:'R'+i,name:room[0]+'层 · '+room.slice(2),description:'沿用辅控原型房间布局',sortOrder:i}));
  for(const e of directory.equipment){const d=manifest.devices.find(d=>e.code===`aux-${d.module}:${d.id}`);e.areaId=directory.areas[rooms.indexOf(d.floor+':'+d.room)].areaId;e.description=`本机 IEC104 模拟设备；原型 ${d.floor} 层 / ${d.room}；不连接现场`;}
  const pointMap=new Map();let cursor='',revisionRowVersion;
  do{const page=await api('/api/v1/draft-points/list?'+new URLSearchParams({projectId,revisionId,limit:'50',...(cursor?{afterPointId:cursor}:{})}));revisionRowVersion=page.revisionRowVersion;
    for(const point of page.points){const input=point.iec104Inputs[0],source=manifest.points.find(p=>p.channelId===input.channelId&&p.ioa===input.ioa);if(!source)throw Error('Unmapped generated point');pointMap.set(source.sourcePointId,{...source,...point,input});}cursor=page.nextAfterPointId;
  }while(cursor);
  if(pointMap.size!==manifest.points.length)throw Error('Generated point table is incomplete');
  configureDemoCards(manifest,directory,[...pointMap.values()]);
  const equipmentReceipt=await equipmentClient.save(directory,equipment.rowVersion,revisionRowVersion,'equipment-'+randomUUID());revisionRowVersion=equipmentReceipt.revisionRowVersion;
  console.log(`Configuring ${pointMap.size} point histories, device locations, alarms and simulation targets…`);
  for(const p of pointMap.values()){
    const saved=await api('/api/v1/draft-points',{schemaVersion:'1',projectId,revisionId,pointId:p.pointId,type:p.type,name:p.name,unit:p.unit,iec104Inputs:p.iec104Inputs,expectedRevisionRowVersion:revisionRowVersion,expectedPointRowVersion:p.rowVersion,historyPolicy:{schemaVersion:1,onValueChange:true,onQualityChange:true,periodicMillis:10000,maximumGapMillis:30000,floatDeadband:p.type==='analog'?.01:0,inputSource:'realtime'}},'PUT');
    Object.assign(p,{historyPolicy:saved.historyPolicy,rowVersion:saved.rowVersion});
    // The point response contains its own rowVersion; the revision CAS advances
    // once in the same transaction and is independently re-read below.
    revisionRowVersion=(BigInt(revisionRowVersion)+1n).toString();
  }
  equipment=await equipmentClient.draft();revisionRowVersion=equipment.revisionRowVersion;
  const screenClient=createScreenClient(clients,fetcher),scenes=locationScenes(manifest,directory,pointMap);
  for(const scene of scenes){const saved=await screenClient.save(scene,'0',revisionRowVersion);revisionRowVersion=saved.revisionRowVersion;}
  const alarms=createAlarmClient(clients,fetcher);let alarmCount=0;
  for(const p of pointMap.values())if(p.alarm){const rule={schemaVersion:1,projectId,nodeId:manifest.nodeId,ruleId:'alarm-'+p.sourcePointId,ruleVersion:'v1',configRevision:revisionId,pointId:p.pointId,bindingId:p.input.bindingId,channelId:p.channelId,kind:p.alarm.kind,booleanValue:true,doublePointValue:'on',threshold:p.alarm.threshold,hysteresis:p.type==='analog'?.05:0,activationDelayMillis:0,recoveryDelayMillis:0};const saved=await alarms.save(rule,true,'0',revisionRowVersion);revisionRowVersion=saved.revisionRowVersion;alarmCount++;}
  const controlClient=createControlClient(clients,fetcher),targetSet=await controlClient.draft();targetSet.revisionRowVersion=revisionRowVersion;
  for(const d of manifest.devices.filter(d=>d.module==='lighting'||d.type==='pump')){
    const p=pointMap.get(d.id+'.'+(d.module==='lighting'?'state':'running')),e=directory.equipment.find(e=>e.code===`aux-${d.module}:${d.id}`);
    for(const action of d.module==='lighting'?['open','close']:['start','stop'])targetSet.targets.push({targetId:'demo-'+d.id+'-'+action,equipmentId:e.equipmentId,nodeId:manifest.nodeId,pointId:p.pointId,targetBindingId:p.input.bindingId,action,parameterType:'none',minimum:'',maximum:'',approvalRequired:false,configRevision:revisionId,sourceGeneration:'1',enabled:true,executionMode:'simulation'});
  }
  await controlClient.save(targetSet,targetSet.rowVersion,revisionRowVersion,'control-'+randomUUID());
  const targets=await flow.targets(revisionId),project=await current(),review=await flow.prepare({revisionId,nodeId:manifest.nodeId,channels:targets.channels,revisionRowVersion:targets.revisionRowVersion,projectStatus:project.status,expectedActiveRevisionId:project.activeRevisionId});
  console.log('Publishing authorized revision to the independent Forward process…');await flow.dispatch(review);
  let task;for(let i=0;i<240;i++){task=await flow.query(review.task);if(task.status==='completed')break;if(['failed','rejected','actual_unknown'].includes(task.status))throw Error('Publication '+task.status);await new Promise(r=>setTimeout(r,250));}if(task.status!=='completed')throw Error('Publication result requires inspection');
  const exports=path.join(root,'engineering');fs.mkdirSync(exports,{recursive:true});
  fs.writeFileSync(path.join(exports,'point-table.json'),JSON.stringify([...pointMap.values()],null,2));fs.writeFileSync(path.join(exports,'equipment.json'),JSON.stringify((await equipmentClient.published()).directory,null,2));
  for(const scene of scenes)fs.writeFileSync(path.join(exports,scene.screenId+'.scene.json'),JSON.stringify(scene,null,2));
  fs.writeFileSync(path.join(root,'provisioned.json'),JSON.stringify({revisionId,devices:directory.equipment.length,points:pointMap.size,channels:manifest.channels.length,alarms:alarmCount,simulationTargets:targetSet.targets.length,locationScenes:scenes.length,publicationId:task.publicationId},null,2));
}
// Verify every source, with bounded sequential requests; never infer online from configuration.
const points=JSON.parse(fs.readFileSync(path.join(root,'engineering/point-table.json')));
const columns=['module','device','floor','room','pointId','sourcePointId','name','type','unit','nodeId','channelId','remoteAddress','port','commonAddress','ioa','typeId','history','alarm','control'];
const rows=points.map(p=>{const channel=manifest.channels.find(c=>c.channelId===p.channelId);return {module:manifest.modules[p.category],device:p.equipmentName,floor:p.floor,room:p.room,pointId:p.pointId,sourcePointId:p.sourcePointId,name:p.name,type:p.type,unit:p.unit,nodeId:manifest.nodeId,channelId:p.channelId,remoteAddress:'127.0.0.1',port:channel.port,commonAddress:1,ioa:p.ioa,typeId:p.typeId,history:JSON.stringify(p.historyPolicy),alarm:p.alarm?JSON.stringify(p.alarm):'',control:p.category==='lighting'&&p.propertyCode==='state'?'simulation:open|close':p.category==='water'&&p.propertyCode==='running'?'simulation:start|stop':''};});
const quote=value=>'"'+String(value??'').replaceAll('"','""')+'"';
fs.writeFileSync(path.join(root,'point-tables/complete-point-table.csv'),'\uFEFF'+columns.map(quote).join(',')+'\n'+rows.map(row=>columns.map(c=>quote(row[c])).join(',')).join('\n')+'\n');
let currentCount=0;
for(const p of points){let value;const fresh=()=>value?.availability==='current'&&Date.now()/1000-Number(value.point.receivedTime.seconds)<15;for(let n=0;n<60;n++){try{value=await api('/api/v1/realtime/points/latest?'+new URLSearchParams({projectId,nodeId:manifest.nodeId,pointId:p.pointId}));}catch(e){if(!e.message.includes('404'))throw e;}if(fresh())break;await new Promise(r=>setTimeout(r,250));}if(!fresh()||value.configRevision!==revisionId)throw Error('Point not freshly updating: '+p.sourcePointId);currentCount++;}
fs.writeFileSync(path.join(root,'verified.json'),JSON.stringify({verifiedAt:new Date().toISOString(),currentPoints:currentCount,...JSON.parse(fs.readFileSync(path.join(root,'provisioned.json')))},null,2));
await api('/api/v1/auth/logout',{schemaVersion:'1'});
console.log(`Verified ${currentCount}/${points.length} current IEC104 points. Demo ready: ${origin}/ops`);
