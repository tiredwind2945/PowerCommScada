// Real projection/native runtime in an isolated browser, no equipment, database or API calls.
import {projectAuxiliarySnapshot} from '../features/auxiliary/projection.mjs';
import {createMonitoring} from '../features/auxiliary/monitoring.mjs';
import {mountAuxiliaryPrototype} from '../prototypes/aux-control-review/runtime.mjs';
import {topologyToken} from '../features/auxiliary/topology.mjs';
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
const page=mountAuxiliaryPrototype(host,{snapshot:snapshot(),asset:name=>'/prototypes/aux-control-review/assets/'+name,onVisiblePoints(ids){visible=ids;},onRendered(root,next){context=next;}});
const click=selector=>{const el=host.querySelector(selector);if(!el)throw Error('Missing '+selector);el.click();};
const change=(field,value)=>{const el=host.querySelector(`[data-topology-field="${field}"]`);el.value=value;el.dispatchEvent(new Event('change',{bubbles:true}));};
const rowIds=()=>[...host.querySelectorAll('table[aria-label="消防系统设备列表"] tbody tr[data-dom-key]')].map(row=>row.dataset.domKey);
try{
 click('[data-view="fire"]');click('[data-mode="cards"]');
 check('默认收起汇总且不混入其他站',!host.querySelector('.aux-topology-body')&&!visible.includes('cross-fire'));
 click('[data-action="toggle-topology"]');
 check('同名主机保留两个稳定身份',host.querySelector('[data-topology-field="controller"]').options.length===4);
 check('角色汇总保留火警无火警文字，不被数字覆盖',host.querySelector('[data-dom-key="topology-role:fire"]').textContent.includes('无火警')&&host.querySelector('[data-topology-role="fault"][data-topology-state="off"]').textContent.includes('无故障'));
 check('重复回路号按主机隔离',host.querySelector('[data-topology-field="circuit"]').options.length===4);
 change('controller',topologyToken('controller','c1'));change('circuit',topologyToken('circuit','c1','相同回路'));
 check('主机与回路筛选只显示本回路末端',rowIds().join(',')==='a,off,unknown');
 check('关联告警与设备范围一致',host.querySelector('.module-events-panel').textContent.includes('一号烟感模拟告警')&&!host.querySelector('.module-events-panel').textContent.includes('二号烟感模拟告警'));
 change('zone',topologyToken('zone','z2'));
 check('业务防区与安装区域分别筛选',rowIds().join(',')==='off'&&host.querySelector('[data-change="region"]').value==='all');
 change('zone','');click('[data-topology-role="fire"][data-topology-state="on"]');
 check('反向极性false确认为火警，陈旧不参与',rowIds().join(',')==='a');
 const subscribed=JSON.stringify(visible);readings['["n","a-fire"]'].state.point.value.value=true;page.update(snapshot());
 check('角色变成未触发后列表为空，输入订阅仍保留',rowIds().length===0&&JSON.stringify(visible)===subscribed&&visible.includes('a-fire')&&visible.includes('off-fire')&&visible.includes('unknown-fire'));
 readings['["n","a-fire"]'].state.point.value.value=false;page.update(snapshot());
 check('状态再次触发时自动重新出现',rowIds().join(',')==='a');
 click('[data-action="toggle-topology"]');check('收起后状态筛选仍订阅完整业务范围',JSON.stringify(visible)===subscribed&&host.querySelector('.aux-topology-current').textContent.includes('火警'));
 click('[data-mode="map"]');check('位置图获得同一筛选范围',context.equipmentIds.join(',')==='a');
 click('[data-mode="cards"]');click('[data-action="toggle-topology"]');
 const select=host.querySelector('[data-topology-field="controller"]');select.focus();const panel=host.querySelector('.aux-topology');
 for(let i=0;i<25;i++){readings['["n","a-fire"]'].state.point.receivedTime.nanos=i;page.update(snapshot());}
 check('持续刷新保留筛选节点、焦点与业务面板',select.isConnected&&panel.isConnected&&document.activeElement===select&&select.value===topologyToken('controller','c1'));
 click('table[aria-label="消防系统设备列表"] [data-device="a"]');
 check('设备详情补齐同主机导航',host.querySelector('#overlay [data-device="c1"]').textContent.includes('查看消防主机'));
 click('#overlay [data-device="c1"]');click('[data-action="locate-detail"]');
 check('从关联主机定位可离开末端筛选且目标可见',context.equipmentIds.includes('c1')&&host.querySelector('[data-topology-field="controller"]').value==='');
 click('[data-mode="cards"]');change('controller',topologyToken('controller','c1'));page.setLocationPoints(['a-fire']);
 page.update({...snapshot(),devices:snapshot().devices.filter(device=>device.id!=='c1')});
 check('已选主机移出目录后保持空范围且明确提示',rowIds().length===0&&visible.length===0&&host.querySelector('.aux-topology').textContent.includes('保持空范围'));
 click('[data-mode="map"]');page.setLocationPoints(['a-fire']);check('无效业务分组忽略位置图迟到的点集回调',visible.length===0);click('[data-mode="cards"]');
 click('[data-action="clear-topology"]');page.update(snapshot());
 check('显式清除后可恢复当前目录范围',rowIds().length===8);
 click('[data-view="security"]');click('[data-mode="cards"]');
 check('切换模块清除原消防筛选',host.querySelector('[data-topology-field="role"]').value===''&&!host.querySelector('[data-topology-field="controller"]'));
 click('[data-topology-role="online"][data-topology-state="off"]');
 check('视频源离线为确认off，仅筛出摄像机',context.equipmentIds.join(',')==='camera');
 click('[data-action="clear-topology"]');change('zone',topologyToken('zone','z1'));
 check('安防业务防区按ID筛选门禁',context.equipmentIds.join(',')==='door');
 click('[data-view="fire"]');click('[data-mode="cards"]');page.update(snapshot({preview:true}));
 const fireRow=host.querySelector('[data-dom-key="topology-role:fire"]');
 check('草稿预览没有虚假火警正常计数',fireRow.querySelector('[data-topology-state="on"]').textContent.startsWith('0')&&fireRow.querySelector('[data-topology-state="off"]').textContent.startsWith('0')&&host.querySelector('.aux-topology-body').textContent.includes('草稿预览'));
 page.update({...snapshot(),alarmReady:false,alarmMessage:'测试告警授权已撤销',alarms:[]});
 check('告警失权显示缺口而不宣称无告警',host.querySelector('.module-events-panel').textContent.includes('测试告警授权已撤销'));
 page.update(snapshot());
 result.textContent=`${checks.length} / ${checks.length} 浏览器检查通过（内存目录/点流，非现场验收）\n`+checks.map(check=>'✓ '+check.name).join('\n');
 result.dataset.passed='true';
}catch(error){result.textContent='失败：'+error.message+'\n'+checks.map(check=>(check.pass?'✓ ':'✗ ')+check.name).join('\n');result.dataset.passed='false';throw error;}
