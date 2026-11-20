import test from 'node:test';
import assert from 'node:assert/strict';
import {createRule,validateRule,withCompound,stateLabel,validateRecoveryRecord,recoveryLabel,validateRecoveryAnchor,anchorInputNames,validateAnchorReplayReport,compatibleReplayAnchors,validateCheckpointReplayReport,checkpointReplayGapNames,filterCurrentAlarmStates,normalizeAlarmHistoryQuery,validateAlarmHistoryPage} from '../features/alarms/model.mjs';
import {createAlarmClient} from '../features/alarms/client.mjs';
const rule=()=>({...createRule('project-1','draft-1'),ruleId:'rule-1',pointId:'point-1',channelId:'channel-1',bindingId:'binding-1',nodeId:'node-1'});
const response=body=>({ok:true,status:200,json:async()=>body});
test('typed rule accepts state, double point and finite analog boundaries only',()=>{
  assert.deepEqual(validateRule(rule()),[]);
  assert.ok(validateRule({...rule(),approved:true}).length);
  assert.ok(validateRule({...rule(),threshold:10}).length);
  assert.ok(validateRule({...rule(),activationDelayMillis:86400001}).length);
  assert.ok(validateRule({...rule(),kind:'doublePointEquals',doublePointValue:'intermediate'}).length);
  assert.ok(validateRule({...rule(),kind:'analogHigh',threshold:1e300,hysteresis:1}).length);
  assert.deepEqual(validateRule({...rule(),kind:'analogLow',threshold:10,hysteresis:1}),[]);
});
test('state labels keep recovery, acknowledgement and stale dimensions',()=>{
  assert.equal(stateLabel({active:false,acknowledged:false,synchronized:true,indeterminate:false,occurrenceId:'occ-1'}),'已恢复 · 未确认');
  assert.equal(stateLabel({active:true,acknowledged:true,synchronized:false,indeterminate:true,occurrenceId:'occ-1'}),'活动 · 已确认 · 陈旧 / 待同步');
  assert.equal(stateLabel({active:false,acknowledged:false,synchronized:true,indeterminate:false,occurrenceId:''}),'正常 · 无待确认记录');
});
test('current display filters combine activity acknowledgement and effective certainty without mutations',()=>{
  const records=[
    {rule:{ruleId:'normal'},state:{active:false,acknowledged:false,synchronized:true,indeterminate:false,occurrenceId:''}},
    {rule:{ruleId:'active'},state:{active:true,acknowledged:false,synchronized:true,indeterminate:false,occurrenceId:'occ-1'}},
    {rule:{ruleId:'confirmed-stale'},state:{active:true,acknowledged:true,synchronized:false,indeterminate:false,occurrenceId:'occ-2'}},
    {rule:{ruleId:'recovered-uncertain'},state:{active:false,acknowledged:false,synchronized:true,indeterminate:true,occurrenceId:'occ-3'}},
  ];
  const original=structuredClone(records),ids=filter=>filterCurrentAlarmStates(records,filter).map(item=>item.rule.ruleId);
  assert.deepEqual(ids({activity:'true',confirmation:'false',certainty:'true'}),['active']);
  assert.deepEqual(ids({certainty:'false'}),['confirmed-stale','recovered-uncertain']);
  assert.deepEqual(ids({activity:'false',confirmation:'false'}),['normal','recovered-uncertain']);
  assert.deepEqual(ids({confirmation:'true',certainty:'true'}),[]);
  assert.deepEqual(ids({activity:'invalid'}),[]);assert.deepEqual(records,original);
});
test('draft rejects other revision and duplicate rules',async()=>{
  const record={rule:rule(),enabled:true,rowVersion:'1'};
  const context={projectId:'project-1',revisionId:'draft-1'};
  await assert.rejects(createAlarmClient(context,async()=>response({schemaVersion:1,projectId:'project-1',revisionId:'other',revisionRowVersion:'1',rules:[record]})).draft(),/范围或版本/);
  await assert.rejects(createAlarmClient(context,async()=>response({schemaVersion:1,projectId:'project-1',revisionId:'draft-1',revisionRowVersion:'1',rules:[record,record]})).draft(),/未通过校验/);
});
test('save keeps CAS string versions and CSRF without client approval fields',async()=>{
  let request;
  const client=createAlarmClient({projectId:'project-1',revisionId:'draft-1',csrfToken:'token'},async(url,options)=>{request={url,options};const saved=JSON.parse(options.body);return response({schemaVersion:1,projectId:'project-1',revisionId:'draft-1',revisionRowVersion:'8',record:{rule:Object.fromEntries(Object.entries(saved.rule).reverse()),enabled:true,rowVersion:'2'}});});
  const saved=await client.save(rule(),true,'1','7');
  assert.equal(saved.record.rowVersion,'2');
  assert.equal(request.options.headers['X-CSRF-Token'],'token');
  const body=JSON.parse(request.options.body);
  assert.equal(body.expectedRevisionRowVersion,'7');assert.equal(body.expectedRuleRowVersion,'1');assert.ok(!Object.hasOwn(body,'approved'));assert.ok(!Object.hasOwn(body,'operatorId'));
});
test('runtime rejects mismatched revision state and keeps own read and ack endpoints',async()=>{
  const state={rowVersion:'3',active:false,acknowledged:false,synchronized:false,indeterminate:true,occurrenceId:'occ-1'};
  const client=createAlarmClient({projectId:'project-1'},async()=>response({schemaVersion:1,projectId:'project-1',configRevision:'published',states:[{rule:rule(),state}]}));
  await assert.rejects(client.states(),/未通过校验/);
});
test('ack sends stable occurrence/CAS but server owns actor and time',async()=>{
  let body;
  const published={...rule(),configRevision:'published'};
  const client=createAlarmClient({projectId:'project-1',csrfToken:'token'},async(url,options)=>{assert.equal(url,'/api/v1/alarms/ack');body=JSON.parse(options.body);return response({schemaVersion:1,projectId:'project-1',configRevision:'published',record:{rule:published,state:{rowVersion:'4',active:true,acknowledged:true,synchronized:true,indeterminate:false,occurrenceId:'occ-1'}}});});
  await client.acknowledge('rule-1','occ-1','ack-1','3');
  assert.deepEqual(Object.keys(body).sort(),['schemaVersion','projectId','ruleId','occurrenceId','acknowledgementId','expectedRowVersion'].sort());
});
const recoveryRecord=()=>({schemaVersion:1,recordId:'a'.repeat(64),projectId:'project-1',nodeId:'node-1',streamId:'event-stream-1',sequence:'1',kind:'gap',rule:{...rule(),configRevision:'revision-original'},ruleId:'rule-1',ruleVersion:'v1',ruleFingerprint:'f'.repeat(64),configRevision:'revision-original',pointId:'point-1',transition:null,gapCode:'InitialBaselineMissing',occurrenceId:'',event:{eventId:'event-1',eventKind:'pointTransition',pointId:'point-1',bindingId:'binding-1',channelId:'channel-1',sourceGeneration:'1',sequence:'1',sourceEventId:null,sourceSequence:null,effectiveConfigRevision:'revision-original',origin:'replay',value:{kind:'singlePoint',value:false},quality:{validity:'good',freshness:'fresh',test:false,substituted:false,raw:{protocol:'IEC104',bits:'18446744073709551615'}},sourceTime:{seconds:'100',nanos:123000000,precision:'millisecond',trust:'untrusted'},receivedTime:{seconds:'101',nanos:0}},processedTime:{seconds:'200',nanos:0},complete:false});
const recoveryPage=()=>({schemaVersion:1,projectId:'project-1',pointId:'point-1',complete:false,records:[{ordinal:'1',record:recoveryRecord()}],nextAfterOrdinal:null});
const historyQuery=()=>({pointId:'point-1',from:{seconds:'100',nanos:0},through:{seconds:'300',nanos:0},timeBasis:'processed',configRevision:null,ruleId:null,transitionKind:null,afterOrdinal:'0',limit:100});
function historyEvent(ordinal='1',kind='activated'){
  const selected={...rule(),configRevision:'revision-original'};
  const point={...recoveryRecord().event,value:{kind:'singlePoint',value:kind!=='recovered'}};
  for(const key of ['eventId','eventKind','sequence','sourceEventId','sourceSequence','effectiveConfigRevision','origin'])delete point[key];
  return {ordinal,rule:selected,transition:{transitionId:`transition-${ordinal}`,occurrenceId:'occ-original',projectId:'project-1',ruleId:'rule-1',ruleVersion:'v1',configRevision:'revision-original',pointId:'point-1',kind,inputId:`input-${ordinal}`,operatorId:kind==='acknowledged'?'user-original':'',sequence:'1',identity:{projectId:'project-1',nodeId:'node-1',instanceId:'instance-original',configRevision:'revision-original',streamId:'stream-original'},point,processedTime:{seconds:kind==='acknowledged'?'220':'200',nanos:0}}};
}
function historyPage(query=historyQuery()){
  const {pointId,...filters}=query;
  return {schemaVersion:1,projectId:'project-1',pointId,filters,events:[historyEvent()],scannedCount:1,scannedThroughOrdinal:'1',nextAfterOrdinal:null,ordering:'ordinal'};
}
test('retained transition query preserves full original rule and all three clocks independent of current revision',async()=>{
  const query=historyQuery(),page=historyPage(query);page.events.push(historyEvent('2','acknowledged'));page.scannedCount=2;page.scannedThroughOrdinal='2';let requested;
  const body=await createAlarmClient({projectId:'project-1'},async(url,options)=>{requested={url,options};return response(page);}).history(query);
  const url=new URL(requested.url,'https://scada.example');assert.equal(url.pathname,'/api/v1/alarms/history');assert.deepEqual(Object.fromEntries(url.searchParams),{projectId:'project-1',pointId:'point-1',fromSeconds:'100',fromNanos:'0',throughSeconds:'300',throughNanos:'0',timeBasis:'processed',afterOrdinal:'0',limit:'100'});assert.equal(requested.options.cache,'no-store');
  assert.equal(body.events[1].transition.operatorId,'user-original');assert.equal(body.events[1].transition.point.sourceTime.trust,'untrusted');assert.equal(body.events[1].transition.point.receivedTime.seconds,'101');assert.equal(body.events[1].transition.processedTime.seconds,'220');assert.equal(body.events[0].rule.configRevision,'revision-original');assert.equal(body.events[0].transition.point.quality.raw.bits,'18446744073709551615');
});
test('history distinguishes processing and retained receive time including same-millisecond confirmations',()=>{
  const query=historyQuery();query.from={seconds:'200',nanos:0};query.through={seconds:'221',nanos:0};query.transitionKind='acknowledged';let page=historyPage(query);page.events=[historyEvent('1','acknowledged')];assert.equal(validateAlarmHistoryPage(page,'project-1',query),true);
  query.timeBasis='received';page.filters=structuredClone(Object.fromEntries(Object.entries(query).filter(([key])=>key!=='pointId')));assert.equal(validateAlarmHistoryPage(page,'project-1',query),false);
  query.from={seconds:'101',nanos:0};query.through={seconds:'101',nanos:1};query.transitionKind=null;page=historyPage(query);page.events.push(historyEvent('2','acknowledged'));page.scannedCount=2;page.scannedThroughOrdinal='2';assert.equal(validateAlarmHistoryPage(page,'project-1',query),true);
  page.events[0].transition.point.receivedTime.nanos=1;assert.equal(validateAlarmHistoryPage(page,'project-1',query),false);
});
test('empty filtered scan pages carry a cursor past consumed rows without inventing matching records',async()=>{
  const query=historyQuery(),page=historyPage(query);page.events=[];page.scannedCount=256;page.scannedThroughOrdinal='256';page.nextAfterOrdinal='256';assert.equal(validateAlarmHistoryPage(page,'project-1',query),true);
  const client=createAlarmClient({projectId:'project-1'},async()=>response(page));assert.equal((await client.history(query)).nextAfterOrdinal,'256');
  const next={...query,afterOrdinal:'256'},end=historyPage(next);end.events=[];end.scannedCount=0;end.scannedThroughOrdinal='256';assert.equal(validateAlarmHistoryPage(end,'project-1',next),true);
  end.nextAfterOrdinal='256';assert.equal(validateAlarmHistoryPage(end,'project-1',next),false);
});
test('history client refuses malformed scope time window enums or exhausted cursor before fetching',async()=>{
  let requests=0;const client=createAlarmClient({projectId:'project-1'},async()=>{requests++;return response(historyPage());});
  const corruptions=[query=>{query.pointId='';},query=>{query.from.seconds='-0';},query=>{query.from.seconds='-9223372036854775809';},query=>{query.from.nanos=1e9;},query=>{query.through=query.from;},query=>{query.through={seconds:'2678500',nanos:1};},query=>{query.timeBasis='source';},query=>{query.transitionKind='all';},query=>{query.configRevision='';},query=>{query.ruleId='';},query=>{query.afterOrdinal='01';},query=>{query.afterOrdinal='18446744073709551615';},query=>{query.limit=101;},query=>{query.approved=true;}];
  for(const corrupt of corruptions){const query=historyQuery();corrupt(query);await assert.rejects(client.history(query),/点范围、时间窗或游标/);}assert.equal(requests,0);
  assert.ok(normalizeAlarmHistoryQuery({pointId:'point-1',from:{seconds:'-9223372036854775808',nanos:0},through:{seconds:'-9223372036854775807',nanos:0}}));
});
test('history rejects corrupt scope fingerprints raw evidence scan counters filters and cursors independently',async()=>{
  const corruptions=[page=>{page.schemaVersion=2;},page=>{page.pointId='point-2';},page=>{page.ordering='processedTime';},page=>{page.totalCount=1;},page=>{page.filters.configRevision='current';},page=>{page.filters.from.seconds='101';},page=>{page.events[0].rule.pointId='point-2';},page=>{page.events[0].rule.configRevision='forged';},page=>{page.events[0].transition.identity.nodeId='wrong';},page=>{page.events[0].transition.operatorId='attacker';},page=>{page.events[0].transition.sequence='18446744073709551615';},page=>{page.events[0].transition.point.value.value=1;},page=>{page.events[0].transition.point.value.value=false;},page=>{page.events[0].transition.point.quality.raw.bits='18446744073709551616';},page=>{page.events[0].transition.point.sourceTime.nanos=123;},page=>{page.events[0].transition.processedTime.seconds='300';},page=>{page.events[0].ordinal='0';},page=>{page.scannedCount=0;},page=>{page.scannedCount=2;},page=>{page.scannedCount=257;},page=>{page.scannedThroughOrdinal='0';},page=>{page.scannedThroughOrdinal='18446744073709551615';},page=>{page.nextAfterOrdinal='2';},page=>{page.events.push(structuredClone(page.events[0]));page.scannedCount=2;page.scannedThroughOrdinal='2';}];
  for(const corrupt of corruptions){const page=historyPage();corrupt(page);await assert.rejects(createAlarmClient({projectId:'project-1'},async()=>response(page)).history(historyQuery()),/未通过校验/);}
});
test('analog transitions keep float64 semantics while confirmation preserves independent original typed evidence',()=>{
  const query=historyQuery(),page=historyPage(query);page.events[0].rule={...page.events[0].rule,kind:'analogHigh',threshold:10,hysteresis:1};page.events[0].transition.point.value={kind:'float64',value:10};assert.equal(validateAlarmHistoryPage(page,'project-1',query),true);
  page.events[0].transition.point.value={kind:'int64',value:'10'};assert.equal(validateAlarmHistoryPage(page,'project-1',query),false);
  page.events=[historyEvent('1','acknowledged')];page.events[0].transition.point.value={kind:'uint64',value:'18446744073709551615'};assert.equal(validateAlarmHistoryPage(page,'project-1',query),true);
  page.events[0].transition.operatorId='';assert.equal(validateAlarmHistoryPage(page,'project-1',query),false);
});
test('isolated records retain original rule, typed values, quality and three times',()=>{
  const record=recoveryRecord();assert.equal(validateRecoveryRecord(record,'project-1','point-1'),true);
  record.event.value={kind:'uint64',value:'18446744073709551615'};record.gapCode='InvalidBindingOrType';assert.equal(validateRecoveryRecord(record,'project-1','point-1'),true);
  record.event.value.value='18446744073709551616';assert.equal(validateRecoveryRecord(record,'project-1','point-1'),false);
  record.event.value={kind:'decimal',coefficient:'-9223372036854775808',scale:18};record.event.sourceTime=null;assert.equal(validateRecoveryRecord(record,'project-1','point-1'),true);
});
test('isolated labels separate historical transitions and explicit gaps from acknowledgement',()=>{
  assert.equal(recoveryLabel(recoveryRecord()),'缺口：缺少初始基线');
  assert.equal(recoveryLabel({...recoveryRecord(),kind:'transition',transition:'activated'}),'历史激活');
  assert.equal(recoveryLabel({...recoveryRecord(),kind:'transition',transition:'recovered'}),'历史恢复');
  assert.equal(validateRecoveryRecord({...recoveryRecord(),kind:'transition',transition:'acknowledged',gapCode:null,occurrenceId:'occ-1'},'project-1','point-1'),false);
});
test('recovery query uses stable point scope and original revision without current revision assumption',async()=>{
  const page=recoveryPage();page.nextAfterOrdinal='1';let request;
  const body=await createAlarmClient({projectId:'project-1'},async(url,options)=>{request={url,options};return response(page);}).recovery('point-1');
  const query=new URL(request.url,'https://scada.example').searchParams;
  assert.equal(new URL(request.url,'https://scada.example').pathname,'/api/v1/alarms/recovery');assert.equal(query.get('pointId'),'point-1');assert.equal(query.get('afterOrdinal'),'0');assert.equal(query.get('limit'),'100');assert.equal(query.has('revisionId'),false);
  assert.equal(request.options.cache,'no-store');assert.equal(body.records[0].record.configRevision,'revision-original');assert.equal(body.records[0].record.event.sourceTime.trust,'untrusted');assert.equal(body.complete,false);
});
test('recovery rejects unrelated points, complete claims, malformed evidence and unstable cursors',async()=>{
  const corruptions=[
    page=>{page.pointId='point-2';},page=>{page.complete=true;},page=>{page.records[0].record.complete=true;},
    page=>{page.records[0].record.event.pointId='point-2';},page=>{page.records[0].record.event.value={kind:'singlePoint',value:1};},
    page=>{page.records[0].record.event.sourceTime.nanos=123;},page=>{page.records[0].record.event.quality.raw.bits='-1';},
    page=>{page.records.push(structuredClone(page.records[0]));},page=>{const second=structuredClone(page.records[0]);second.ordinal='2';page.records.push(second);},
    page=>{page.nextAfterOrdinal='2';},page=>{page.records[0].record.approved=true;},page=>{page.records[0].record.rule=null;},
  ];
  for(const corrupt of corruptions){const page=recoveryPage();corrupt(page);const client=createAlarmClient({projectId:'project-1'},async()=>response(page));await assert.rejects(client.recovery('point-1'),/范围或版本|未通过校验/);}
  const client=createAlarmClient({projectId:'project-1'},async()=>response(recoveryPage()));await assert.rejects(client.recovery('point-1','1'),/未通过校验/);
});
test('recovery validates requested point and unsigned cursor before sending',async()=>{
  let requests=0;const client=createAlarmClient({projectId:'project-1'},async()=>{requests++;return response(recoveryPage());});
  for(const [point,cursor]of [['','0'],['point-1','01'],['point-1','18446744073709551616'],['point-1','-1']])await assert.rejects(client.recovery(point,cursor),/范围或游标/);
  assert.equal(requests,0);
});
const anchorRecord=()=>({ordinal:'1',anchor:{protocolVersion:'1',schemaVersion:1,messageType:'AlarmRecoveryAnchor',anchorId:'anchor-1',projectId:'project-1',nodeId:'node-1',instanceId:'instance-1',configRevision:'revision-original',sessionEpoch:'1',pointStreamId:'point-stream-1',snapshotId:'snapshot-1',pointNextSequence:'5',snapshotChunksSha256:'a'.repeat(64),eventStreamId:'event-stream-1',eventReplayFrom:'2',eventNextSequence:'4',captureId:'capture-1',coverage:'soeOnly'},point:{pointId:'point-1',bindingId:'binding-1',channelId:'channel-1',sourceGeneration:'1',value:{kind:'uint64',value:'18446744073709551615'},quality:{validity:'good',freshness:'fresh',test:false,substituted:false,raw:{protocol:'IEC104',bits:'18446744073709551615'}},sourceTime:{seconds:'100',nanos:123000000,precision:'millisecond',trust:'untrusted'},receivedTime:{seconds:'101',nanos:0}},ruleFingerprints:[{ruleId:'rule-1',ruleVersion:'v1',sha256:'f'.repeat(64)}],receivedNextSequence:'4',consumerNextSequence:'2',inputStatus:'covered'});
const anchorPage=()=>({schemaVersion:1,projectId:'project-1',pointId:'point-1',complete:false,anchors:[anchorRecord()],nextAfterOrdinal:null});
const monoAnchorRecord=()=>{
  const item=anchorRecord(),anchor=item.anchor;
  Object.assign(anchor,{schemaVersion:2,observationBoundaryId:'observation-boundary-1',observationCursor:{streamId:'observation-stream-1',
    context:{projectId:anchor.projectId,nodeId:anchor.nodeId,configRevision:anchor.configRevision,captureId:anchor.captureId,monotonicEpoch:'mono-epoch-1'},
    nextSequence:'9007199254740993',lastStoreSequence:'9007199254740992',storeThroughSequence:'9007199254740992',monotonicNanos:'18446744073709551615'}});
  return item;
};
test('anchor preserves typed snapshot original revision and distinct received and consumer progress',()=>{
  const item=anchorRecord();assert.equal(validateRecoveryAnchor(item,'project-1','point-1'),true);
  assert.equal(anchorInputNames[item.inputStatus],'声明的 SOE 输入已保留');assert.equal(item.consumerNextSequence,'2');
  item.inputStatus='pending';item.receivedNextSequence='3';assert.equal(validateRecoveryAnchor(item,'project-1','point-1'),true);
  item.inputStatus='gap';item.receivedNextSequence='1';item.consumerNextSequence='1';assert.equal(validateRecoveryAnchor(item,'project-1','point-1'),true);
  item.point.value={kind:'decimal',coefficient:'-9223372036854775808',scale:18};item.point.sourceTime=null;assert.equal(validateRecoveryAnchor(item,'project-1','point-1'),true);
});
test('schema2 anchor preserves exact original monotonic evidence while the public query stays incomplete SOE-only',async()=>{
  const original=monoAnchorRecord();assert.equal(validateRecoveryAnchor(original,'project-1','point-1'),true);
  const legacy=anchorRecord();original.ordinal='2';original.anchor.anchorId='anchor-2';
  const page={...anchorPage(),anchors:[legacy,original]},unchanged=structuredClone(page);
  const result=await createAlarmClient({projectId:'project-1'},async()=>response(page)).anchors('point-1');
  assert.deepEqual(result,unchanged);assert.deepEqual(page,unchanged,'Validation never strips or rewrites v2 evidence');
  assert.equal(result.schemaVersion,1);assert.equal(result.complete,false);assert.ok(result.anchors.every(item=>item.anchor.coverage==='soeOnly'));
  assert.equal(Object.hasOwn(result,'installable'),false);assert.equal(result.anchors[1].anchor.observationCursor.nextSequence,'9007199254740993');
  const baseline=monoAnchorRecord();Object.assign(baseline.anchor.observationCursor,{nextSequence:'1',lastStoreSequence:'0',storeThroughSequence:'0',monotonicNanos:'0'});
  assert.equal(validateRecoveryAnchor(baseline,'project-1','point-1'),true,'Zero original positions remain explicit rather than inventing an observation');
});
test('schema2 anchor rejects missing unknown mismatched or noncanonical observation evidence',async()=>{
  const corruptions=[
    item=>{delete item.anchor.observationBoundaryId;},item=>{item.anchor.observationBoundaryId='bad/id';},
    item=>{delete item.anchor.observationCursor;},item=>{item.anchor.observationCursor=null;},item=>{item.anchor.observationCursor=[];},
    item=>{item.anchor.observationCursor.extra=true;},item=>{delete item.anchor.observationCursor.monotonicNanos;},
    item=>{item.anchor.observationCursor.streamId='';},item=>{item.anchor.observationCursor.context.extra=true;},
    item=>{delete item.anchor.observationCursor.context.monotonicEpoch;},item=>{item.anchor.observationCursor.context.monotonicEpoch='../bad';},
    ...['projectId','nodeId','configRevision','captureId'].map(key=>item=>{item.anchor.observationCursor.context[key]='other-valid-id';}),
    ...['nextSequence','lastStoreSequence','storeThroughSequence','monotonicNanos'].flatMap(key=>[
      item=>{item.anchor.observationCursor[key]=1;},item=>{item.anchor.observationCursor[key]='01';},
      item=>{item.anchor.observationCursor[key]='-1';},item=>{item.anchor.observationCursor[key]='18446744073709551616';}]),
    item=>{item.anchor.observationCursor.nextSequence='0';},item=>{item.anchor.observationCursor.storeThroughSequence='9007199254740991';},
    item=>{item.anchor.observationCursor.storeThroughSequence='9007199254740993';},item=>{item.anchor.coverage='all';},
    item=>{item.anchor.schemaVersion=3;},item=>{item.anchor.schemaVersion=1;},item=>{item.anchor.installable=true;},
  ];
  for(const corrupt of corruptions){const item=monoAnchorRecord();corrupt(item);assert.equal(validateRecoveryAnchor(item,'project-1','point-1'),false);
    await assert.rejects(createAlarmClient({projectId:'project-1'},async()=>response({...anchorPage(),anchors:[item]})).anchors('point-1'),/未通过校验/);}
  for(const key of ['observationCursor','observationBoundaryId']){const legacy=anchorRecord();legacy.anchor[key]=monoAnchorRecord().anchor[key];assert.equal(validateRecoveryAnchor(legacy,'project-1','point-1'),false,'Legacy schema1 never accepts a partial schema2 extension');}
});
test('anchor query requests target point and immutable ordinal with no revision or installation fields',async()=>{
  const page=anchorPage();page.nextAfterOrdinal='1';let request;
  const body=await createAlarmClient({projectId:'project-1'},async(url,options)=>{request={url,options};return response(page);}).anchors('point-1');
  const url=new URL(request.url,'https://scada.example');assert.equal(url.pathname,'/api/v1/alarms/anchors');assert.deepEqual(Object.fromEntries(url.searchParams),{projectId:'project-1',pointId:'point-1',afterOrdinal:'0',limit:'100'});assert.equal(request.options.cache,'no-store');
  assert.equal(body.anchors[0].anchor.configRevision,'revision-original');assert.equal(body.anchors[0].point.value.value,'18446744073709551615');assert.equal(body.complete,false);
});
test('anchor rejects mismatched point version coverage or input-consumer progress claims',async()=>{
  const corruptions=[
    page=>{page.pointId='point-2';},page=>{page.complete=true;},page=>{page.install=true;},page=>{page.anchors[0].complete=true;},
    page=>{page.anchors[0].point.pointId='point-2';},page=>{page.anchors[0].anchor.projectId='project-2';},page=>{page.anchors[0].anchor.protocolVersion='2';},page=>{page.anchors[0].anchor.coverage='all';},
    page=>{page.anchors[0].receivedNextSequence='3';},page=>{page.anchors[0].inputStatus='pending';},page=>{page.anchors[0].consumerNextSequence='5';},page=>{page.anchors[0].receivedNextSequence='0';},
    page=>{page.anchors[0].anchor.eventReplayFrom='5';},page=>{page.anchors[0].anchor.eventNextSequence='10003';},page=>{page.anchors[0].anchor.pointNextSequence='18446744073709551615';},
    page=>{page.anchors[0].anchor.snapshotChunksSha256='A'.repeat(64);},page=>{page.anchors[0].point.value.value='18446744073709551616';},page=>{page.anchors[0].point.quality.raw.bits='-1';},page=>{page.anchors[0].point.sourceTime.nanos=123;},
    page=>{page.anchors[0].ruleFingerprints.push({...page.anchors[0].ruleFingerprints[0]});},page=>{page.anchors[0].ruleFingerprints[0].pointId='point-2';},page=>{page.anchors[0].ruleFingerprints[0].sha256='x'.repeat(64);},
  ];
  for(const corrupt of corruptions){const page=anchorPage();corrupt(page);await assert.rejects(createAlarmClient({projectId:'project-1'},async()=>response(page)).anchors('point-1'),/范围或版本|未通过校验/);}
});
test('anchor rejects duplicate IDs non-increasing ordinals and altered next cursors',async()=>{
  const corruptions=[page=>{page.anchors.push(structuredClone(page.anchors[0]));},page=>{const item=structuredClone(page.anchors[0]);item.ordinal='2';page.anchors.push(item);},page=>{page.nextAfterOrdinal='2';},page=>{page.anchors=[];page.nextAfterOrdinal='1';}];
  for(const corrupt of corruptions){const page=anchorPage();corrupt(page);await assert.rejects(createAlarmClient({projectId:'project-1'},async()=>response(page)).anchors('point-1'),/未通过校验/);}
  await assert.rejects(createAlarmClient({projectId:'project-1'},async()=>response(anchorPage())).anchors('point-1','1'),/未通过校验/);
});
test('anchor validates project point and unsigned cursor before sending',async()=>{
  let requests=0;const fetcher=async()=>{requests++;return response(anchorPage());};
  const client=createAlarmClient({projectId:'project-1'},fetcher);
  for(const [point,cursor]of [['','0'],['point-1','01'],['point-1','18446744073709551616'],['point-1','-1']])await assert.rejects(client.anchors(point,cursor),/范围或游标/);
  await assert.rejects(createAlarmClient({projectId:'../escape'},fetcher).anchors('point-1'),/范围或游标/);assert.equal(requests,0);
});
const replayReport=()=>{
  const original={...rule(),configRevision:'revision-original'};
  const baseline={...anchorRecord().point,value:{kind:'singlePoint',value:true}};
  const candidate={...structuredClone(baseline),receivedTime:{seconds:'105',nanos:0}};
  const event=sequence=>({...recoveryRecord().event,eventId:`paired-event-${sequence}`,sequence:String(sequence),value:{kind:'singlePoint',value:sequence===5},receivedTime:{seconds:String(100+sequence),nanos:0}});
  return {schemaVersion:1,projectId:'project-1',pointId:'point-1',nodeId:'node-1',configRevision:'revision-original',eventStreamId:'event-stream-1',captureId:'capture-1',start:{ordinal:'1',anchorId:'anchor-1',snapshotId:'snapshot-1',eventNextSequence:'4',point:baseline},end:{ordinal:'2',anchorId:'anchor-2',snapshotId:'snapshot-2',eventNextSequence:'6',point:structuredClone(candidate)},coverage:'soeOnly',complete:false,installable:false,checkedNextSequence:'6',pointInputCount:2,pointComparison:{comparison:'match',candidate},rules:[{rule:original,ruleId:'rule-1',ruleVersion:'v1',sha256:'f'.repeat(64),baselineCondition:'abnormal',candidateCondition:'abnormal',endCondition:'abnormal',comparison:'match'}],transitions:[{recordId:'a'.repeat(64),occurrenceId:'c'.repeat(64),occurrenceOrigin:'snapshot',ruleId:'rule-1',ruleVersion:'v1',ruleFingerprint:'f'.repeat(64),transition:'recovered',event:event(4)},{recordId:'b'.repeat(64),occurrenceId:'d'.repeat(64),occurrenceOrigin:'event',ruleId:'rule-1',ruleVersion:'v1',ruleFingerprint:'f'.repeat(64),transition:'activated',event:event(5)}],gaps:[],processedTime:{seconds:'200',nanos:0}};
};
test('paired selections retain capture and original rules across different TLS instance and point stream',()=>{
  const start=anchorRecord(),end=structuredClone(start);end.ordinal='2';end.anchor.anchorId='anchor-2';end.anchor.snapshotId='snapshot-2';end.anchor.instanceId='new-instance';end.anchor.sessionEpoch='2';end.anchor.pointStreamId='new-point-stream';end.anchor.eventNextSequence='6';end.point.sourceGeneration='2';
  assert.equal(compatibleReplayAnchors(start,end),true);
  for(const change of [value=>{value.anchor.captureId='other-capture';},value=>{value.anchor.configRevision='other-revision';},value=>{value.point.bindingId='other-binding';},value=>{value.ruleFingerprints[0].sha256='e'.repeat(64);},value=>{value.ordinal='1';},value=>{value.anchor.eventNextSequence='3';}]){const wrong=structuredClone(end);change(wrong);assert.equal(compatibleReplayAnchors(start,wrong),false);}
});
test('paired report preserves original configured rule and independent candidate endpoint evidence',()=>{
  const report=replayReport();assert.equal(validateAnchorReplayReport(report,'project-1','point-1','1','2'),true);
  assert.equal(report.rules[0].rule.booleanValue,true);assert.equal(report.start.point.receivedTime.seconds,'101');assert.equal(report.pointComparison.candidate.receivedTime.seconds,'105');assert.equal(report.complete,false);assert.equal(report.installable,false);
  report.end.point.receivedTime={seconds:'106',nanos:0};report.pointComparison.comparison='mismatch';report.gaps=[{code:'EndEvidenceMismatch',ruleId:'',fromSequence:'6',toSequence:'6'}];assert.equal(validateAnchorReplayReport(report,'project-1','point-1','1','2'),true);assert.equal(report.pointComparison.candidate.receivedTime.seconds,'105');
});
test('paired client uses read-only exact target and ordinal query and retains stable conversion identities',async()=>{
  const report=replayReport();const requests=[];const client=createAlarmClient({projectId:'project-1'},async(url,options)=>{requests.push({url,options});return response(structuredClone(report));});
  const first=await client.anchorReplay('point-1','1','2'),second=await client.anchorReplay('point-1','1','2');
  const url=new URL(requests[0].url,'https://scada.example');assert.equal(url.pathname,'/api/v1/alarms/anchor-replay');assert.deepEqual(Object.fromEntries(url.searchParams),{projectId:'project-1',pointId:'point-1',startOrdinal:'1',endOrdinal:'2'});assert.equal(requests[0].options.cache,'no-store');assert.equal(requests[0].options.body,undefined);
  assert.deepEqual(second.transitions,first.transitions);assert.equal(first.transitions[0].occurrenceOrigin,'snapshot');assert.equal(first.transitions[1].occurrenceOrigin,'event');
});
test('paired client rejects incomplete scope proof schema install claims and altered raw evidence',async()=>{
  const corruptions=[
    report=>{report.projectId='project-2';},report=>{report.pointId='point-2';},report=>{report.complete=true;},report=>{report.installable=true;},report=>{report.approved=true;},report=>{report.coverage='all';},
    report=>{report.start.ordinal='01';},report=>{report.end.ordinal='3';},report=>{report.end.anchorId='anchor-1';},report=>{report.checkedNextSequence='7';},report=>{report.start.point.sourceGeneration='0';},report=>{report.pointInputCount=1001;},
    report=>{report.rules[0].rule.pointId='point-2';},report=>{report.rules[0].rule.configRevision='current';},report=>{report.rules[0].rule.nodeId='node-2';},report=>{report.rules[0].ruleVersion='v2';},report=>{report.rules[0].candidateCondition='active';},report=>{report.rules.push(structuredClone(report.rules[0]));},
    report=>{report.pointComparison.candidate.pointId='point-2';},report=>{report.pointComparison.candidate.value={kind:'uint64',value:'18446744073709551616'};},report=>{report.pointComparison.candidate.quality.raw.bits='-1';},report=>{report.pointComparison.candidate.sourceTime.nanos=123;},
    report=>{report.transitions[0].event.pointId='point-2';},report=>{report.transitions[0].event.effectiveConfigRevision='current';},report=>{report.transitions[0].event.receivedTime.nanos=1000000000;},report=>{report.transitions[0].ruleFingerprint='e'.repeat(64);},report=>{report.transitions[0].transition='acknowledged';},report=>{report.transitions[1].occurrenceOrigin='snapshot';},report=>{report.transitions[0].recordId='not-a-hash';},
    report=>{report.transitions.push(structuredClone(report.transitions[0]));},report=>{report.transitions.reverse();},report=>{report.transitions[1].event.sequence='6';},report=>{report.pointInputCount=1;},report=>{report.gaps=[{code:'SequenceGap',ruleId:'other-rule',fromSequence:'4',toSequence:'5'}];},report=>{report.gaps=[{code:'SequenceGap',ruleId:'',fromSequence:'5',toSequence:'4'}];},
  ];
  for(const corrupt of corruptions){const report=replayReport();corrupt(report);await assert.rejects(createAlarmClient({projectId:'project-1'},async()=>response(report)).anchorReplay('point-1','1','2'),/未通过校验/);}
});
test('paired client refuses malformed unordered boundaries before requesting',async()=>{
  let requests=0;const client=createAlarmClient({projectId:'project-1'},async()=>{requests++;return response(replayReport());});
  for(const [point,start,end]of [['','1','2'],['point-1','0','2'],['point-1','01','2'],['point-1','2','2'],['point-1','3','2'],['point-1','1','18446744073709551616']])await assert.rejects(client.anchorReplay(point,start,end),/起止边界无效/);
  assert.equal(requests,0);
});
const checkpointReport=()=>{
  const report=replayReport();report.schemaVersion=2;
  const checkpoint=(endpoint,start)=>({checkpointId:(start?'1':'2').repeat(64),capturedTime:{seconds:'200',nanos:0},provenance:'postBoundary',state:{rowVersion:start?'7':'10',synchronized:true,active:true,acknowledged:start,indeterminate:false,occurrenceId:(start?'c':'d').repeat(64),acknowledgedBy:start?'user-original':'',acknowledgementId:start?'ack-original':'',acknowledgedTime:start?{seconds:'100',nanos:0}:null,identity:{projectId:'project-1',nodeId:'node-1',instanceId:start?'instance-1':'instance-after-restart',configRevision:'revision-original',streamId:start?'point-stream-1':'point-stream-after-restart'},lastSequence:'4',lastPoint:structuredClone(endpoint.point),pendingActive:null,pendingSince:null}});
  const result=report.rules[0];result.startCheckpoint=checkpoint(report.start,true);result.endCheckpoint=checkpoint(report.end,false);result.candidateState=Object.fromEntries(['active','indeterminate','occurrenceId','acknowledged','acknowledgedBy','acknowledgementId','acknowledgedTime','pendingActive','pendingSince'].map(key=>[key,result.endCheckpoint.state[key]]));
  report.transitions[0].occurrenceOrigin='checkpoint';report.gaps=[{code:'SoeOnlyCoverage',ruleId:'',fromSequence:'4',toSequence:'6'}];return report;
};
test('checkpoint report preserves frozen actual occurrence and confirmation without granting current eligibility',()=>{
  const report=checkpointReport();assert.equal(validateCheckpointReplayReport(report,'project-1','point-1','1','2'),true);
  assert.equal(report.rules[0].startCheckpoint.state.acknowledged,true);assert.equal(report.rules[0].startCheckpoint.state.acknowledgedBy,'user-original');assert.equal(report.transitions[0].occurrenceId,report.rules[0].startCheckpoint.state.occurrenceId);assert.equal(report.transitions[0].occurrenceOrigin,'checkpoint');
  assert.equal(report.rules[0].candidateState.acknowledged,false);assert.equal(Object.hasOwn(report.rules[0].candidateState,'synchronized'),false);assert.equal(report.installable,false);
  assert.equal(validateAnchorReplayReport(report,'project-1','point-1','1','2'),false);assert.equal(validateCheckpointReplayReport(replayReport(),'project-1','point-1','1','2'),false);
});
test('checkpoint client calls independent v2 endpoint and refuses v1 downgrade or v2 on v1',async()=>{
  let request;const context={projectId:'project-1'};const body=await createAlarmClient(context,async(url,options)=>{request={url,options};return response(checkpointReport());}).checkpointReplay('point-1','1','2');
  const url=new URL(request.url,'https://scada.example');assert.equal(url.pathname,'/api/v2/alarms/anchor-replay');assert.deepEqual(Object.fromEntries(url.searchParams),{projectId:'project-1',pointId:'point-1',startOrdinal:'1',endOrdinal:'2'});assert.equal(request.options.body,undefined);assert.equal(request.options.cache,'no-store');assert.equal(body.schemaVersion,2);
  await assert.rejects(createAlarmClient(context,async()=>response(replayReport())).checkpointReplay('point-1','1','2'),/未通过校验/);
  await assert.rejects(createAlarmClient(context,async()=>response(checkpointReport())).anchorReplay('point-1','1','2'),/未通过校验/);
});
test('checkpoint legacy absence retains null state and explicit missing evidence without inferred execution state',()=>{
  const report=checkpointReport();const result=report.rules[0];result.startCheckpoint=null;result.endCheckpoint=null;result.candidateState=null;result.baselineCondition=result.candidateCondition=result.endCondition='indeterminate';result.comparison='indeterminate';report.transitions=[];report.gaps.push({code:'StateCheckpointMissing',ruleId:'rule-1',fromSequence:'4',toSequence:'4'});
  assert.equal(validateCheckpointReplayReport(report,'project-1','point-1','1','2'),true);assert.equal(checkpointReplayGapNames.StateCheckpointMissing,'原边界缺少规则状态检查点');
  result.candidateState=checkpointReport().rules[0].candidateState;assert.equal(validateCheckpointReplayReport(report,'project-1','point-1','1','2'),false);
});
test('checkpoint pending evidence stays paired and delay coverage remains explicitly unsupported',()=>{
  const report=checkpointReport();const result=report.rules[0];result.rule.activationDelayMillis=1000;result.baselineCondition=result.candidateCondition=result.endCondition=result.comparison='unsupported';result.candidateState=null;report.transitions=[];result.startCheckpoint.state.pendingActive=false;result.startCheckpoint.state.pendingSince={seconds:'101',nanos:0};report.gaps.push({code:'DelayInputCoverageMissing',ruleId:'rule-1',fromSequence:'4',toSequence:'6'});
  assert.equal(validateCheckpointReplayReport(report,'project-1','point-1','1','2'),true);assert.equal(checkpointReplayGapNames.DelayInputCoverageMissing,'延时过程的普通输入覆盖不足');
  result.startCheckpoint.state.pendingSince=null;assert.equal(validateCheckpointReplayReport(report,'project-1','point-1','1','2'),false);
});
test('checkpoint client rejects corrupted scope provenance booleans confirmation and real occurrence references',async()=>{
  const corruptions=[
    report=>{report.complete='false';},report=>{report.installable=0;},report=>{report.rules[0].startCheckpoint.provenance='cached';},report=>{report.rules[0].startCheckpoint.checkpointId='not-a-hash';},
    report=>{report.rules[0].startCheckpoint.state.identity.projectId='project-2';},report=>{report.rules[0].startCheckpoint.state.identity.configRevision='current';},report=>{report.rules[0].startCheckpoint.state.lastPoint.pointId='point-2';},report=>{report.rules[0].startCheckpoint.state.lastPoint.receivedTime.seconds='102';},
    report=>{report.rules[0].startCheckpoint.state.synchronized=false;},report=>{report.rules[0].startCheckpoint.state.active=1;},report=>{report.rules[0].startCheckpoint.state.rowVersion='0';},report=>{report.rules[0].startCheckpoint.state.acknowledgedTime=null;},
    report=>{report.rules[0].candidateState.synchronized=true;},report=>{report.rules[0].candidateState.acknowledgedBy='forged';},report=>{report.rules[0].candidateState.pendingActive=true;},report=>{report.rules[0].candidateState.occurrenceId='';},
    report=>{report.transitions[0].occurrenceId='e'.repeat(64);},report=>{report.rules[0].startCheckpoint=null;},report=>{report.transitions[1].occurrenceOrigin='checkpoint';},report=>{report.transitions[0].occurrenceOrigin='unknown';},report=>{report.start=null;},report=>{report.transitions=[null];},
  ];
  for(const corrupt of corruptions){const report=checkpointReport();corrupt(report);await assert.rejects(createAlarmClient({projectId:'project-1'},async()=>response(report)).checkpointReplay('point-1','1','2'),/未通过校验/);}
});
test('checkpoint client refuses malformed scope and ordinal pair without sending',async()=>{
  let requests=0;const client=createAlarmClient({projectId:'project-1'},async()=>{requests++;return response(checkpointReport());});
  for(const [point,start,end]of [['','1','2'],['point-1','0','2'],['point-1','01','2'],['point-1','2','1']])await assert.rejects(client.checkpointReplay(point,start,end),/起止边界无效/);assert.equal(requests,0);
});
test('checkpoint origin binds a stable non-hash old occurrence while event and v1 identities stay hashed',async()=>{
  const report=checkpointReport();report.rules[0].startCheckpoint.state.occurrenceId='occ-original';report.transitions[0].occurrenceId='occ-original';
  const valid=await createAlarmClient({projectId:'project-1'},async()=>response(report)).checkpointReplay('point-1','1','2');assert.equal(valid.transitions[0].occurrenceId,'occ-original');
  for(const corrupt of [value=>{value.transitions[0].occurrenceId='occ-other';},value=>{value.transitions[1].occurrenceId='non-hash-event';},value=>{value.rules[0].startCheckpoint.state.occurrenceId='bad/id';value.transitions[0].occurrenceId='bad/id';},value=>{value.transitions[0].occurrenceOrigin='snapshot';}]){const bad=structuredClone(report);corrupt(bad);await assert.rejects(createAlarmClient({projectId:'project-1'},async()=>response(bad)).checkpointReplay('point-1','1','2'),/未通过校验/);}
  const v1=replayReport();v1.transitions[0].occurrenceId='occ-original';assert.equal(validateAnchorReplayReport(v1,'project-1','point-1','1','2'),false);
});

