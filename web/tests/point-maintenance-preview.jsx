import React from 'react';
import {createRoot} from 'react-dom/client';
import {ProjectSetup} from '../workspaces/engineering/ProjectSetup.jsx';
import {emptySetup} from '../features/project/setup-client.mjs';
import '../workspaces/engineering/engineering.css';
import '../hosts/scada/scada.css';
import '../app/management-theme.css';
import '../app/central-theme.css';

const setup=emptySetup('project-1','central');
setup.sources=[{channelId:'channel-1',name:'IEC104_简版点表_PLANT_C_超长通道名称',stationCode:'station-1',stationName:'变电站',files:[]}];
let point={pointId:'point-1',name:'主变高压侧电压',type:'analog',unit:'kV',rowVersion:'1',iec104Inputs:[{bindingId:'binding-1',channelId:'channel-1',ioa:1001,typeId:13,enabled:true}],historyPolicy:null};
let version=1;
let present=true;
globalThis.fetch=async (input,options={})=>{
  const url=new URL(input,location.href);
  const identity={schemaVersion:'1',projectId:'project-1',revisionId:'draft-1'};
  let body;
  if(url.pathname==='/api/v1/engineering/setup') body={...identity,revisionRowVersion:String(version),setupRowVersion:'1',nodeIds:[],projectName:'默认工程',setup};
  else if(url.pathname==='/api/v1/runtime/catalog/points') body={schemaVersion:1,purpose:'realtime',projectId:'project-1',activeRevisionId:'published',points:[{pointId:'point-1',name:'主变高压侧电压',unit:'kV',valueKind:'analog',metadataRevisionId:'published',metadataUnavailable:false,sourceStatus:'active',canReadRealtime:true,canReadHistory:true,sources:[{nodeId:'node-1',channelId:'channel-1',bindingId:'binding-1',enabled:true}],historySources:[]}],nextAfterPointId:null};
  else if(url.pathname==='/api/v1/realtime/points/set') body={schemaVersion:1,projectId:'project-1',points:[{nodeId:'node-1',pointId:'point-1',availability:'current',state:{schemaVersion:1,projectId:'project-1',nodeId:'node-1',instanceId:'instance-1',configRevision:'published',streamId:'stream-1',sessionEpoch:'1',nextSequence:'2',availability:'current',point:{pointId:'point-1',bindingId:'binding-1',channelId:'channel-1',sourceGeneration:'1',value:{kind:'float64',value:110.28},quality:{validity:'good',freshness:'fresh',test:false,substituted:false,raw:null},sourceTime:null,receivedTime:{seconds:'1',nanos:0}}}}]};
  else if(url.pathname==='/api/v1/draft-points/list') {const visible=present&&(!url.searchParams.get('text')||point.name.includes(url.searchParams.get('text'))||point.pointId.includes(url.searchParams.get('text')))?[point]:[];body={...identity,revisionRowVersion:String(version),points:visible,nextAfterPointId:null,...(url.searchParams.has('page')?{pageNumber:1,pageSize:Number(url.searchParams.get('limit')||50),totalCount:visible.length,totalPages:1,afterPointId:null}:{})};}
  else if(url.pathname==='/api/v1/draft-points'&&options.method==='PUT') {const data=JSON.parse(options.body);point.name=data.name;point.unit=data.unit;point.iec104Inputs=data.iec104Inputs;point.historyPolicy=data.historyPolicy;point.rowVersion=String(Number(point.rowVersion)+1);version++;body={...identity,...point};}
  else if(url.pathname==='/api/v1/draft-points'&&options.method==='POST') {const data=JSON.parse(options.body);if(data.expectedRevisionRowVersion!==String(version))return new Response(JSON.stringify({code:'DRAFT_POINT_CONFLICT',message:'版本已变化'}),{status:409,headers:{'Content-Type':'application/json'}});point={pointId:data.pointId,name:data.name,type:data.type,unit:data.unit,iec104Inputs:data.iec104Inputs,historyPolicy:data.historyPolicy,rowVersion:'1'};present=true;version++;body={...identity,...point};}
  else if(url.pathname==='/api/v1/draft-points'&&options.method==='DELETE') {const data=JSON.parse(options.body);if(data.expectedRevisionRowVersion!==String(version)||data.expectedPointRowVersion!==point.rowVersion)return new Response(JSON.stringify({code:'DRAFT_POINT_CONFLICT',message:'版本已变化'}),{status:409,headers:{'Content-Type':'application/json'}});present=false;version++;body={...identity,pointId:point.pointId,deleted:true,revisionRowVersion:String(version)};}
  else return new Response(JSON.stringify({message:'fixture: no route'}),{status:404,headers:{'Content-Type':'application/json'}});
  return new Response(JSON.stringify(body),{status:200,headers:{'Content-Type':'application/json'}});
};
const pointContext={projectId:'project-1',csrfToken:'fixture',epoch:1,activeRevisionId:'published',editable:true,onChanged(){},onSessionExpired(){}};
createRoot(document.getElementById('root')).render(<div className="pc-app-shell" data-business="central"><div className="scada-workspace"><div className="workspace-panel"><div id="engineering-panel"><ProjectSetup context={{business:'central',visible:true,epoch:1,actorUserId:'fixture',csrfToken:'fixture',revisionId:'draft-1',project:{projectId:'project-1',name:'默认工程',status:'active',activeRevisionId:'published'},pointContext,onPendingChange(){},onPublish(){document.body.dataset.published='requested';}}}/></div></div></div></div>);
