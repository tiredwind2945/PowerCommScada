import {createMonitoring} from '../features/auxiliary/monitoring.mjs';
export function monitoringLinksFixture(){
 const directory={schemaVersion:1,projectId:'p',stations:[{stationId:'s',name:'关联监视隔离站',code:'TEST',description:''}],areas:[],equipment:[]},points=[],readings={};
 const add=(id,name,profile,roles,related=[])=>{
  const device={equipmentId:id,stationId:'s',areaId:'',name,category:'general',code:id,description:'内存目录和点流，不接现场、媒体或巡视平台',configurationStatus:'ready',attributeDefinitions:[],attributeValues:[],slots:[],pointBindings:[],auxiliaryMonitoring:{...createMonitoring(profile),relatedEquipmentIds:related,signals:[]}};
  for(const role of roles){
   const text=role==='result',pointId=id+'-'+role;
   device.slots.push({slotId:role,name:role,allowedPointTypes:[text?'text':'single_point'],unit:'',required:false});device.pointBindings.push({bindingId:id+'-'+role+'-eq',slotId:role,pointId});device.auxiliaryMonitoring.signals.push({role,slotId:role,...(!text?{activeValue:role!=='fire'}:{})});
   points.push({pointId,name:device.name+' '+role,unit:'',valueKind:text?'text':'single_point',metadataRevisionId:'r',metadataUnavailable:false,sourceStatus:'active',sources:[{nodeId:'n',channelId:'c',bindingId:pointId+'-input',enabled:true}],canReadRealtime:true,canReadHistory:false,historySources:[]});
   readings[JSON.stringify(['n',pointId])]={confirmed:true,state:{configRevision:'r',availability:'current',point:{value:text?{kind:'text',value:'巡视结果原文 <img src=x onerror=alert(1)>'}:{kind:'singlePoint',value:role==='fire'?false:id!=='camera0'},quality:{validity:'good',freshness:'fresh',test:false,substituted:false},sourceTime:null,receivedTime:{seconds:'1792100000',nanos:17}}}};
  }
  directory.equipment.push(device);
 };
 add('fire1','消防主机1','fireController',['fire'],['camera0','camera1','camera2','camera3','patrol']);add('fire2','消防主机2','fireController',['fire'],['camera0']);
 for(let i=0;i<4;i++)add('camera'+i,'同名视频源','camera',['online']);add('patrol','巡视设备','patrol',['online','result']);
 return {directory,points,readings};
}