test('history validates explicit integer thresholds without accepting them as v1 float rules',()=>{
  const query=historyQuery(),page=historyPage(query),item=page.events[0];
  Object.assign(item.rule,{schemaVersion:2,kind:'integerHigh',threshold:9007199254740992,hysteresis:0});
  item.transition.point.value={kind:'int64',value:'9007199254740993'};
  assert.equal(validateAlarmHistoryPage(page,'project-1',query),true);
  item.rule.kind='integerLow';assert.equal(validateAlarmHistoryPage(page,'project-1',query),false);
  item.rule.kind='integerHigh';item.rule.schemaVersion=1;assert.equal(validateAlarmHistoryPage(page,'project-1',query),false);
});
test('history export uses separately authorized endpoint and preserves original v3 data without integer loss',async()=>{
 const query=historyQuery(),page=historyPage(query);page.events[0].rule={...page.events[0].rule,schemaVersion:3,severity:'critical',guidance:'核验\n<img src=x> =SUM(A1)'};let requested;
 const client=createAlarmClient({projectId:'project-1'},async(url,options)=>{requested={url,options};return response(page);});
 const exported=await client.historyExport(query);assert.equal(new URL(requested.url,'https://test').pathname,'/api/v1/alarms/history-export');assert.equal(requested.options.cache,'no-store');assert.deepEqual(exported,page);
 const roundTrip=JSON.parse(JSON.stringify(exported));assert.equal(roundTrip.events[0].transition.point.quality.raw.bits,'18446744073709551615');assert.equal(roundTrip.events[0].rule.guidance,page.events[0].rule.guidance);
});
test('history export does not reuse a previously read page after permission denial',async()=>{
 let calls=0;const client=createAlarmClient({projectId:'project-1'},async url=>{calls++;return url.includes('history-export')?{ok:false,status:403,json:async()=>({error:{message:'导出权限已撤销'}})}:response(historyPage());});
 await client.history(historyQuery());await assert.rejects(client.historyExport(historyQuery()),error=>error.status===403);assert.equal(calls,2);
});
test('history export validates response scope and page boundaries before download',async()=>{
 const page=historyPage();page.projectId='foreign';await assert.rejects(createAlarmClient({projectId:'project-1'},async()=>response(page)).historyExport(historyQuery()),error=>error.status===502);
 let calls=0;await assert.rejects(createAlarmClient({projectId:'project-1'},async()=>{calls++;return response(page);}).historyExport({...historyQuery(),limit:101}));assert.equal(calls,0);
});

