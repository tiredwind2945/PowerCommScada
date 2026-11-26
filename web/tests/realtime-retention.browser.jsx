// Isolated remount and actor-bound pending-task probe; no service request can write.
import React,{useState} from 'react';
import {createRoot} from 'react-dom/client';
import '../app/AppShell.jsx';
import '../features/data/data.css';
import '../features/data/central-prototype.css';
import {RetentionTaskPanel} from '../features/data/RetentionTaskPanel.jsx';
const projectId='retention-isolated',actor='retention-actor',target={kind:'history',projectId,pointId:'point-original',nodeId:'',streamId:''};
sessionStorage.setItem(`pc-retention-task:${actor}:${projectId}`,JSON.stringify({schemaVersion:1,target,taskId:'original-task',pending:{action:'start',operationId:'original-command',taskId:'original-task',target,expectedRowVersion:'1'}}));
let writes=0,requests=0;const nativeFetch=window.fetch;
window.fetch=async(url,options={})=>{if(!new URL(url,location.href).pathname.startsWith('/api/'))return nativeFetch(url,options);requests++;if(options.method==='POST')writes++;document.querySelector('output').textContent=JSON.stringify({requests,writes});return Response.json({message:'隔离测试不提供真实任务数据'},{status:403});};
function App(){const [generation,setGeneration]=useState(0),[user,setUser]=useState(actor);return <div className="pc-app-shell" data-business="auxiliary" style={{padding:16}}><button onClick={()=>setGeneration(g=>g+1)}>重新挂载管理面板</button><button onClick={()=>setUser('another-actor')}>切换到其他账户</button><button onClick={()=>setUser(actor)}>换回原账户</button><output>{JSON.stringify({requests,writes})}</output><section className="pc-data-app pc-central-realtime"><RetentionTaskPanel key={user+generation} projectId={projectId} actorUserId={user} csrfToken="isolated" className="pc-realtime-retention" summaryLabel="历史留存管理" points={[{pointId:'point-original',name:'隔离点位'}]}/></section></div>}
createRoot(document.getElementById('root')).render(<App/>);
