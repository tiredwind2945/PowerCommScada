// Production React view and existing location component; all API data is in memory.
import React,{useState} from 'react';
import {createRoot} from 'react-dom/client';
import {AuxiliaryView} from '../features/auxiliary/AuxiliaryView.jsx';
import {createScene,createElement,validateScene} from '../features/screens/model.mjs';
const projectId='navigation-fixture';
const modules=['environment','monitoring','security','fire','water','lighting'];
const equipment=modules.flatMap(category=>[1,2,3].map(n=>({equipmentId:`${category}-${n}`,stationId:'station',areaId:'',code:`${category}-${n}`,name:`隔离${category}设备${n}`,category,configurationStatus:'ready',attributeDefinitions:[],attributeValues:[],slots:[],pointBindings:[]})));
const directory={schemaVersion:1,projectId,stations:[{stationId:'station',name:'导航入口隔离核验站',code:'TEST',description:''}],areas:[],equipment};
const scenes=[1,2,3].map(n=>{
 const scene=createScene(projectId,'floor-'+n,`控制楼 ${n}F 平面图`);
 scene.elements=[{...createElement('rectangle',60,60),width:1050,height:550,fill:'#0b315a',stroke:'#409bd3'}, {...createElement('text',110,90),text:`控制楼 ${n}F · 隔离平面图`,width:700,height:50,stroke:'#8fddff'},...modules.map((category,i)=>({...createElement('ellipse',160+i*140,250),equipmentId:`${category}-${n}`}))];
 if(validateScene(scene).length)throw Error(validateScene(scene).join(','));return scene;
});
scenes.push(createScene(projectId,'ordinary-screen','普通监视画面，不进入位置树'));
let denied=false,revisionId='r';const calls=[],nativeFetch=window.fetch;
const json=(value,status=200)=>new Response(JSON.stringify(value),{status,headers:{'Content-Type':'application/json'}});
window.fetch=async(url,options={})=>{
 const u=new URL(url,location.href);if(!u.pathname.startsWith('/api/'))return nativeFetch(url,options);
 calls.push({path:u.pathname,screenId:u.searchParams.get('screenId'),method:options.method||'GET'});const output=document.querySelector('output');if(output)output.textContent=JSON.stringify(calls);
 if(options.method&&options.method!=='GET')return json({message:'隔离夹具禁止写入'},403);
 if(denied)return json({message:'隔离位置图权限已撤销'},403);
 if(u.pathname==='/api/v1/auxiliary/locations/published'){
  const screenId=u.searchParams.get('screenId');return json({schemaVersion:1,projectId,revisionId,revisionRowVersion:'1',...(screenId?{rowVersion:'1',scene:scenes.find(s=>s.screenId===screenId)}:{screens:scenes.map(s=>({screenId:s.screenId,name:s.name,rowVersion:'1'}))})});
 }
 return json({message:'隔离夹具未开放此能力'},404);
};
function App(){
 const [tick,setTick]=useState(0),[rev,setRev]=useState('r');
 return <><header className="fixture"><strong>位置导航 · 隔离数据</strong><button onClick={()=>setTick(n=>n+1)}>刷新点值</button><button onClick={()=>{denied=true;setTick(n=>n+1);}}>撤销位置图权限</button><button onClick={()=>{denied=false;revisionId='r';setRev('r');setTick(n=>n+1);}}>恢复权限</button><button onClick={()=>{revisionId='new-r';setRev(revisionId);}}>切换修订</button><span>更新 {tick}</span></header><output hidden/><div id="surface"><AuxiliaryView directory={directory} projectName="位置导航隔离核验站" revisionId={rev} points={[]} readings={{}} alarms={[]} embeddedShell onRefresh={()=>setTick(n=>n+1)}/></div></>;
}
createRoot(document.getElementById('root')).render(<App/>);
