import test from 'node:test';
import assert from 'node:assert/strict';
import {createDestination, createMapping, emptyConfiguration, literalIp, sourceEligibility, validateConfiguration, configurationRuntimeIssues, mappingCanRun, sourceCanRun, validId} from '../features/forwarding/model.mjs';
import {createForwardingClient} from '../features/forwarding/client.mjs';
import {readPendingForwardingOperation, persistPendingForwardingOperation, clearPendingForwardingOperation} from '../features/forwarding/pending.mjs';

const context = {projectId: 'project-1', revisionId: 'revision-1', actorUserId: 'actor-1', csrfToken: 'test-csrf'};
const point = {id: 'point-1', name: '断路器位置', type: 'single_point', unit: '', sourceStatus: 'active', inputs: [{bindingId: 'binding-1', channelId: 'channel-1', nodeId: 'node-1', enabled: true, ioa: 1, typeId: 30}]};
const fixture = protocol => {
  const value = emptyConfiguration(context.projectId), destination = createDestination(protocol, 'node-1');
  destination.destinationId = 'destination-1'; destination.name = '上级系统'; destination.enabled = true;
  value.destinations.push(destination); const mapping = createMapping(destination, point); mapping.mappingId = 'mapping-1'; value.mappings.push(mapping); return value;
};
const response = (body, status = 200) => ({ok: status >= 200 && status < 300, status, json: async () => body});
const receipt = {schemaVersion: 1, projectId: context.projectId, revisionId: context.revisionId, operationId: 'operation-1', configurationRowVersion: '2', revisionRowVersion: '9007199254740994', contentSha256: 'a'.repeat(64), replayed: false};
const storage = () => { const values = new Map(); return {getItem: key => values.get(key) ?? null, setItem: (key, value) => values.set(key, value), removeItem: key => values.delete(key), values}; };
const sourcePage = () => ({schemaVersion: 1, projectId: context.projectId, revisionId: context.revisionId, revisionRowVersion: '9007199254740993', nodes: [{nodeId: 'node-1'}, {nodeId: 'node-2'}], points: [{pointId: point.id, name: point.name, type: point.type, unit: point.unit, sourceStatus: point.sourceStatus, sources: structuredClone(point.inputs)}], nextAfterPointId: ''});

test('new IEC 104 destinations listen on all IPv4 interfaces while existing addresses remain valid', () => {
  const value = fixture('iec104Server');
  assert.equal(value.destinations[0].iec104Server.listenAddress, '0.0.0.0');
  assert.deepEqual(validateConfiguration(value), []);
  value.destinations[0].iec104Server.listenAddress = '127.0.0.1';
  assert.deepEqual(validateConfiguration(value), []);
  assert.equal(createDestination('modbusTcpServer').modbusTcpServer.listenAddress, '127.0.0.1');
});

