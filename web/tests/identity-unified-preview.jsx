// Isolated production components. Every request is intercepted; no real account is changed.
import React,{useState} from 'react';
import {createRoot} from 'react-dom/client';
import {IdentityAdmin} from '../features/identity/IdentityAdmin.jsx';
import '../app/app-shell.css';
import '../hosts/scada/scada.css';
import '../workspaces/engineering/engineering.css';
import '../features/diagnostics/workspace.css';
import '../app/management-theme.css';
import '../app/central-theme.css';
import '../app/central-unified.css';
import '../shared/ui/controls.css';
const projectId='project-1',timestamp='2026-11-14T01:02:03.000Z',metadata={rowVersion:'9007199254740993',createdAt:timestamp,updatedAt:timestamp};
const actions=['listUsers','listRoles','listBindings','listSystems','listAudit','listPermissions','listSessions','viewAccess','createUser','updateUser','createRole','updateRole','createBinding','updateBinding','createSystem','updateSystem','resetPassword','revokeSession','removeProjectMember','lookupMemberCandidate','addProjectMember','exportAudit','listInstanceAudit','exportInstanceAudit'];
const users=Array.from({length:52},(_,i)=>({...metadata,userId:`user-${String(i).padStart(3,'0')}`,username:`operator${String(i).padStart(3,'0')}`,displayName:i===0?'长名称_变电站值班运行与维护人员'.repeat(6):`运行员 ${i+1}`,enabled:i%3!==0,passwordChangeRequired:false,authzVersion:'9007199254740995'}));
const roles=[{...metadata,roleId:'role-1',name:'运行值班员',enabled:true,permissions:['workspace.ops.enter','point.read','alarm.read'],delegablePermissions:[]}];
const bindings=[{...metadata,bindingId:'binding-1',projectId,subjectType:'human_user',subjectId:'user-001',roleId:'role-1',scopeType:'project',scopeId:projectId,scopeMatchPolicy:'exact_v1',validFrom:'',validUntil:'',enabled:true}];
let scenario='normal',log=()=>{};
const respond=(body,status=200)=>new Response(JSON.stringify(body),{status,headers:{'Content-Type':'application/json'}});
globalThis.fetch=async(input,options={})=>{
 const url=new URL(input,location.href),q=Object.fromEntries(url.searchParams),method=options.method||'GET';
 log(`${method} ${q.section||'mutation'}`);
 if(scenario==='expired')return respond({message:'会话已失效'},401);
 if(scenario==='forbidden')return respond({message:'当前账号无权读取本工程用户目录'},403);
 if(scenario==='load-error' && q.section!=='capabilities')return respond({message:'目录暂时不可用，请刷新重试'},503);
 if(scenario==='slow')await new Promise(resolve=>setTimeout(resolve,700));
 const base={schemaVersion:1,projectId,availableActions:scenario==='project-audit-only'?actions.filter(a=>!a.includes('InstanceAudit')):scenario==='instance-audit-only'?['listInstanceAudit','exportInstanceAudit']:scenario==='readonly'?actions.filter(a=>a.startsWith('list')||a==='viewAccess'):scenario==='no-access'?[]:actions,minimumPasswordCharacters:15,nextAfter:''};
 if(method==='POST'){
   if(scenario==='unknown')return respond({message:'保存结果待核验'},503);
   if(scenario==='conflict')return respond({message:'并发版本已变化'},409);
   const body=JSON.parse(options.body),kind=body.user?'users':body.role?'roles':body.binding?'bindings':body.system?'systems':'';
   if(!kind)return respond({message:'隔离夹具未实现此操作'},422);
   const record={...metadata,...body[{users:'user',roles:'role',bindings:'binding',systems:'system'}[kind]],rowVersion:body.expectedRowVersion?String(BigInt(body.expectedRowVersion)+1n):'1',...(kind==='users'?{authzVersion:'1',passwordChangeRequired:true}:{})};
   if(kind==='users'){const i=users.findIndex(u=>u.userId===record.userId);if(i<0)users.push(record);else users[i]=record;}
   return respond({...base,[kind]:[record]});
 }
 if(q.section==='capabilities')return respond(base);
 if(q.section==='permissions')return respond({...base,permissions:['workspace.ops.enter','point.read','alarm.read','iam.user.manage','control.request'],permissionDescriptors:[{key:'control.request',module:'control',sensitive:true}],roleTemplates:[{templateId:'viewer',name:'运行监视模板',permissions:['workspace.ops.enter','point.read'],delegablePermissions:[]}]});
 if(q.section==='access')return respond({...base,targetUserId:q.userId,effectiveAccess:[{...bindings[0],subjectId:q.userId,permissions:['point.read'],delegablePermissions:[],roleEnabled:true,bindingEnabled:true,state:'effective'}]});
 if(q.section==='sessions')return respond({...base,targetUserId:q.userId,sessions:[{sessionId:'session-1',userId:q.userId,issuedAt:timestamp,lastActivityAt:timestamp,idleExpiresAt:'9999-12-31T00:00:00.000Z',absoluteExpiresAt:'9999-12-31T00:00:00.000Z',revokedAt:'',rowVersion:'1',currentSession:false}]});
 if(q.section==='audit'){
   const summary=(auditId,end,mean,p95)=>({auditId,projectId:'',actorId:'scada-runtime',action:'performance.http.window',moduleId:'performance',subjectType:'audit',subjectId:'http',outcome:'success',occurredAt:end,categories:['performance'],level:'info',context:{sourceId:'performance-generation'},details:{windowStartedAt:new Date(Date.parse(end)-60000).toISOString(),windowEndedAt:end,windowDurationMs:60000,requestCount:'240',errorCount:'1',deniedCount:'2',slowCount:'3',suppressedCount:'0',durationCappedCount:'0',excludedCount:'0',meanDurationMs:mean,maxDurationMs:3000,p50UpperMs:100,p95UpperMs:p95,p99UpperMs:5000}});
   let rows=q.auditScope==='instance'?[
     summary('908','2026-11-14T01:05:00.000Z',180,1000),
     {...summary('907','2026-11-14T01:04:40.000Z',180,1000),action:'performance.http.slow',level:'warning',context:{requestId:'request-slow',reasonCode:'HTTP_SLOW_REQUEST'},details:{requestMethod:'GET',requestRoute:'/api/v1/engineering/setup',httpStatus:200,maxDurationMs:1240}},
     summary('906','2026-11-14T01:04:00.000Z',340,2500),summary('905','2026-11-14T01:03:00.000Z',120,500),
     {auditId:'904',projectId:'',actorId:'scada-runtime',action:'forward.connection.journal',subjectType:'audit',subjectId:'journal',outcome:'success',occurredAt:timestamp,moduleId:'integration.forward',categories:['network','system'],level:'info',details:{phase:'started'}},
     {auditId:'903',projectId:'',actorId:'anonymous',action:'identity.login.rejected',subjectType:'session',subjectId:'login',outcome:'denied',occurredAt:timestamp,moduleId:'security.authentication',categories:['operation','security'],level:'warning',details:{},context:{reasonCode:'AUTH_ORIGIN_REJECTED'}},
     {auditId:'902',projectId:'',actorId:'anonymous',action:'task.queue.rejected',subjectType:'audit',subjectId:'engineering',outcome:'failed',occurredAt:timestamp,moduleId:'engineering',categories:['performance'],level:'warning',context:{requestId:'request-busy',reasonCode:'TASK_POOL_CAPACITY'},details:{poolId:'engineering',inFlight:1,capacity:1,requestRoute:'/api/v1/engineering/setup'}}
   ]:[{auditId:'901',projectId,actorId:'user-001',action:'iam.user.update',subjectType:'human_user',subjectId:'user-000',outcome:'success',occurredAt:timestamp,categories:['operation','security'],level:'info',details:{enabled:false}},
     {auditId:'900',projectId,actorId:'scada-runtime',action:'alarm.state.transition',subjectType:'alarm',subjectId:'alarm-1',moduleId:'alarm',outcome:'success',occurredAt:timestamp,categories:['event'],level:'info',details:{}}];
   rows=rows.filter(r=>(!q.category||r.categories.includes(q.category))&&(!q.level||r.level===q.level)&&(!q.action||r.action===q.action)&&(!q.outcome||r.outcome===q.outcome));
   return respond({...base,throughAuditId:q.throughAuditId||'999',audit:rows});
 }
 let rows=q.section==='users'?users.filter(u=>(!q.search||`${u.username} ${u.displayName}`.includes(q.search))&&(!q.userStatus||q.userStatus==='all'||q.userStatus==='enabled'&&u.enabled||q.userStatus==='disabled'&&!u.enabled)):q.section==='roles'?roles:q.section==='bindings'?bindings:q.section==='systems'?[{...metadata,systemId:'system-1',projectId,displayName:'上级系统身份',nodeId:'node-1',channelId:'channel-1',peerIdentity:'',trustMode:'unverified',enabled:false,authzVersion:'1'}]:[];
 if(q.after){const key={users:'userId',roles:'roleId',bindings:'bindingId',systems:'systemId'}[q.section];rows=rows.slice(rows.findIndex(r=>r[key]===q.after)+1);}
 const page=rows.slice(0,Number(q.limit||50)),id={users:'userId',roles:'roleId',bindings:'bindingId',systems:'systemId'}[q.section];
 return respond({...base,[q.section]:page,nextAfter:rows.length>page.length?page.at(-1)[id]:''});
};
function PreviewHost({entry,children}){
 return <main className="pc-workspace-main"><div className="scada-workspace">{entry==='diagnostics'?<div className="pc-maintenance">{children}</div>:<div id="workspace-panel" className="workspace-panel"><section id="engineering-panel" className="eg-app"><div id="engineering-layout" className="engineering-layout"><div id="engineering-main" className="engineering-content eg-main eg-config-main" data-identity-view="true"><section id="engineering-users-view">{children}</section></div></div></section></div>}</div></main>;
}
function Preview(){
 const [entry,setEntry]=useState('users'),[business,setBusiness]=useState('forward'),[epoch,setEpoch]=useState(1),[events,setEvents]=useState([]),[pending,setPending]=useState(false),[expired,setExpired]=useState(false),[zoom,setZoom]=useState('1');
 log=value=>setEvents(old=>[...old,value]);
 return <div className="pc-app-shell" data-business={business} style={{display:'block',minHeight:'100vh',zoom:Number(zoom)}}><aside style={{padding:12,display:'flex',flexWrap:'wrap',gap:12}}><label>验证入口 <select aria-label="验证入口" value={entry} onChange={e=>{setEntry(e.target.value);setEpoch(v=>v+1);}}><option value="users">用户与权限</option><option value="diagnostics">诊断审计</option></select></label><label>验证业务 <select aria-label="验证业务" value={business} onChange={e=>setBusiness(e.target.value)}>{['forward','auxiliary','central'].map(b=><option key={b}>{b}</option>)}</select></label><label>验证场景 <select aria-label="验证场景" onChange={e=>{scenario=e.target.value;}}>{['normal','readonly','project-audit-only','instance-audit-only','no-access','load-error','forbidden','expired','slow','unknown','conflict'].map(s=><option key={s}>{s}</option>)}</select></label><label>验证缩放 <select aria-label="验证缩放" value={zoom} onChange={e=>setZoom(e.target.value)}><option value="1">100%</option><option value="2">200%</option></select></label><button onClick={()=>{setEpoch(e=>e+1);setEvents([]);setExpired(false);}}>重置页面</button><output>{pending?'有待处理编辑':'无待处理编辑'}{expired?' · 会话失效回调':''}</output></aside><PreviewHost entry={entry}><IdentityAdmin key={epoch} context={{auditOnly:entry==='diagnostics',projectId,csrfToken:'fixture',business,epoch,visible:true,actorId:'actor-1',activeRevisionId:'published',onPendingChange:setPending,onSessionExpired:()=>setExpired(true)}}/></PreviewHost><details style={{margin:24}}><summary>隔离请求记录</summary><pre aria-label="隔离请求记录">{events.join('\n')}</pre></details></div>;
}
createRoot(document.getElementById('root')).render(<Preview/>);
