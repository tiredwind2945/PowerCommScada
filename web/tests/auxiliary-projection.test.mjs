import test from 'node:test';
import assert from 'node:assert/strict';
import {projectAuxiliarySnapshot} from '../features/auxiliary/projection.mjs';
const device={equipmentId:'d',stationId:'s',areaId:'',category:'environment',name:'控制室温湿度',code:'DEV1',configurationStatus:'ready',slots:[{slotId:'t',name:'温度',unit:'C',allowedPointTypes:['analog']},{slotId:'h',name:'湿度',unit:'%',allowedPointTypes:['analog']}],pointBindings:[{slotId:'t',pointId:'p1'},{slotId:'h',pointId:'p2'}]};
const directory={projectId:'p',stations:[{stationId:'s',name:'真实站',code:'S'}],areas:[],equipment:[device]};
const point=id=>({pointId:id,name:id,unit:'C',metadataRevisionId:'r',sourceStatus:'active',sources:[{nodeId:'n',channelId:'c',bindingId:'b',enabled:true}],canReadRealtime:true});
const reading=value=>({confirmed:true,state:{configRevision:'r',availability:'current',point:{value,quality:{validity:'good',freshness:'fresh',test:false,substituted:false},sourceTime:null,receivedTime:{seconds:'1792100000',nanos:17}}}});
const live={'["n","p1"]':reading({kind:'uint64',value:'18446744073709551615'}),'["n","p2"]':reading({kind:'float64',value:54.25})};
const project=props=>projectAuxiliarySnapshot({directory,revisionId:'r',points:[point('p1'),point('p2')],readings:live,...props});
test('native prototype data preserves exact values and stable bindings without inventing physical positions',()=>{const snapshot=project({alarms:[]}),d=snapshot.devices[0];assert.equal(d.type,'sensor');assert.equal(d.id,'d');assert.equal(d.temperature,'18446744073709551615');assert.equal(d.humidity,'54.25');assert.equal(d.statusLabel,'当前有效');assert.equal(d.placed,false);assert.equal(d.floor,null);assert.equal(d.readings[0].pointId,'p1');assert.equal(d.readings[0].sourceTime,'缺失');assert.match(d.readings[0].receivedTime,/000000017/);assert.deepEqual(snapshot.sites.s.modules,['environment']);});
test('preview, missing metadata and stale data remain unknown in the original renderer',()=>{assert.equal(project({preview:true}).devices[0].temperature,'—');assert.equal(project({preview:true}).alarmReady,false);assert.equal(project({points:[]}).devices[0].status,'offline');assert.equal(project({readings:{...live,'["n","p2"]':{...live['["n","p2"]'],confirmed:false}}}).devices[0].status,'offline');});
test('native alarms use actual same-project point bindings and cannot create a severity or event timestamp',()=>{const record={rule:{ruleId:'a',pointId:'p1',kind:'analogHigh'},state:{active:true,synchronized:true,indeterminate:false,acknowledged:false,occurrenceId:'o'}};const snapshot=project({alarms:[record,{...record,rule:{...record.rule,pointId:'foreign'}}]});assert.equal(snapshot.alarms.length,1);assert.equal(snapshot.alarms[0].severity,'warning');assert.equal(snapshot.alarms[0].time,'时间见记录');assert.equal(snapshot.devices[0].status,'warning');assert.equal(project({alarms:[{...record,state:{...record.state,indeterminate:true}}]}).devices[0].status,'offline');});
test('valid stopped equipment stays green while only an explicit current fault becomes red',()=>{
  const equipment={...device,name:'试验设备',slots:[{slotId:'t',name:'试验设备 · 运行状态',unit:'',allowedPointTypes:['single_point']},{slotId:'h',name:'试验设备 · 设备故障',unit:'',allowedPointTypes:['single_point']}]};
  const values={'["n","p1"]':reading({kind:'singlePoint',value:false}),'["n","p2"]':reading({kind:'singlePoint',value:false})};
  const render=readings=>project({directory:{...directory,equipment:[equipment]},readings,alarms:[]});
  assert.equal(render(values).devices[0].status,'normal');
  const fault={...values,'["n","p2"]':reading({kind:'singlePoint',value:true})};
  const snapshot=render(fault);assert.equal(snapshot.devices[0].status,'danger');assert.equal(snapshot.devices[0].statusLabel,'故障');assert.equal(snapshot.devices[0].activeAlarm,false);assert.deepEqual(snapshot.alarms,[]);
  assert.equal(render({...fault,'["n","p2"]':{...fault['["n","p2"]'],confirmed:false}}).devices[0].status,'offline');
  assert.equal(render({...fault,'["n","p2"]':reading({kind:'text',value:'true'})}).devices[0].status,'normal');
});
test('authorized point names supplement only the visual identity of a generic imported device',()=>{
 const equipment={...device,name:'通用监测终端'},before=structuredClone(equipment);
 const snapshot=project({directory:{...directory,equipment:[equipment]},points:[{...point('p1'),name:'红外空调适配器1#温度'},{...point('p2'),name:'空调控制器1#湿度'}],alarms:[]}),d=snapshot.devices[0];
 assert.deepEqual(d.card.type.visual,{id:'air',label:'空调',source:'pointName'});assert.equal(d.module,'environment');assert.equal(d.name,'通用监测终端');assert.equal(d.card.type.id,'generic');assert.equal(d.temperature,'18446744073709551615');assert.deepEqual(d.card.pointIds,['p1','p2']);assert.deepEqual(equipment,before);
});
test('configured severity and plain guidance survive projection while stale status takes precedence',()=>{
 const record={rule:{ruleId:'a',pointId:'p1',kind:'analogHigh',severity:'critical',guidance:'核验\n<img src=x>'},state:{active:true,synchronized:true,indeterminate:false,acknowledged:false,occurrenceId:'o'}};
 const projected=project({alarms:[record]}).alarms[0];assert.equal(projected.severity,'danger');assert.equal(projected.level,'紧急');assert.equal(projected.guidance,record.rule.guidance);
 const stale=project({alarms:[{...record,state:{...record.state,synchronized:false}}]}).alarms[0];assert.equal(stale.severity,'neutral');assert.equal(stale.level,'紧急');
 const info=project({alarms:[{...record,rule:{...record.rule,severity:'information'}}]}).alarms[0];assert.equal(info.level,'提示');assert.notEqual(info.severity,'neutral');
});

test('node connection evidence never changes the anchor equipment into a value alarm',()=>{
 const record={rule:{ruleId:'node-alarm',pointId:'p1',kind:'nodeConnectionLost'},state:{active:true,synchronized:true,indeterminate:false,acknowledged:false,occurrenceId:'node-occurrence'}};
 for(const kind of ['nodeConnectionLost','crossPoint']){const snapshot=project({alarms:[{...record,rule:{...record.rule,kind}}]});assert.equal(snapshot.devices[0].activeAlarm,false);assert.equal(snapshot.devices[0].statusLabel,'当前有效');assert.deepEqual(snapshot.alarms,[]);assert.match(snapshot.alarmMessage,/告警中心/);}
});
