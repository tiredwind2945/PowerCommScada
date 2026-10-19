import React,{useState} from 'react';import {createRoot} from 'react-dom/client';
import {WorkspaceAlarmReminder} from '../features/alarms/WorkspaceAlarmReminder.jsx';
import {AlarmRuntime} from '../features/alarms/AlarmRuntime.jsx';
import {createRule} from '../features/alarms/model.mjs';
let denied=false,reads=0;
globalThis.fetch=async(url)=>{
 const projectId=new URL(url,location.href).searchParams.get('projectId');reads++;
 document.getElementById('reads').textContent=String(reads);
 if(denied)return new Response(JSON.stringify({message:'读取权限已撤销'}),{status:403});
 const rule={...createRule(projectId,'r'),ruleId:'rule',nodeId:'node',pointId:'point',channelId:'channel',bindingId:'binding'};
 return new Response(JSON.stringify({schemaVersion:1,projectId,configRevision:'r',states:[{rule,state:{rowVersion:'2',active:true,acknowledged:false,synchronized:true,indeterminate:false,occurrenceId:'o'}}]}),{status:200});
};
function App(){const [projectId,setProject]=useState('p'),[tab,setTab]=useState('监控画面'),[visible,setVisible]=useState(true);
 return <main style={{fontFamily:'sans-serif',padding:24,maxWidth:1000,margin:'auto'}}><h1>工作区告警提醒隔离验证</h1><p>正式组件与内存 API；不连接数据库或设备，不验证物理声音。</p><nav style={{display:'flex',gap:12,marginBottom:20}}>{['监控画面','设备','历史'].map(name=><button key={name} onClick={()=>setTab(name)}>{name}</button>)}<button onClick={()=>setProject(p=>p==='p'?'q':'p')}>切换工程</button><button onClick={()=>setVisible(v=>!v)}>切换工作区</button><button onClick={()=>{denied=true;}}>撤销读取权限</button></nav>
 <WorkspaceAlarmReminder key={`reminder:${projectId}`} context={{epoch:1,projectId,visible,onOpenAlarms:()=>setTab('告警列表')}}/>
 <h2>{visible?tab:'工程配置'}</h2>{visible&&tab==='告警列表'&&<AlarmRuntime key={`alarms:${projectId}`} context={{projectId,epoch:1,visible:true,workspaceReminder:true,onProjectChanged:setProject}}/>}<p>只读请求数：<span id="reads">{reads}</span></p></main>;
}createRoot(document.getElementById('root')).render(<App/>);