test('snapshot export starts from zero and verifies complete page chain',async()=>{
 const first=historyPage();first.nextAfterOrdinal=first.scannedThroughOrdinal;
 const query=historyQuery();
 const last={...structuredClone(first),filters:{...first.filters,afterOrdinal:first.nextAfterOrdinal},events:[],scannedCount:0,nextAfterOrdinal:null};
 const snapshot={schemaVersion:2,projectId:'project-1',pointId:query.pointId,consistency:'databaseSnapshot',complete:true,recordCount:first.events.length,scannedCount:first.scannedCount,pages:[first,last]};
 let url;const read=body=>createAlarmClient({projectId:'project-1'},async input=>{url=input;return response(body);}).historySnapshotExport({...query,afterOrdinal:'99'});
 assert.deepEqual(await read(snapshot),snapshot);assert.equal(new URL(url,'https://test').pathname,'/api/v2/alarms/history-export');assert.equal(new URL(url,'https://test').searchParams.get('afterOrdinal'),'0');
 for(const mutate of [x=>x.pages.pop(),x=>x.recordCount++,x=>x.complete=false,x=>x.pages[1].filters.afterOrdinal='0',x=>x.pages[1].projectId='foreign',x=>x.pages[1].nextAfterOrdinal='99']){
  const invalid=structuredClone(snapshot);mutate(invalid);await assert.rejects(read(invalid),error=>error.status===502);
 }
});

