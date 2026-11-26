// Production monitoring workspace; API responses are confined to this fixture.
import React from 'react';
import {createRoot} from 'react-dom/client';
import {AuxiliaryBusinessFrame} from '../features/auxiliary/v2/AuxiliaryBusinessFrame.jsx';
import {MonitorWorkspace} from '../workspaces/ops/MonitorWorkspace.jsx';
import {createStation,createEquipment} from '../features/equipment/model.mjs';
import {createScene,createElement} from '../features/screens/model.mjs';
import '../hosts/scada/scada.css';
import '../app/app-shell.css';
const business=new URLSearchParams(location.search).get('business')||'auxiliary';
const directory={schemaVersion:1,projectId:'p',stations:[{...createStation(),stationId:'s',name:'测试站',code:'S'}],areas:[],equipment:Array.from({length:22},(_,index)=>({...createEquipment('s'),equipmentId:index?'e'+index:'e',name:'在线监测设备'+(index+1),code:'M'+(index+1),category:'monitoring',configurationStatus:'ready',slots:[],pointBindings:[]}))};
const floor=createScene('p','floor-1','一层位置图');floor.elements=[{...createElement('roundRectangle',100,100),equipmentId:'e'}];
const diagram=createScene('p','diagram-1','集控接线图');diagram.elements=[{...createElement('text',100,100),text:'唯一组态运行画面'}];
window.fixture={calls:[],denied:false};
const originalFetch=window.fetch;
window.fetch=async(url,options={})=>{
 const u=new URL(url,location.href);if(!u.pathname.startsWith('/api/'))return originalFetch(url,options);
 window.fixture.calls.push({path:u.pathname,method:options.method||'GET'});
 const response=(body,status=200)=>new Response(JSON.stringify(body),{status,headers:{'Content-Type':'application/json'}});
 if(u.pathname==='/api/v1/runtime/catalog/projects')return response({schemaVersion:1,purpose:'equipment',projects:[{projectId:'p',name:'测试站',status:'active',activeRevisionId:'r'}],nextAfterProjectId:null});
 if(u.pathname==='/api/v1/projects')return response({schemaVersion:'1',projects:[{projectId:'p',name:'测试站'}],nextAfterProjectId:null});
 if(u.pathname==='/api/v2/equipment/catalog')return window.fixture.denied?response({message:'设备权限已撤销'},403):response({schemaVersion:2,projectId:'p',revisionId:'r',rowVersion:'1',scopeGraphVersion:'1',projectionOnly:true,projectScheme:'custom',directory,nextCursor:null});
 if(u.pathname==='/api/v1/alarms/states')return response({schemaVersion:1,projectId:'p',configRevision:'r',states:[]});
 if(u.pathname==='/api/v1/auxiliary/locations/published'||u.pathname==='/api/v1/screens/published'){
  const scene=u.pathname.includes('auxiliary')?floor:diagram;
  return response(u.searchParams.has('screenId')?{schemaVersion:1,projectId:'p',revisionId:'r',rowVersion:'1',scene}:{schemaVersion:1,projectId:'p',revisionId:'r',screens:[{screenId:scene.screenId,name:scene.name,rowVersion:'1'}]});
 }
 return response({message:'夹具禁止未声明的接口'},404);
};
const root=createRoot(document.getElementById('root'));let generation=0;
function render(){
 const content=<MonitorWorkspace key={generation++} context={{business,visible:true,projectId:'p',embeddedShell:true,autoSelectFirst:true}}/>;
 root.render(business==='auxiliary'?<AuxiliaryBusinessFrame path="/ops" context={{workspaces:[]}} session={{}} onRuntimeAction={action=>document.querySelector('.aux-prototype-host')?.shadowRoot?.querySelector(`[data-action="${action}"]`)?.click()}>{content}</AuxiliaryBusinessFrame>:content);
}
window.fixture.refresh=render;render();
