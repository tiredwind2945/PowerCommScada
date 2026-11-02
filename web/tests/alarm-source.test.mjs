import test from 'node:test';
import assert from 'node:assert/strict';
import {resolveAlarmSource,createGuidedRule,chooseGuidedKind,alarmKindsForSource} from '../features/alarms/source.mjs';
import {validateRule} from '../features/alarms/model.mjs';
import {defaultClientSettings} from '@powercomm/channel-ui/model';
const context={projectId:'p',revisionId:'d'},row={equipmentId:'e',slotId:'s',pointId:'point'};
function fixture(){
  const slot={slotId:'s',name:'温度',allowedPointTypes:['analog'],unit:'℃'};
  const equipment={revisionRowVersion:'7',directory:{equipment:[{equipmentId:'e',name:'环境设备',slots:[slot],pointBindings:[{slotId:'s',pointId:'point'}]}]}};
  const point={id:'point',name:'温度点',type:'analog',unit:'℃',inputs:[{bindingId:'b',channelId:'c',enabled:true,typeId:13}]};
  const channel={id:'c',nodeId:'n',protocol:'iec104',enabled:true,roleLabel:'采集',settings:{...defaultClientSettings(),remoteAddress:'127.0.0.1'}};
  const points={revisionRowVersion:'7',points:[point],nextAfterPointId:null},channels={revisionRowVersion:'7',channels:[channel],nextAfterChannelId:null};
  const clients={equipment:{draft:async()=>equipment},points:{list:async()=>points},channels:{list:async()=>channels}};
  return {slot,equipment,point,channel,points,channels,clients};
}
const resolve=f=>resolveAlarmSource(context,row,'7',undefined,f.clients);
test('verified source carries stable IDs and unit without inferring alarm thresholds',async()=>{
  const source=await resolve(fixture());assert.deepEqual(source.kinds,['analogHigh','analogLow','compound','qualityAbnormal']);assert.match(source.label,/℃/);
  let rule=createGuidedRule(context,source,'alarm-1');assert.equal(rule.nodeId,'n');assert.equal(rule.bindingId,'b');assert.ok(validateRule(rule).length);
  rule=chooseGuidedKind(rule,'analogHigh');assert.equal(rule.threshold,'');assert.ok(validateRule(rule).length);
  rule.threshold=40;assert.deepEqual(validateRule(rule),[]);
});
test('single and double state require explicit polarity; quality clears unused values',()=>{
  for(const kind of ['booleanEquals','doublePointEquals']){
    const source={pointId:'point',bindingId:'b',channelId:'c',nodeId:'n'};
    let rule=chooseGuidedKind(createGuidedRule(context,source,'r'),kind);assert.ok(validateRule(rule).length);
    if(kind==='booleanEquals')rule.booleanValue=false;else rule.doublePointValue='off';assert.deepEqual(validateRule(rule),[]);
    rule=chooseGuidedKind(rule,'qualityAbnormal');assert.deepEqual(validateRule(rule),[]);
  }
});
test('integer analog types cannot create float threshold conditions',()=>{
  for(const typeId of [11,12,35])assert.deepEqual(alarmKindsForSource({type:'analog'},{typeId}),['integerHigh','integerLow','compound','qualityAbnormal']);
  assert.deepEqual(alarmKindsForSource({type:'single_point'},{}),['booleanEquals','qualityAbnormal']);
  assert.deepEqual(alarmKindsForSource({type:'double_point'},{}),['doublePointEquals','qualityAbnormal']);
});
test('directory, point and channel version changes each block source creation',async()=>{
  for(const key of ['equipment','points','channels']){const f=fixture();f[key].revisionRowVersion='8';await assert.rejects(resolve(f),/版本已变化/);}
  const f=fixture();f.equipment.directory.equipment[0].pointBindings[0].pointId='other';await assert.rejects(resolve(f),/绑定已变化/);
});
test('slot type or unit mismatches block assisted creation',async()=>{
  for(const mutate of [f=>f.slot.unit='m',f=>f.slot.allowedPointTypes=['single_point']]){const f=fixture();mutate(f);await assert.rejects(resolve(f),/不匹配/);}
});
test('missing, multiple and disabled inputs never select a source arbitrarily',async()=>{
  for(const mutate of [f=>f.point.inputs=[],f=>f.point.inputs.push({...f.point.inputs[0],bindingId:'b2'}),f=>f.point.inputs[0].enabled=false]){const f=fixture();mutate(f);await assert.rejects(resolve(f),/唯一启用/);}
});
test('MMS, output, disabled, unassigned and malformed channels are rejected',async()=>{
  for(const patch of [{protocol:'iec61850'},{roleLabel:'转发'},{enabled:false},{nodeId:'unassigned'},{settings:null},{settings:{}}]){const f=fixture();Object.assign(f.channel,patch);await assert.rejects(resolve(f),/采集通道/);}
});
test('pagination searches subsequent pages and propagates cancellation and denied access',async()=>{
  const f=fixture();let calls=0;
  f.clients.points.list=async(revision,options)=>{assert.equal(revision,'d');calls++;return options.afterPointId?f.points:{revisionRowVersion:'7',points:[],nextAfterPointId:'a'};};
  assert.equal((await resolve(f)).pointId,'point');assert.equal(calls,2);
  f.clients.points.list=async()=>{throw Object.assign(new Error('denied'),{status:403});};await assert.rejects(resolve(f),error=>error.status===403);
  const controller=new AbortController();controller.abort();await assert.rejects(resolveAlarmSource(context,row,'7',controller.signal,f.clients),{name:'AbortError'});
});
test('scan bounds, missing authorized source and nonadvancing cursors fail explicitly',async()=>{
  const f=fixture();f.points.points=[];await assert.rejects(resolve(f),/未找到获授权/);
  let calls=0;f.clients.points.list=async()=>({revisionRowVersion:'7',points:[],nextAfterPointId:String(++calls).padStart(3,'0')});
  await assert.rejects(resolve(f),/2,000/);assert.equal(calls,40);
  f.clients.points.list=async()=>({revisionRowVersion:'7',points:[],nextAfterPointId:''});await assert.rejects(resolve(f),/分页异常/);
});