test('source chooser requires a verified active unique source on the selected node', () => {
  assert.equal(sourceEligibility(point, 'node-1').eligible, true);
  assert.match(sourceEligibility(point, 'other-node').reason, /其他执行节点/);
  assert.equal(sourceEligibility({...point, sourceStatus: 'unbound'}, 'node-1').eligible, false);
  assert.equal(sourceEligibility({...point, inputs: [...point.inputs, {...point.inputs[0], bindingId: 'duplicate'}]}, 'node-1').eligible, false);
  assert.equal(sourceEligibility({...point, inputs: [{...point.inputs[0], enabled: false}]}, 'node-1').eligible, false);
  assert.equal(sourceEligibility({...point, sourceStatus: 'disabled'}, 'node-1').eligible, false);
  assert.equal(sourceEligibility({...point, type: 'counter'}, 'node-1').eligible, false);
  assert.equal(sourceEligibility({...point, inputs: [{...point.inputs[0], nodeId: ''}]}, 'node-1').eligible, false);
});
test('mapping defaults preserve dual-point and integer versus real source families', () => {
  for (const protocol of ['iec104Server', 'modbusTcpServer', 'udpSender']) assert.deepEqual(validateConfiguration(fixture(protocol)), []);
  const destination = createDestination('iec104Server', 'node-1');
  const double = createMapping(destination, {...point, type: 'double_point', inputs:[{...point.inputs[0],typeId:31}]});
  assert.equal(double.expectedPointType, 'double_point'); assert.equal(double.iec104Address.typeId, 31); assert.equal(double.enabled, true);
  const integer = {...point, type: 'analog', inputs: [{...point.inputs[0], typeId: 35}]};
  assert.equal(createMapping(destination, integer).iec104Address.typeId, 35);
  const modbus = createDestination('modbusTcpServer', 'node-1');
  assert.equal(createMapping(modbus, integer).modbusAddress.valueEncoding, 'int16');
  const real = createMapping(modbus, {...integer, inputs: [{...integer.inputs[0], typeId: 36}]});
  assert.equal(real.modbusAddress.valueEncoding, 'float64'); assert.equal(real.modbusAddress.registerCount, 4);
});
test('IEC double and integer CP56 are supported with a timed source; Modbus requires quality consent', () => {
  const destination = createDestination('iec104Server', 'node-1'); destination.enabled = true;
  const double = createMapping(destination, {...point, type: 'double_point', inputs:[{...point.inputs[0],typeId:31}]});
  const integer = createMapping(destination, {...point, type: 'analog', inputs: [{...point.inputs[0], typeId: 35}]}, 1);
  assert.equal(mappingCanRun(double, destination), true); assert.equal(double.enabled, true); assert.equal(integer.enabled, true);
  const value = emptyConfiguration(context.projectId); value.destinations.push(destination); value.mappings.push({...double, enabled: true});
  assert.deepEqual(configurationRuntimeIssues(value),[]);
  const modbus = fixture('modbusTcpServer'); assert.equal(modbus.destinations[0].qualityLossPolicy, 'reject');
  assert.ok(configurationRuntimeIssues(modbus).some(issue => issue.includes('显式选择')));
  modbus.destinations[0].qualityLossPolicy = 'allowWithDiagnostic'; assert.deepEqual(configurationRuntimeIssues(modbus), []);
  const invalid = fixture('iec104Server'); invalid.mappings[0].iec104Address.ioa = 0;
  assert.ok(validateConfiguration(invalid).some(issue => issue.includes('从 1 开始')));
});
test('draft validation reserves disabled addresses and refuses control and unsupported persistence', () => {
  const value = fixture('iec104Server');
  value.mappings.push({...value.mappings[0], mappingId: 'mapping-2', enabled: false});
  assert.ok(validateConfiguration(value).some(error => error.includes('IOA 重复')));
  value.mappings.pop(); value.destinations[0].iec104Server.clockSynchronizationEnabled = true;
  assert.ok(validateConfiguration(value).length);
  const modbus = fixture('modbusTcpServer'); modbus.destinations[0].modbusTcpServer.writePolicy = 'emitDataInput';
  assert.ok(validateConfiguration(modbus).length);
  const persistent = fixture('udpSender'); persistent.destinations[0].sendPolicy.durable = true;
  assert.ok(validateConfiguration(persistent).some(error => error.includes('非持久')));
});
test('Modbus interval ownership catches overlap and out of range output', () => {
  const value = fixture('modbusTcpServer'), destination = value.destinations[0];
  const realPoint = {...point, id: 'point-2', type: 'analog', inputs: [{...point.inputs[0], typeId: 36}]};
  const analog = createMapping(destination, realPoint); analog.mappingId = 'mapping-2'; analog.modbusAddress.table = 'inputRegister'; analog.modbusAddress.offset = 65533;
  value.mappings.push(analog); assert.ok(validateConfiguration(value).some(error => error.includes('范围')));
  analog.modbusAddress.offset = 4;
  value.mappings.push({...structuredClone(analog), mappingId: 'mapping-3', modbusAddress: {...analog.modbusAddress, offset: 6}, enabled: false});
  assert.ok(validateConfiguration(value).some(error => error.includes('重叠')));
});
test('network literals and stable identities reject alternate textual authority', () => {
  assert.equal(literalIp('127.0.0.1'), true); assert.equal(literalIp('::1'), true);
  for (const value of ['localhost', '127.0.0.1\n', '127.0.0.999', '127.00.0.1', 'http://127.0.0.1', '::1]@remote']) assert.equal(literalIp(value), false);
  assert.equal(validId('a'.repeat(64)), true); assert.equal(validId('a'.repeat(65)), false); assert.equal(validId('operation-1\n'), false);
});
test('center client sends one CAS-bound draft write and keeps 64-bit versions as strings', async () => {
  const seen = [], client = createForwardingClient(context, async (url, options) => { seen.push({url, options}); return response(receipt); });
  assert.equal((await client.save(fixture('udpSender'), '1', '9007199254740993', 'operation-1')).revisionRowVersion, receipt.revisionRowVersion);
  assert.equal(seen[0].url, '/api/v1/forwarding/draft');
  assert.equal(seen[0].options.method, 'PUT'); assert.equal(seen[0].options.headers['X-CSRF-Token'], context.csrfToken);
  const body = JSON.parse(seen[0].options.body);
  assert.equal(body.expectedRevisionRowVersion, '9007199254740993'); assert.equal(body.expectedConfigurationRowVersion, '1'); assert.equal(body.configuration.destinations[0].nodeId, 'node-1');
  assert.equal(seen.length, 1); assert.doesNotMatch(seen[0].url, /management|forward\/api/);
});
test('client rejects mismatched project, draft, operation and extra receipt fields', async () => {
  for (const patch of [{projectId: 'other'}, {revisionId: 'other'}, {operationId: 'operation-other'}, {contentSha256: 'a'.repeat(64) + '\n'}, {configurationRowVersion: '02'}, {unknown: true}]) {
    const client = createForwardingClient(context, async () => response({...receipt, ...patch}));
    await assert.rejects(client.operation('operation-1'), error => error.status === 502);
  }
  const body = {schemaVersion: 1, projectId: context.projectId, revisionId: 'other-draft', revisionRowVersion: '1', configurationRowVersion: '0', contentSha256: 'a'.repeat(64), configuration: emptyConfiguration(context.projectId)};
  await assert.rejects(createForwardingClient(context, async () => response(body)).draft(), error => error.status === 502);
});
test('read configuration keeps the formal configuration revision and digest fields distinct from the shared draft version', async () => {
  const body = {schemaVersion: 1, projectId: context.projectId, revisionId: context.revisionId, revisionRowVersion: '9007199254740993', configurationRowVersion: '2', contentSha256: 'b'.repeat(64), configuration: fixture('udpSender')};
  const value = await createForwardingClient(context, async () => response(body)).draft();
  assert.equal(value.configurationRowVersion, '2'); assert.equal(value.revisionRowVersion, '9007199254740993'); assert.equal(value.contentSha256, body.contentSha256);
  for (const change of [{configurationRowVersion: '02'}, {configurationRowVersion: 2}, {contentSha256: ''}, {contentSha256: 'b'.repeat(64) + '\n'}, {rowVersion: '2'}]) {
    await assert.rejects(createForwardingClient(context, async () => response({...body, ...change})).draft(), error => error.status === 502);
  }
});
test('no draft action starts a request before a valid project and revision are selected', async () => {
  let calls = 0;
  const fetcher = async () => { calls++; return response({}); };
  for (const scope of [{...context, projectId: ''}, {...context, revisionId: ''}, {...context, revisionId: undefined}]) {
    const client = createForwardingClient(scope, fetcher);
    await assert.rejects(client.draft(), error => error.status === 400);
    await assert.rejects(client.sources(), error => error.status === 400);
    await assert.rejects(client.save(fixture('udpSender'), '1', '1', 'operation-1'), error => error.status === 400);
    await assert.rejects(client.operation('operation-1'), error => error.status === 400);
  }
  assert.equal(calls, 0);
});
test('source directory uses the center read API with server node and name filters and string versions', async () => {
  const seen = [], client = createForwardingClient(context, async (url, options) => { seen.push({url, options}); return response(sourcePage()); });
  const body = await client.sources({nodeId: 'node-1', q: '断路器', limit: 64});
  const url = new URL(seen[0].url, 'http://127.0.0.1');
  assert.equal(url.pathname, '/api/v1/forwarding/sources'); assert.equal(url.searchParams.get('nodeId'), 'node-1'); assert.equal(url.searchParams.get('q'), '断路器');
  assert.equal(body.revisionRowVersion, '9007199254740993'); assert.equal(body.points[0].id, point.id); assert.equal(body.points[0].inputs[0].nodeId, 'node-1');
  assert.deepEqual(body.nodes, [{nodeId: 'node-1'}, {nodeId: 'node-2'}]); assert.equal(seen.length, 1);
  assert.doesNotMatch(seen[0].url, /draft-points|draft-channels|management/);
});
test('source directory rejects wrong scope, broken cursors, duplicated nodes and incomplete active writers', async () => {
  const variants = [];
  for (const change of [{projectId: 'other'}, {revisionId: 'other'}, {revisionRowVersion: '01'}, {nextAfterPointId: 'unrelated'}, {nodes: [{nodeId: 'node-1'}, {nodeId: 'node-1'}]}]) variants.push({...sourcePage(), ...change});
  let page = sourcePage(); page.points[0].sources.push({...page.points[0].sources[0], bindingId: 'binding-2'}); variants.push(page);
  page = sourcePage(); page.points[0].sources[0].nodeId = ''; variants.push(page);
  page = sourcePage(); page.points[0].sources = Array.from({length: 17}, (_, index) => ({...point.inputs[0], bindingId: `binding-${index}`})); variants.push(page);
  page = sourcePage(); page.points[0].sources[0].channelId += '\n'; variants.push(page);
  page = sourcePage(); page.points[0].sourceStatus = 'pretend_online'; variants.push(page);
  for (const body of variants) await assert.rejects(createForwardingClient(context, async () => response(body)).sources(), error => error.status === 502);
  await assert.rejects(createForwardingClient(context, async () => response(sourcePage())).sources({afterPointId: point.id}), error => error.status === 502);
});
test('inactive source evidence remains visible while server filtering cannot reveal another node', async () => {
  const inactive = sourcePage(); inactive.points[0].sourceStatus = 'unbound'; inactive.points[0].sources[0].nodeId = ''; inactive.points[0].sources[0].enabled = false;
  const body = await createForwardingClient(context, async () => response(inactive)).sources();
  assert.equal(sourceEligibility(body.points[0], 'node-1').eligible, false);
  await assert.rejects(createForwardingClient(context, async () => response(sourcePage())).sources({nodeId: 'node-2'}), error => error.status === 502);
  let requests = 0;
  await assert.rejects(createForwardingClient(context, async () => { requests++; return response(sourcePage()); }).sources({q: 'bad\nquery'}), error => error.status === 400);
  assert.equal(requests, 0);
});
test('source client accepts server Unicode case folding without guessing its search semantics', async () => {
  const evidence = sourcePage(); evidence.points[0].name = 'Straße';
  let requestUrl = '';
  const client = createForwardingClient(context, async url => { requestUrl = url; return response(evidence); });
  const body = await client.sources({nodeId: 'node-1', q: 'STRASSE'});
  assert.equal(body.points[0].name, 'Straße'); assert.equal(body.points[0].inputs[0].nodeId, 'node-1');
  assert.equal(new URL(requestUrl, 'http://127.0.0.1').searchParams.get('q'), 'STRASSE');
});
test('unknown save reference survives remount only for the same actor and never persists draft or credentials', () => {
  const store = storage(); assert.equal(persistPendingForwardingOperation(context, 'operation-1', store), true);
  const expected = {projectId: context.projectId, revisionId: context.revisionId, actorUserId: context.actorUserId, operationId: 'operation-1'};
  assert.deepEqual(readPendingForwardingOperation(context, store), expected);
  assert.equal(readPendingForwardingOperation({...context, actorUserId: 'other'}, store), null);
  assert.equal(readPendingForwardingOperation({...context, revisionId: 'other'}, store), null);
  assert.equal(persistPendingForwardingOperation(context, 'operation-2', store), false);
  assert.doesNotMatch([...store.values.values()].join(''), /csrfToken|password|configuration|destinations/);
  clearPendingForwardingOperation(context, 'operation-other', store); assert.deepEqual(readPendingForwardingOperation(context, store), expected);
  clearPendingForwardingOperation(context, 'operation-1', store); assert.equal(readPendingForwardingOperation(context, store), null);
});
test('unavailable session storage prevents sending a new write and equipment references cannot alias', () => {
  const denied = {getItem() { return null; }, setItem() { throw new Error('blocked'); }};
  assert.equal(persistPendingForwardingOperation(context, 'operation-1', denied), false);
  const store = storage();
  store.setItem('powercomm.equipment.pending:' + JSON.stringify([context.actorUserId, context.projectId, context.revisionId]), JSON.stringify({...context, operationId: 'equipment-operation'}));
  assert.equal(readPendingForwardingOperation(context, store), null);
});

