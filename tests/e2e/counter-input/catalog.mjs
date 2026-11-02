// Independent read-only trial. The completed 38/117 point fixtures stay frozen.
export const revisionId='counter-input-readonly-v1';
export {pointCsv} from '../specialized-monitoring/catalog.mjs';
export function catalog(){
  const devices=[{id:'arrester',profileId:'arrester',name:'模拟避雷器累计量'},{id:'breaker',profileId:'breaker',name:'模拟断路器累计量'}];
  const inputs=[{role:'dischargeCount',label:'放电计数',typeId:15,value:16777217,alternateValue:16777218},
    {role:'operationCount',label:'动作计数',typeId:37,value:2147483647,alternateValue:-2147483648}];
  return {schemaVersion:1,scenarioProfile:'counter-input',purpose:'simulation',readOnly:true,
    projectId:'default-project',nodeId:'counter-input-node',name:'累计量只读 IEC104 点表与历史验收',
    source:{kind:'synthetic',description:'独立隔离模拟；计数与地址为测试输入'},
    modules:{monitoring:'专业监测'},devices,updateIntervalMs:200,sourceTimeOffsetMillis:2000,
    points:inputs.map((source,index)=>({...source,sourcePointId:devices[index].id+'.'+source.role,
      equipmentCode:devices[index].id,equipmentName:devices[index].name,deviceId:devices[index].id,
      profileId:devices[index].profileId,category:'monitoring',propertyCode:source.role,
      name:devices[index].name+' · '+source.label,type:'counter',unit:'次',ioa:50001+index,channelId:'counter-monitoring',
      historyPolicy:{schemaVersion:1,onValueChange:true,onQualityChange:true,periodicMillis:null,maximumGapMillis:null,floatDeadband:0,inputSource:'realtime'}}))};
}
