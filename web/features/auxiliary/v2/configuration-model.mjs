import {createLightingScenes,validateLightingScene} from './lighting-scenes.mjs';
// Local review drafts only. No runtime activation, credentials, or command dispatch.
export const CONFIG_STORAGE_KEY='powercomm.aux-review.v2.configuration.v1';
export const CONFIG_SECTIONS=[
 {id:'project',label:'工程与页面',group:'工程基础',icon:'building',workspace:'engineering'},
 {id:'alarms',label:'告警配置',group:'业务策略',icon:'alarm',workspace:'engineering'},
 {id:'linkages',label:'联动策略',group:'业务策略',icon:'layers',workspace:'engineering'},
 {id:'equipment',label:'设备策略',group:'业务策略',icon:'clock',workspace:'engineering'},
 {id:'lightingScenes',label:'照明场景',group:'业务策略',icon:'lighting',workspace:'engineering',parent:'equipment'},
 {id:'security',label:'安防与门禁',group:'安防配置',icon:'security',workspace:'engineering'},
 {id:'inspectionTemplates',label:'巡检模板',group:'运维配置',icon:'list',workspace:'engineering'},
 {id:'reportTemplates',label:'报表配置',group:'运维配置',icon:'chart',workspace:'engineering'},
 {id:'accessGrants',label:'通行管理',group:'安防作业',icon:'door',workspace:'ops'},
 {id:'inspectionPlans',label:'巡检管理',group:'运行作业',icon:'list',workspace:'ops'},
 {id:'reportPlans',label:'报表中心',group:'运行作业',icon:'chart',workspace:'ops'}
];
export const cloneReview=value=>JSON.parse(JSON.stringify(value));
export function createReviewProject(devices){
 const first=type=>devices.find(device=>device.type===type)?.id||'';
 const sensor=devices.find(device=>device.id==='t2')||devices.find(device=>device.type==='sensor');
 const air=first('air'),light=first('light'),door=first('door'),fan=first('fan');
 return {draftRevision:1,savedAt:null,lightingScenes:createLightingScenes(devices),
  alarms:sensor?[{id:'alarm-temperature',name:`${sensor.room}高温告警`,deviceId:sensor.id,metric:'temperature',upper:32,lower:5,deadband:1,delay:30,severity:'一般',notification:'站内提醒',maintenance:'有期限的人工检修抑制',note:'演示规则，阈值需按目标站点确认。',enabled:true}]:[],
  linkages:sensor&&fan?[{id:'link-temperature-fan',name:'蓄电池室高温通风',deviceId:sensor.id,metric:'temperature',operator:'≥',threshold:32,delay:30,targetId:fan,action:'启动',failure:'停止后续动作并提示',unknown:'不执行并提示',enabled:false}]:[],
  equipment:[...(air?[{id:'policy-air',name:'工作日空调运行时段',type:'air',deviceId:air,days:'工作日',start:'08:00',end:'18:00',crossDay:false,startAction:'启动',endAction:'恢复原自动策略',priority:20,enabled:false}]:[]),...(light?[{id:'policy-light',name:'站区夜间照明',type:'light',deviceId:light,days:'每天',start:'18:00',end:'06:00',crossDay:true,startAction:'开启',endAction:'关闭',priority:10,enabled:false}]:[])],
  security:door?[{id:'security-door',name:'站区门禁与防区策略',deviceId:door,zone:'控制楼入口防区',accessWindow:'工作日 08:00–18:00',armTime:'18:30',disarmTime:'07:30',timeout:300,alarmResponse:'关联视频核实并提示',enabled:false}]:[],
  inspectionTemplates:[{id:'inspection-standard',name:'站内辅助设备例行巡视',scope:'环境、照明及排水设备',items:'核对温湿度、水浸、水位及设备运行反馈',criterion:'缺数单列，异常需人工复核',version:'R12 · 示例',enabled:true}],
  reportTemplates:[{id:'report-daily',name:'辅控运行日报',period:'日报',metrics:'环境越限、告警处置、设备运行状态',quality:'坏质量与缺数单列',aggregation:'按站点与区域汇总',version:'R12 · 示例',enabled:true}],
  accessGrants:door?[{id:'access-demo',name:'检修人员临时通行',person:'检修人员 A（示例）',deviceId:door,credential:'演示凭证 DEMO-01',validFrom:'2026-10-20T08:00',validTo:'2026-10-20T18:00',reason:'例行检修 · 授权流程评审',enabled:false}]:[],
  inspectionPlans:[{id:'plan-inspection',name:'工作日例行巡视计划',templateId:'inspection-standard',days:'工作日',time:'09:00',owner:'运维班组（示例）',enabled:false}],
  reportPlans:[{id:'plan-report',name:'每日运行日报生成计划',templateId:'report-daily',days:'每天',time:'08:00',format:'浏览器预览',enabled:false}]
 };
}