test('untimed 104 input defaults to untimed output while CP56 sources retain timestamps', () => {
  for (const [inputType, type, expected] of [[1,'single_point',1],[13,'analog',13],[30,'single_point',30],[36,'analog',36]]) {
    const cfg=fixture('iec104Server'), d=cfg.destinations[0];
    cfg.mappings=[createMapping(d,{...point,type,inputs:[{...point.inputs[0],typeId:inputType}]})];
    assert.equal(cfg.mappings[0].iec104Address.typeId,expected);
    assert.equal(cfg.mappings[0].enabled,true);
    assert.deepEqual(validateConfiguration(cfg),[]);
    if(type==='analog') {cfg.mappings[0].operation='scaleOffset';cfg.mappings[0].scale=2;assert.deepEqual(validateConfiguration(cfg),[]);}
  }
});

test('numbered source pages validate totals, scope and revision without scanning cursors', async () => {
  const body={...sourcePage(),channels:[{channelId:'channel-1',nodeId:'node-1',name:'东站采集'}],pageNumber:3,pageSize:10,totalCount:21,totalPages:3};
  const requests=[];const client=createForwardingClient(context,async(url,options)=>{requests.push({url,options});return response(body);});
  const page=await client.sourcePage({revisionRowVersion:body.revisionRowVersion,pageNumber:'last',pageSize:10,nodeId:'node-1',channelId:'channel-1',pointType:'single_point'});
  assert.equal(page.pageNumber,3);assert.equal(page.totalCount,21);assert.equal(requests.length,1);assert.equal(requests[0].url,'/api/v1/forwarding/sources/page');assert.equal(requests[0].options.headers['X-CSRF-Token'],context.csrfToken);
  assert.equal(JSON.parse(requests[0].options.body).pageNumber,'last');
  for (const patch of [{totalCount:22},{totalPages:4},{pageNumber:4},{pageSize:20},{revisionRowVersion:'8'},{channels:[{channelId:'channel-1',nodeId:'foreign-node',name:'其他节点'}]}]) {
    await assert.rejects(createForwardingClient(context,async()=>response({...body,...patch})).sourcePage({revisionRowVersion:body.revisionRowVersion,pageNumber:'last',pageSize:10,nodeId:'node-1'}));
  }
  await assert.rejects(client.sourcePage({revisionRowVersion:body.revisionRowVersion,pageSize:128}));
});
test('selected point filtering preserves the explicit snapshot and rejects foreign response rows', async () => {
  const body={...sourcePage(),channels:[{channelId:'channel-1',nodeId:'node-1',name:'东站采集'}],pageNumber:1,pageSize:50,totalCount:1,totalPages:1};
  body.points[0].selectionIndex=0;
  let request;const client=createForwardingClient(context,async(url,options)=>{request=JSON.parse(options.body);return response(body);});
  await client.sourcePage({revisionRowVersion:body.revisionRowVersion,selectedPointIds:[point.id],searchSelectionIndexes:[0],acquiredOnly:false,q:'IOA 100'});
  assert.deepEqual(request.selectedPointIds,[point.id]);assert.deepEqual(request.searchSelectionIndexes,[0]);assert.equal(request.acquiredOnly,false);
  await assert.rejects(client.sourcePage({revisionRowVersion:body.revisionRowVersion,selectedPointIds:['other-point']}),/映射身份|范围外/);
  const failed=createForwardingClient(context,async()=>response({message:'已撤权'},403));await assert.rejects(failed.sourcePage({revisionRowVersion:body.revisionRowVersion}),error=>error.status===403);
});

