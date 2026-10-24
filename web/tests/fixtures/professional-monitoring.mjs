// Explicit in-memory input through the production projection; no API or equipment traffic.
import {catalog} from '../../../tests/tools/specialized-monitoring/catalog.mjs';
import {createMonitoring} from '../../features/auxiliary/monitoring.mjs';
import {projectAuxiliarySnapshot} from '../../features/auxiliary/projection.mjs';
export function professionalFixture(){
  const fixture=catalog(),points=[],readings={};
  const directory={schemaVersion:1,projectId:'p',stations:[{stationId:'s',name:'专业监视隔离验证站',code:'TEST',description:''}],areas:fixture.zones.map((zone,index)=>({...zone,stationId:'s',parentAreaId:'',type:'general',description:'',sortOrder:index})),equipment:[],auxiliaryPresentation:{schemaVersion:1,enabledModules:['security','monitoring','power','water','general']}};
  for(const source of fixture.devices){
    const inputs=fixture.points.filter(point=>point.deviceId===source.id);
    const equipment={equipmentId:source.id,name:source.name,stationId:'s',areaId:source.zoneAreaId||'',category:source.module,code:source.id,description:'隔离内存输入',configurationStatus:'ready',attributeDefinitions:[],attributeValues:[],slots:[],pointBindings:[],auxiliaryMonitoring:{...createMonitoring(source.profileId),zoneAreaId:source.zoneAreaId||'',signals:[]}};
    for(const input of inputs){
      const pointId=input.sourcePointId,slotId=input.key;
      equipment.slots.push({slotId,name:input.label,unit:input.unit,allowedPointTypes:[input.type],required:false});
      equipment.pointBindings.push({bindingId:pointId+'-binding',slotId,pointId});
      equipment.auxiliaryMonitoring.signals.push({role:input.key,slotId,...(input.type==='single_point'?{activeValue:input.activeValue}:{})});
      points.push({pointId,name:input.name,unit:input.unit,metadataRevisionId:'r',sourceStatus:'active',canReadRealtime:true,sources:[{nodeId:'n',channelId:input.channelId,bindingId:pointId+'-source',enabled:true}]});
      readings[JSON.stringify(['n',pointId])]={confirmed:true,state:{configRevision:'r',availability:'current',point:{value:{kind:input.type==='single_point'?'singlePoint':'float64',value:input.value},quality:{validity:'good',freshness:'fresh',test:false,substituted:false},sourceTime:{seconds:'1792100000',nanos:0},receivedTime:{seconds:'1792100002',nanos:17}}}};
    }
    directory.equipment.push(equipment);
  }
  directory.equipment.push({equipmentId:'other',name:'其他泵阀设备',stationId:'s',areaId:'',category:'water',code:'other',description:'未装配专用模型',configurationStatus:'pending',attributeDefinitions:[],attributeValues:[],slots:[],pointBindings:[]});
  return {directory,points,readings,snapshot:(options={})=>projectAuxiliarySnapshot({directory,revisionId:'r',projectName:'专业监视验证',points,readings,alarms:[],...options})};
}
