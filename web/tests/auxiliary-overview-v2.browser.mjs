// Isolated presentation fixture. Never loaded by the production host.
import {projectAuxiliarySnapshot} from '../features/auxiliary/projection.mjs';
import {cardDefinitions} from '../features/auxiliary/device-cards/definitions.mjs';
import {mountAuxiliarySurface} from '../features/auxiliary/native/runtime.mjs';
const host=document.querySelector('#surface');
  const typeIds=['smoke','door','oil','sensor','light','pump'],counts=[8,6,4,9,6,3],points=[],readings={};
  const equipment=typeIds.flatMap((typeId,index)=>Array.from({length:counts[index]},(_,i)=>{
    const type=cardDefinitions.find(type=>type.id===typeId),equipmentId=typeId+i,roles=type.roles.filter(role=>role.required);
    const slots=roles.map(role=>({slotId:role.id,name:role.name,unit:role.unit,allowedPointTypes:[role.type==='analog'?'analog':'single_point']}));
    const pointBindings=roles.map(role=>{const pointId=equipmentId+'.'+role.id;points.push({pointId,metadataRevisionId:'r',sourceStatus:'active',canReadRealtime:true,sources:[{nodeId:'n',channelId:'c',bindingId:pointId,enabled:true}]});readings[JSON.stringify(['n',pointId])]={confirmed:true,state:{availability:'current',configRevision:'r',point:{value:role.type==='analog'?{kind:'float64',value:24.5}:{kind:'singlePoint',value:false},quality:{validity:'good',freshness:'fresh',test:false,substituted:false},sourceTime:{seconds:'1792100000',nanos:0},receivedTime:{seconds:'1792100000',nanos:0}}}};return {slotId:role.id,pointId};});
    return {equipmentId,stationId:'s',areaId:'',code:equipmentId,name:(typeId==='smoke'?'烟感':'设备')+i,category:type.category,configurationStatus:'ready',slots,pointBindings};
  }));
  const directory={projectId:'p',stations:[{stationId:'s',code:'S',name:'隔离验证站 · 非现场数据'}],areas:[],equipment};
  const snapshot=()=>projectAuxiliarySnapshot({directory,revisionId:'r',points,readings,alarms:[]});

const page=mountAuxiliarySurface(host,{snapshot:snapshot(),linkageRuntime:true,asset:name=>'/features/auxiliary/assets/'+name,onRendered(root){const map=root.querySelector('[data-aux-overview-root]');if(map&&!map.childNodes.length){const p=document.createElement('p');p.className='empty';p.textContent='隔离验证：此处由正式工程底图组件加载已发布位置图。';map.append(p);}const control=root.querySelector('[data-aux-control-root]');if(control&&!control.childNodes.length){const p=document.createElement('p');p.textContent='隔离验证：设备控制由正式 ControlRuntime 装配，本页不发送命令。';control.append(p);}}});
const checks=[];
const control=host.querySelector('[data-device-control]');control.click();
const portal=host.querySelector('[data-aux-control-root]'),content=portal.firstChild;
for(let i=0;i<10;i++)page.update(snapshot());
checks.push(['设备控制内容跨实时刷新保持',portal.isConnected&&portal.firstChild===content]);
host.querySelector('[data-action="close"]').click();
checks.push(['关闭详情移除控制插槽',!host.querySelector('[data-aux-control-root]')]);
const result=document.createElement('output');result.id='v2-verification';result.style.position='fixed';result.style.bottom='0';result.style.right='12px';result.style.zIndex='100';result.textContent=checks.map(([name,pass])=>`${pass?'通过':'失败'}：${name}`).join(' · ');document.body.append(result);