test('source selection uses executor capabilities and patrol UDP cannot enable double points', () => {
  const iec=createDestination('iec104Server','node-1');
  assert.equal(sourceCanRun(point,iec),true);
  assert.equal(sourceCanRun({...point,type:'double_point',inputs:[{...point.inputs[0],typeId:3}]},iec),true);
  assert.equal(sourceCanRun({...point,type:'analog',inputs:[{...point.inputs[0],typeId:35}]},iec),true);
  const udp=createDestination('udpSender','node-1');udp.udpSender.payloadProfileId='ev8000.point.v1';
  const dual={...point,type:'double_point'};
  assert.equal(sourceCanRun(dual,udp),false);assert.equal(mappingCanRun(createMapping(udp,dual),udp),false);assert.equal(createMapping(udp,dual).enabled,false);
});

test('same source with multiple output mappings retains separate, validated selection positions', async () => {
  const base=sourcePage(),first=base.points[0],body={...base,channels:[{channelId:'channel-1',nodeId:'node-1',name:'东站'}],points:[{...first,selectionIndex:0},{...first,selectionIndex:1}],totalCount:2,pageNumber:1,pageSize:10,totalPages:1};
  const read=value=>createForwardingClient(context,async()=>response(value)).sourcePage({revisionRowVersion:base.revisionRowVersion,pageSize:10,selectedPointIds:[point.id,point.id],acquiredOnly:false});
  assert.deepEqual((await read(body)).points.map(row=>row.selectionIndex),[0,1]);
  await assert.rejects(read({...body,points:[{...first,selectionIndex:0},{...first,selectionIndex:0}]}),/映射身份/);
});