test('assisted source traverses real API clients using read-only scoped requests',async()=>{
  const {createEquipmentClient}=await import('../features/equipment/client.mjs');
  const {createScadaPointClient}=await import('../features/points/scada-client.mjs');
  const {createScadaChannelClient}=await import('../features/channels/scada-client.mjs');
  const f=fixture(),requests=[];
  const directory={schemaVersion:1,projectId:'p',stations:[{stationId:'station',name:'站点',code:'',description:''}],areas:[],equipment:[{...f.equipment.directory.equipment[0],stationId:'station',areaId:'',category:'general',code:'',description:'',configurationStatus:'pending',attributeDefinitions:[],attributeValues:[],slots:[{...f.slot,required:true}],pointBindings:[{slotId:'s',pointId:'point',bindingId:'equipment-binding'}]}]};
  const fetcher=async(url,options)=>{
    const parsed=new URL(url,'http://local');requests.push(parsed.pathname);assert.equal(parsed.searchParams.get('projectId'),'p');assert.equal(parsed.searchParams.get('revisionId'),'d');assert.ok(!options.method||options.method==='GET');assert.equal(options.cache,'no-store');
    const common={schemaVersion:'1',projectId:'p',revisionId:'d',revisionRowVersion:'7'};
    const data=parsed.pathname==='/api/v1/equipment/draft'?{...common,schemaVersion:1,rowVersion:'1',directory}:
      parsed.pathname==='/api/v1/draft-points/list'?{...common,points:[{pointId:'point',name:'温度点',type:'analog',unit:'℃',rowVersion:'1',iec104Inputs:[{...f.point.inputs[0],ioa:1}],historyPolicy:null}],nextAfterPointId:null}:
      {...common,channels:[{channelId:'c',nodeId:'n',protocolId:'iec104',role:'acquisition',enabled:true,rowVersion:'1',iec104Client:f.channel.settings}],nextAfterChannelId:null};
    return new Response(JSON.stringify(data),{status:200});
  };
  const clients={equipment:createEquipmentClient(context,fetcher),points:createScadaPointClient(context,fetcher),channels:createScadaChannelClient(context,fetcher)};
  assert.equal((await resolveAlarmSource(context,row,'7',undefined,clients)).bindingId,'b');
  assert.deepEqual(requests,['/api/v1/equipment/draft','/api/v1/draft-points/list','/api/v1/draft-channels/list']);
});
