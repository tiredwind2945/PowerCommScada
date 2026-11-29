import {auxiliaryAsset} from '../features/auxiliary/native-assets.mjs';
// Real projection/native runtime in an isolated browser, no equipment, database or API calls.
import {projectAuxiliarySnapshot} from '../features/auxiliary/projection.mjs';
import {createMonitoring} from '../features/auxiliary/monitoring.mjs';
import {mountAuxiliarySurface} from '../features/auxiliary/v2/runtime.mjs';
const host=document.querySelector('#surface'),result=document.querySelector('#result'),checks=[];
const check=(name,pass)=>{checks.push({name,pass:!!pass});if(!pass)throw Error(name);};
const directory={schemaVersion:1,projectId:'p',stations:[{stationId:'s',name:'消防安防隔离验证站',code:'TEST',description:''},{stationId:'other',name:'其他站',code:'OTHER',description:''}],areas:[{areaId:'install',stationId:'s',parentAreaId:'',type:'general',name:'设备安装区域',code:'',description:'',sortOrder:0},...['z1','z2'].map(areaId=>({areaId,stationId:'s',parentAreaId:'',type:'general',name:'同名业务防区',code:'',description:'',sortOrder:0}))],equipment:[]};
const points=[],readings={};
function add(id,name,profileId,signal,value,extra={},stationId='s'){
 const equipment={equipmentId:id,name,stationId,areaId:stationId==='s'?'install':'',code:id,category:'general',description:'隔离内存目录验证',configurationStatus:signal?'ready':'pending',attributeDefinitions:[],attributeValues:[],slots:[],pointBindings:[]};
 if(profileId)equipment.auxiliaryMonitoring={...createMonitoring(profileId),...extra,signals:signal?[{role:signal,slotId:signal,activeValue:signal==='fire'||signal==='open'?false:true}]:[]};
 if(signal){
  const pointId=id+'-'+signal;
  equipment.slots=[{slotId:signal,name:signal,unit:'',allowedPointTypes:['single_point'],required:false}];equipment.pointBindings=[{bindingId:id+'-binding',slotId:signal,pointId}];
  points.push({pointId,name:id,unit:'',metadataRevisionId:'r',sourceStatus:'active',canReadRealtime:true,sources:[{nodeId:'n',channelId:'c',bindingId:id+'-source',enabled:true}]});
  readings[JSON.stringify(['n',pointId])]={confirmed:true,state:{configRevision:'r',availability:'current',point:{value:{kind:'singlePoint',value},quality:{validity:'good',freshness:'fresh',test:false,substituted:false},sourceTime:null,receivedTime:{seconds:'1792100000',nanos:1}}}};
 }
 directory.equipment.push(equipment);
}
add('c1','同名消防主机','fireController','fire',true);
add('c2','同名消防主机','fireController','fire',true);
for(const [id,controller,zone,value] of [['a','c1','z1',false],['b','c2','z1',false],['off','c1','z2',true],['unknown','c1','z1',false]])add(id,id==='a'?'一号烟感':id==='b'?'二号烟感':id==='off'?'已恢复烟感':'待同步烟感','fireDevice','fire',value,{controllerEquipmentId:controller,circuit:'相同回路',zoneAreaId:zone,relatedEquipmentIds:['camera']});
readings['["n","unknown-fire"]'].state.availability='stale';readings['["n","unknown-fire"]'].confirmed=false;
add('pending','待配置末端','fireDevice');add('water','消防水系统','fireWater','powerFault',false);add('legacy','名称含主机回路的旧设备',null);directory.equipment.at(-1).category='fire';
add('door','门禁反馈','access','open',false,{zoneAreaId:'z1'});add('intrusion','入侵防区','intrusion','intrusion',true,{zoneAreaId:'z2'});add('camera','摄像机状态','camera','online',false);add('cross','其他站消防主机','fireController','fire',false,{},'other');
let visible=[],context;
const alarms=[{id:'a-alarm',device:'a',title:'一号烟感模拟告警',time:'记录',severity:'danger',state:'active',ack:false},{id:'b-alarm',device:'b',title:'二号烟感模拟告警',time:'记录',severity:'danger',state:'active',ack:false}];
const snapshot=(options={})=>({...projectAuxiliarySnapshot({directory,revisionId:'r',projectName:'第三批消防安防业务分组验证',points,readings,alarms:[],...options}),alarms});
const page=mountAuxiliarySurface(host,{snapshot:snapshot(),asset:auxiliaryAsset,onVisiblePoints(ids){visible=ids;},onRendered(root,next){context=next;}});
const click=selector=>{const el=host.querySelector(selector);if(!el)throw Error('Missing '+selector);el.click();};
const rowIds=()=>[...host.querySelectorAll('.aux-device-list tbody tr[data-dom-key]')].map(row=>row.dataset.domKey);
const drawer=()=>host.querySelector('#overlay .drawer');
try{
 click('.bottom-navigation [data-view="fire"]');
 click('[data-mode="cards"]');
 check('同名主机保留独立稳定身份，其他站设备隔离',context.equipmentIds.includes('c1')&&context.equipmentIds.includes('c2')&&!context.equipmentIds.includes('cross')&&!visible.includes('cross-fire'));
 check('消防页显示本模块的关联告警',host.querySelector('.module-events-panel').textContent.includes('一号烟感模拟告警'));
 click('.aux-device-list [data-device="a"]');
 check('原始 false 值显示相应火警角色，详情提供所属主机',drawer().textContent.includes('火警')&&!!drawer().querySelector('[data-device="c1"]'));
 readings['["n","a-fire"]'].state.point.value.value=true;
 page.update(snapshot());
 check('更新原值显示无火警，继续订阅原点',drawer().textContent.includes('无火警')&&visible.includes('a-fire'));
 click('#overlay [data-device="c1"]');
 click('[data-action="locate-detail"]');
 check('关联主机定位到正式位置视图',!!host.querySelector('[data-aux-location-root]')&&context.selectedEquipmentId==='c1');
 click('[data-mode="cards"]');
 click('.aux-device-list [data-device="unknown"]');
 check('陈旧信号保留为未知状态',/未知|待同步/.test(drawer().textContent));
 click('[data-action="close"]');
 click('.bottom-navigation [data-view="security"]');
 click('[data-mode="cards"]');
 check('安防独立于消防并订阅安防点',rowIds().includes('door')&&!rowIds().includes('a')&&visible.includes('door-open')&&!visible.includes('a-fire'));
 page.openDevice('door');
 page.update(snapshot({preview:true}));
 check('草稿预览没有运行历史入口的执行资格',[...drawer().querySelectorAll('[data-point-action]')].every(button=>button.disabled));
 click('[data-action="close"]');
 click('.bottom-navigation [data-view="overview"]');
 page.update({...snapshot(),alarmReady:false,alarmMessage:'测试告警授权已撤销',alarms:[]});
 check('首页告警失权显示缺口',host.querySelector('.station-alarm-panel').textContent.includes('测试告警授权已撤销')&&host.querySelector('[data-health-pending]').disabled);
 page.destroy();
 result.textContent=checks.map(item=>'✓ '+item.name).join('\n');
 result.dataset.passed='true';
}catch(error){result.textContent='失败：'+error.message+'\n'+JSON.stringify(checks);result.dataset.passed='false';}
