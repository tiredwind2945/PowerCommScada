// Real acquisition component, isolated mock configuration endpoints.
import React from 'react';
import {createRoot} from 'react-dom/client';
import {ScadaPoints} from '../features/points/ScadaPoints.jsx';
import '../workspaces/engineering/engineering.css';

const channel={id:'c1',name:'模拟采集通道',protocol:'iec104',commonAddress:1,enabled:true};
const point=(id,name,type,typeId,address,unit='')=>({id,name,type,typeId,address,unit,channelId:'c1',enabled:true});
const points=[point('status-1','模拟遥信','single_point',1,1),point('meas-1','模拟遥测','analog',13,2,'kV'),
  point('meas-2','反馈遥测','analog',13,3,'kV'),point('counter-1','模拟累计量','counter',15,4)];
const sha='a'.repeat(64),configuration={schemaVersion:1,channels:[channel],points,destinations:[],mappings:[]};
const requests=[],targets=[];
let configSha='';
globalThis.fetch=async(input,options={})=>{
  const url=new URL(input,'https://fixture.invalid'),path=url.pathname.replace('/api/forward-local/v1/','');
  const reply={schemaVersion:1,ok:true,generation:'3',sha256:sha,configuration};
  const state=()=>({schemaVersion:1,available:true,stale:false,editable:true,acquisitionGeneration:'3',acquisitionSha256:sha,
    catalogSha256:configSha,targets});
  if(path==='directory')return Response.json(reply);
  if(path==='catalog'){
    const kind=url.searchParams.get('kind'),type=url.searchParams.get('pointType');
    const rows=points.filter(p=>(!type||p.type===type)&&(!kind||kind==='signal'&&p.type==='single_point'
      ||kind==='measurementFamily'&&['analog','counter'].includes(p.type)));
    return Response.json({...reply,catalog:{points:rows,afterPointId:'',nextAfterPointId:null,pageNumber:1,count:rows.length}});
  }
  if(path==='control-targets')return Response.json(state());
  if(path==='control-targets/save'){
    const body=JSON.parse(options.body);requests.push(body);
    if(body.expectedCatalogSha256!==configSha||body.acquisitionSha256!==sha||options.headers['X-CSRF-Token']!=='fixture')
      return Response.json({code:'FENCE'},{status:409});
    const row={...body.target,targetId:'fixture-'+(targets.length+1),ca:1,editable:true};
    if(row.action==='setpoint')row.unit='kV';
    targets.push(row);configSha=String(targets.length).repeat(64);return Response.json(state());
  }
  throw Error('Unexpected fixture route '+path);
};
const context={projectId:'local-project',revisionId:'local-config',localForward:true,actorUserId:'tester',epoch:1,
  csrfToken:'fixture',editable:true,onSessionExpired:()=>{},onChanged:()=>{}};
createRoot(document.querySelector('#app')).render(<ScadaPoints context={context} embedded drawer fixedChannelId="c1"/>);
const pause=()=>new Promise(r=>setTimeout(r,25));
async function until(fn,message){for(let i=0;i<120;i++){const v=fn();if(v)return v;await pause();}throw Error(message);}
function check(ok,error){if(!ok)throw Error(error);}
function find(label){return [...document.querySelectorAll('button')].find(b=>b.textContent.trim()===label);}
async function click(label){const b=await until(()=>{const b=find(label);return b&&!b.disabled&&b.getAttribute('aria-disabled')!=='true'&&b;},'Unavailable: '+label);b.click();await pause();}
function change(control,value){
  const source=control instanceof HTMLSelectElement?HTMLSelectElement.prototype:HTMLInputElement.prototype;
  Object.getOwnPropertyDescriptor(source,'value').set.call(control,value);
  control.dispatchEvent(new Event(control instanceof HTMLSelectElement?'change':'input',{bubbles:true}));
}
function field(label){const found=[...document.querySelectorAll('label')].find(l=>l.textContent.startsWith(label));return found?.control||found?.querySelector('input,select');}
const result=document.querySelector('#result');
try{
  await until(()=>document.querySelector('tbody')?.textContent.includes('模拟遥信'),'Signal not shown');
  check([...document.querySelectorAll('[role=tab]')].map(t=>t.textContent.trim()).join()==='遥信,遥测,遥控,遥调','wrong tabs');
  await click('遥测');
  await until(()=>document.querySelector('tbody')?.textContent.includes('模拟累计量'),'counter hidden from measurement');
  await click('遥控');await click('添加遥控点');
  await until(()=>field('关联的单点遥信')?.querySelector('[value="status-1"]'),'signal choice missing');
  change(field('命令 IOA'),'51');change(field('关联的单点遥信'),'status-1');
  await click('保存遥控点');
  await until(()=>document.querySelector('.lac-table tbody')?.textContent.includes('51'),'remote control point not persisted');
  await click('遥调');await click('添加遥调点');
  await until(()=>field('关联的遥测点')?.querySelector('[value="meas-1"]'),'measurement choice missing');
  change(field('命令 IOA'),'52');change(field('关联的遥测点'),'meas-1');
  change(field('独立反馈遥测点'),'meas-2');
  change(field('最小值'),'16');change(field('最大值'),'30');change(field('步长'),'0.5');change(field('反馈允许偏差'),'0.1');
  await click('保存遥调点');
  await until(()=>document.querySelector('.lac-table tbody')?.textContent.includes('52'),'setpoint not persisted');
  check(requests.length===2&&requests[1].target.feedbackPointId==='meas-2','incorrect writes');
  check(!document.querySelector('.lac-table tbody').textContent.includes('51'),'control row leaked into setpoint tab');
  result.dataset.status='passed';result.textContent='PASS: acquisition tabs, counters, control and setpoint saves through configuration only';
}catch(error){result.dataset.status='failed';result.textContent='FAIL: '+error.message;}