test('dedicated heartbeat v4 validates timeout and original timer evidence',()=>{
 const heart={...rule(),schemaVersion:4,kind:'heartbeatTimeout',severity:'warning',guidance:'专用周期上送点',activationDelayMillis:1000};
 assert.deepEqual(validateRule(heart),[]);
 for(const change of [{schemaVersion:3},{severity:''},{activationDelayMillis:99},{recoveryDelayMillis:1},{threshold:1}])assert.ok(validateRule({...heart,...change}).length);
 const query=historyQuery(),page=historyPage(query);page.events[0].rule={...heart,configRevision:'revision-original'};
 page.events[0].transition.inputId='alarm-heartbeat-timeout';
 assert.equal(validateAlarmHistoryPage(page,'project-1',query),true);
 const bad=structuredClone(page);bad.events[0].transition.processedTime={...bad.events[0].transition.point.receivedTime};
 assert.equal(validateAlarmHistoryPage(bad,'project-1',query),false);
 page.events[0].transition.kind='recovered';assert.equal(validateAlarmHistoryPage(page,'project-1',query),false);
 page.events[0].transition.inputId='input-2';assert.equal(validateAlarmHistoryPage(page,'project-1',query),true);
});

test('compound rules preserve all/any conditions and validate returned arrays by content',async()=>{
 const composite=withCompound(rule());assert.deepEqual(validateRule(composite),[]);
 for(const corrupt of [r=>r.conditions.pop(),r=>r.conditions[0].kind='compound',r=>r.conditions[0].kind='integerLow',r=>r.conditions[0].pointId='foreign',r=>r.conditions[0].hysteresis=-1,r=>r.combination='xor']){
  const invalid=structuredClone(composite);corrupt(invalid);assert.ok(validateRule(invalid).length);
 }
 const ctx={projectId:'project-1',revisionId:'draft-1',csrfToken:'csrf'};
 const client=createAlarmClient(ctx,async()=>response({schemaVersion:1,projectId:ctx.projectId,revisionId:ctx.revisionId,revisionRowVersion:'2',record:{rule:structuredClone(composite),enabled:true,rowVersion:'1'}}));
 assert.deepEqual((await client.save(composite,true,'0','1')).record.rule,composite);
});
test('compound retained evidence honors integer precision and recovery hysteresis',()=>{
 const query=historyQuery(),page=historyPage(query),item=page.events[0];item.rule=withCompound(item.rule,true);
 item.rule.conditions=[{kind:'integerLow',threshold:10,hysteresis:1},{kind:'integerHigh',threshold:30,hysteresis:1}];
 item.transition.point.value={kind:'int64',value:'30'};assert.equal(validateAlarmHistoryPage(page,'project-1',query),true);
 item.transition.kind='recovered';item.transition.point.value.value='29';assert.equal(validateAlarmHistoryPage(page,'project-1',query),true);
 item.transition.point.value.value='30';assert.equal(validateAlarmHistoryPage(page,'project-1',query),false);
 item.transition.kind='activated';item.transition.point.value.value='9223372036854775807';item.rule.conditions[1].threshold=2**63;
 assert.equal(validateAlarmHistoryPage(page,'project-1',query),false);
 item.rule.combination='all';item.rule.conditions=[{kind:'integerHigh',threshold:10,hysteresis:1},{kind:'integerLow',threshold:30,hysteresis:1}];item.transition.point.value.value='20';
 assert.equal(validateAlarmHistoryPage(page,'project-1',query),true);
});

test('coverage anchor v3 keeps a separate catalog commitment and rejects relabelled legacy evidence',()=>{
  const item=anchorRecord();item.anchor.schemaVersion=3;item.anchor.catalogSha256='b'.repeat(64);
  assert.equal(validateRecoveryAnchor(item,'project-1','point-1'),true);
  delete item.anchor.catalogSha256;assert.equal(validateRecoveryAnchor(item,'project-1','point-1'),false);
  item.anchor.catalogSha256='b'.repeat(64);item.anchor.schemaVersion=1;assert.equal(validateRecoveryAnchor(item,'project-1','point-1'),false);
});