test('原点表索引查询绑定通道并拒绝重复或伪造序号',async()=>{
 const row={pointId:'point-1',fileId:'file-1',fileName:'points.csv',sourceSheet:'',sourceSheetOrder:1,sourceOrder:1,sourceRow:2};
 const base={...sourcePage(),channels:[{channelId:'channel-1',nodeId:'node-1',name:'通道'}],totalCount:1,pageNumber:1,pageSize:100,totalPages:1,originalOrder:[row]};
 const options={revisionRowVersion:base.revisionRowVersion,nodeId:'node-1',channelId:'channel-1',pageSize:100,includeOriginalOrder:true};
 let sent;const client=createForwardingClient(context,async(url,init)=>{sent=JSON.parse(init.body);return response(base);});
 assert.deepEqual((await client.sourcePage(options)).originalOrder,[row]);assert.equal(sent.includeOriginalOrder,true);
 for(const originalOrder of [[row,row],[{...row,sourceOrder:0}],[{...row,pointId:'invalid id'}]]){
  const bad=createForwardingClient(context,async()=>response({...base,originalOrder}));await assert.rejects(bad.sourcePage(options),{status:502});
 }
 await assert.rejects(client.sourcePage({...options,pageNumber:2}),{status:400});
});

test('engineering-only acquisition channel mode cannot contradict its target settings or grant authority', () => {
  const value=fixture('iec104Server');
  const target={targetId:'t1',nodeId:'node-1',pointId:'point-1',action:'close',enabled:false,approvalRequired:true,
    configRevision:'forwarding-config-only',executionMode:'protocol',
    protocolControl:{channelId:'channel-1',typeId:45,selectBeforeExecute:true}};
  value.controlPoints=[target];
  value.acquisitionControlModes={'channel-1':'direct'};
  assert.match(validateConfiguration(value).join(),/不一致/);
  target.protocolControl.selectBeforeExecute=false;
  assert.deepEqual(validateConfiguration(value),[]);
  target.enabled=true;
  assert.match(validateConfiguration(value).join(),/状态无效/);
  target.enabled=false;
  for(const bad of [{},{'channel-1':true},{'bad/channel':'direct'},[]]){
    value.acquisitionControlModes=bad;
    assert.match(validateConfiguration(value).join(),/控制方式无效/);
  }
});

test('IEC 104 typed monitoring keeps timed/untimed families and rejects unbounded MMS integers',()=>{
  const d=createDestination('iec104Server','node-1');
  for(const [logical,src,out] of [['double_point',3,3],['double_point',31,31],['analog',11,11],['analog',35,35],['counter',15,15],['counter',37,37]]) {
    const p={...point,type:logical,inputs:[{...point.inputs[0],typeId:src}]};
    assert.equal(sourceEligibility(p,d.nodeId).eligible,true);
    assert.equal(createMapping(d,p).iec104Address.typeId,out);
    assert.equal(createMapping(d,p).enabled,true);
  }
  const wide={...point,type:'analog',inputs:[{...point.inputs[0],typeId:undefined,protocol:'iec61850',mmsType:'integer'}]};
  assert.equal(sourceCanRun(wide,d),false);
  const dp={...wide,type:'double_point',inputs:[{...wide.inputs[0],mmsType:'double_point'}]};
  assert.equal(createMapping(d,dp).iec104Address.typeId,3);
});