const validTime=value=>/^([01]\d|2[0-3]):[0-5]\d$/.test(value||'');
const numeric=value=>value!==''&&value!==null&&value!==undefined&&Number.isFinite(Number(value));
export function validateReviewRecord(section,record,devices,baseline,draft=baseline){
 if(section==='lightingScenes')return validateLightingScene(record,devices);
 const errors=[];
 if(!String(record.name||'').trim())errors.push('请填写名称。');
 if(String(record.name||'').length>80)errors.push('名称最多80个字符。');
 if(Object.values(record).some(value=>typeof value==='string'&&value.length>600))errors.push('单个文本字段最多600个字符。');
 if(Object.hasOwn(record,'enabled')&&typeof record.enabled!=='boolean')errors.push('启用意图必须是明确的勾选状态。');
 if(Object.hasOwn(record,'deviceId')&&!(section==='equipment'&&record.type==='light'&&record.startSceneId&&record.endSceneId)&&!devices.some(device=>device.id===record.deviceId))errors.push('请选择当前站点已配置的设备。');
 if(section==='alarms'){
  const device=devices.find(device=>device.id===record.deviceId);
  const metric=record.metric||'temperature';
  if(!['temperature','humidity'].includes(metric)||device?.type!=='sensor')errors.push('请选择支持所选量测的温湿度设备。');
  if(!numeric(record.upper)&&!numeric(record.lower))errors.push('至少填写一个有效上限或下限。');
  if(record.upper!==''&&!numeric(record.upper)||record.lower!==''&&!numeric(record.lower))errors.push('上下限必须是有效数值。');
  if(numeric(record.upper)&&numeric(record.lower)&&Number(record.lower)>=Number(record.upper))errors.push('下限必须小于上限。');
  if(!numeric(record.deadband)||Number(record.deadband)<0)errors.push('回差必须为非负数。');
  if(metric==='humidity'&&[record.upper,record.lower].some(value=>numeric(value)&&(Number(value)<0||Number(value)>100)))errors.push('湿度阈值范围为0–100%。');
  if(!['一般','严重','危急'].includes(record.severity))errors.push('请选择有效的告警等级。');
 }
 if(['alarms','linkages'].includes(section)&&(!numeric(record.delay)||Number(record.delay)<0||Number(record.delay)>3600))errors.push('延时应为0–3600秒。');
 if(section==='linkages'){
  if(!devices.some(device=>device.id===record.targetId&&['fan','air','light','pump'].includes(device.type)))errors.push('请选择当前站点支持的动作设备。');
  if(!numeric(record.threshold))errors.push('请填写有效的触发阈值。');
  if(devices.find(device=>device.id===record.deviceId)?.type!=='sensor'||!['temperature','humidity'].includes(record.metric))errors.push('触发量测与设备不匹配。');
  if(!['≥','≤'].includes(record.operator))errors.push('请选择有效的比较关系。');
  if(!(devices.find(device=>device.id===record.targetId)?.type==='light'?['开启','关闭']:['启动','停止']).includes(record.action))errors.push('动作与目标设备类型不匹配。');
 }
 if(section==='equipment'){
  if(!(record.type==='light'&&record.startSceneId&&record.endSceneId)&&devices.find(device=>device.id===record.deviceId)?.type!==record.type)errors.push('策略设备与设备类型不匹配。');
  for(const key of ['startSceneId','endSceneId'])if(record[key]&&(record.type!=='light'||!draft?.lightingScenes?.some(scene=>scene.id===record[key])))errors.push('计划引用的照明场景不存在，请重新选择。');
  if(record.type==='light'&&devices.find(device=>device.id===record.deviceId)?.dutyLighting&&(!record.startSceneId&&record.startAction==='关闭'||!record.endSceneId&&record.endAction==='关闭'))errors.push('值守回路不能加入关灯计划，请选择保留照明的场景。');
  if(!validTime(record.start)||!validTime(record.end))errors.push('请填写有效的开始与结束时间。');
  else if(record.start===record.end)errors.push('开始与结束时间不能相同。');
  else if(record.end<record.start&&!record.crossDay)errors.push('结束时间早于开始时间，请勾选跨日至次日。');
  if(!numeric(record.priority)||Number(record.priority)<1||Number(record.priority)>100)errors.push('优先级范围为1–100。');
  if(!(record.type==='light'?['开启','关闭']:['启动','停止']).includes(record.startAction))errors.push('开始动作与设备类型不匹配。');
  if(!(record.type==='light'?['关闭','恢复原自动策略']:['停止','恢复原自动策略']).includes(record.endAction))errors.push('结束动作与设备类型不匹配。');
 }
 if(section==='security'){
  if(!validTime(record.armTime)||!validTime(record.disarmTime))errors.push('请填写有效的布撤防时间。');
  if(!numeric(record.timeout)||Number(record.timeout)<1||Number(record.timeout)>86400)errors.push('门开超时应为1–86400秒。');
  if(!String(record.zone||'').trim())errors.push('请填写所属防区。');
  if(record.armTime===record.disarmTime)errors.push('计划布防与撤防时间不能相同。');
 }
 if(['security','accessGrants'].includes(section)&&devices.find(device=>device.id===record.deviceId)?.type!=='door')errors.push('请选择已配置的门禁设备。');
 if(section==='accessGrants'){
  if(!String(record.person||'').trim()||!String(record.credential||'').trim())errors.push('请填写人员与演示凭证。');
  if(!Number.isFinite(Date.parse(record.validFrom))||!Number.isFinite(Date.parse(record.validTo))||Date.parse(record.validTo)<=Date.parse(record.validFrom))errors.push('有效期结束时间必须晚于开始时间。');
  if(!String(record.reason||'').trim())errors.push('请填写授权事由。');
 }
 if(['inspectionPlans','reportPlans'].includes(section)){
  if(!validTime(record.time))errors.push('请填写有效的计划时间。');
  const templates=section==='inspectionPlans'?baseline.inspectionTemplates:baseline.reportTemplates;
  if(!templates.some(template=>template.id===record.templateId))errors.push('请选择示例已发布基线中的模板。');
 }
 if(['equipment','inspectionPlans','reportPlans'].includes(section)&&!['每天','工作日','周末'].includes(record.days))errors.push('请选择有效的执行日期。');
 if(section==='inspectionTemplates'&&(!String(record.items||'').trim()||!String(record.criterion||'').trim()))errors.push('请填写巡检项目与判据。');
 if(section==='reportTemplates'&&!String(record.metrics||'').trim())errors.push('请填写统计指标。');
 return [...new Set(errors)];
}

export function evaluateReviewCondition(record,devices,getQuality){
 const device=devices.find(device=>device.id===record.deviceId);
 if(!device||!getQuality(device).valid||device[record.metric]===undefined)return {state:'unknown',text:'数据未知，条件不参与判断，动作不执行。'};
 const value=Number(device[record.metric]),limit=Number(record.threshold);
 if(!Number.isFinite(value)||!numeric(record.threshold))return {state:'unknown',text:'量测或阈值无效，无法试算。'};
 const matches=record.operator==='≤'?value<=limit:value>=limit;
 return {state:matches?'matched':'unmatched',text:`当前样本 ${value}${record.metric==='humidity'?'%':'℃'} ${record.operator} ${limit}${record.metric==='humidity'?'%':'℃'}：${matches?'满足条件':'未满足条件'}。仅试算，不执行动作或模拟延时。`};
}
