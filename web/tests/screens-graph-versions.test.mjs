import test from 'node:test';
import assert from 'node:assert/strict';
import catalog from '../../contracts/equipment/v1/primary-wiring.example.json' with {type:'json'};
import original from '../../contracts/screens/v1/examples/primary-wiring.scene.json' with {type:'json'};
import {assertGraphUnchanged,checkGraphScope,graphVersionClient,pendingGraphRestore,
  reconcileGraphDraft,restoreGraphDraft,sameGraphContent} from '../features/screens/graph-versions.mjs';
import {compareGraphs,locateChange} from '../features/screens/graph-compare.mjs';
import {auditGraphSnapshot,graphPublicationIdentity,preflightGraph,verifyGraphPublication} from '../features/screens/graph-preflight.mjs';
import {createElement,createScene,validateScene} from '../features/screens/model.mjs';
import {retargetPrimaryLead} from '../features/screens/primary-references.mjs';

const projectId=catalog.projectId;
const context={actorUserId:'engineer',projectId,csrfToken:'test-token'};
const signal=new AbortController().signal;
const header={schemaVersion:1,projectId,activeRevisionId:'live',projectRowVersion:'12'};
const draft={revisionId:'draft',revisionNumber:'9',revisionRowVersion:'3',status:'draft',
  basedOnRevisionId:'live',changeNote:'检查图模',updatedAtUtc:'2026-12-22T08:00:00.000Z'};
const live={...draft,revisionId:'live',revisionNumber:'8',status:'published',basedOnRevisionId:'old'};
const old={...live,revisionId:'old',revisionNumber:'7',basedOnRevisionId:null};
const sheet=screenId=>({...structuredClone(original),screenId});
const row=scene=>({screenId:scene.screenId,rowVersion:'2',scene});
const snapshot=(version=draft)=>({...header,version:{...version},directory:structuredClone(catalog),
  directoryRowVersion:'3',screens:[row(sheet('main')),row(sheet('peer'))]});
const reply=(data,status=200)=>new Response(JSON.stringify(data),{status});
const clientFor=data=>graphVersionClient(context,async()=>reply(data));

test('graph history uses exclusive decimal cursors, scope checks and uncached reads',async()=>{
  const page={...header,versions:[draft,live],nextBeforeRevisionNumber:'8'};
  const calls=[];
  const api=graphVersionClient(context,async(url,options)=>{
    calls.push({url,options});
    if (url.includes('revisionId=')) return reply(snapshot(old));
    return reply(url.includes('beforeRevisionNumber=')?{...page,versions:[old],nextBeforeRevisionNumber:null}:page);
  });
  const first=await api.list(signal);
  const second=await api.list(signal,first.nextBeforeRevisionNumber);
  checkGraphScope(first,second);
  assert.deepEqual(second.versions,[old]);
  assert.deepEqual(await api.get('old',signal),snapshot(old));
  const url='/api/v1/screens/versions?projectId='+projectId;
  assert.deepEqual(calls.map(c=>c.url),[url,url+'&beforeRevisionNumber=8',url+'&revisionId=old']);
  for (const {options} of calls) {
    assert.equal(options.credentials,'same-origin');
    assert.equal(options.cache,'no-store');
  }
  for (const cursor of [0,'0','01','-1','18446744073709551616']) await assert.rejects(api.list(signal,cursor));
  await assert.rejects(api.get('../old',signal));
  assert.equal(calls.length,3);
});

test('malformed, reordered or overlapping history pages are rejected without treating large versions as floats',async()=>{
  const page={...header,versions:[draft,live],nextBeforeRevisionNumber:null};
  for (const patch of [{schemaVersion:2},{projectId:'other'},{projectRowVersion:'0'},{versions:[live,draft]},
    {versions:[draft,{...live,revisionId:draft.revisionId}]},{versions:[{...draft,basedOnRevisionId:'stale'}]},
    {versions:[{...old,updatedAtUtc:'not-a-date'}]},{versions:[{...live,status:'active'}]},
    {versions:[],nextBeforeRevisionNumber:'1'},{nextBeforeRevisionNumber:'7'},
    {versions:Array.from({length:51},(_,i)=>({...old,revisionId:'r'+i,revisionNumber:String(80-i)}))}])
    await assert.rejects(clientFor({...page,...patch}).list(signal));
  await assert.rejects(clientFor(page).list(signal,'9'));
  const large={...page,versions:[{...live,revisionNumber:'9007199254740993'},{...old,revisionNumber:'9007199254740992'}]};
  assert.deepEqual(await clientFor(large).list(signal),large);
});

test('snapshot rows, directory and revision must form one valid project version',async()=>{
  const doc=snapshot(), item=doc.screens[0];
  for (const patch of [{version:live},{version:{...draft,basedOnRevisionId:'old'}},{directory:null},
    {directoryRowVersion:'0'},{directory:{...doc.directory,projectId:'other'}},{screens:[item,item]},
    {screens:[{...item,rowVersion:'0'}]},{screens:[{...item,screenId:'renamed'}]},
    {screens:[{...item,scene:{...item.scene,projectId:'other'}}]},
    {screens:[{...item,scene:{...item.scene,elements:[{id:'bad'}]}}]},
    {screens:Array.from({length:101},(_,i)=>row(sheet('d'+i)))}])
    await assert.rejects(clientFor({...doc,...patch}).get('draft',signal));
  const blank={...doc,activeRevisionId:null,version:{...draft,basedOnRevisionId:null},directory:null,
    directoryRowVersion:'0',screens:[]};
  assert.deepEqual(await clientFor(blank).get('draft',signal),blank);
});

test('content equality ignores new row assignments, but a review covers every version and byte of graph data',()=>{
  const before=snapshot(), after=structuredClone(before);
  after.screens.reverse();
  assertGraphUnchanged(before,after);
  for (const change of [
    d=>d.projectRowVersion='13',d=>d.activeRevisionId='later',d=>d.version.revisionRowVersion='5',
    d=>d.version.changeNote='更新',d=>d.directoryRowVersion='7',d=>d.screens[0].rowVersion='6']) {
    const next=structuredClone(after);
    change(next);
    assert(sameGraphContent(before,next));
    assert.throws(()=>assertGraphUnchanged(before,next));
  }
  for (const change of [d=>d.projectId='other',d=>d.directory.equipment[0].name='主变一',
    d=>d.screens.pop(),d=>d.screens[1].scene.elements[0].x++]) {
    const next=structuredClone(after);
    change(next);
    assert(!sameGraphContent(before,next));
    assert.throws(()=>assertGraphUnchanged(before,next));
  }
});

function recovery() {
  const source=snapshot(old), store=new Map(), calls=[], state={history:structuredClone(source)};
  const storage={getItem:key=>store.get(key)??null,setItem:(k,v)=>store.set(k,v),removeItem:k=>store.delete(k)};
  const locks={request:async(name,options,callback)=>{
    assert.deepEqual(options,{mode:'exclusive',ifAvailable:true});
    return callback({name});
  }};
  const client=graphVersionClient(context,async(url,options)=>{
    if (options.method!=='POST') {
      const id=new URL(url,'http://example.test').searchParams.get('revisionId');
      calls.push({id});
      if (id==='old') return reply(state.history);
      if (!state.created || id!==state.created.version.revisionId) return reply({message:'缺少原草稿'},404);
      return reply(state.created);
    }
    const input=JSON.parse(options.body);
    calls.push({input,url,options});
    if (state.reject) return reply({message:'拒绝创建'},state.reject);
    state.history.projectRowVersion='13';
    const version={...draft,revisionId:input.revisionId,revisionRowVersion:'1',changeNote:input.changeNote};
    state.created={...structuredClone(state.history),version,directoryRowVersion:'1',
      screens:state.history.screens.map(r=>({...structuredClone(r),rowVersion:'1'})).reverse()};
    if (state.disconnect) throw Error('connection closed');
    return reply({schemaVersion:1,projectId,version:{...version,...state.receipt}},201);
  });
  return {client,source,context,signal,storage,locks,changeNote:'  恢复历史接线  ',store,state,calls,
    writes:()=>calls.filter(c=>c.input),pending:()=>pendingGraphRestore(context,storage)};
}

test('restore posts only version evidence and a note then verifies the new draft and original snapshot',async()=>{
  const r=recovery();
  const restored=await restoreGraphDraft(r);
  assert.deepEqual(restored,r.state.created);
  const [{input,url,options}]=r.writes();
  assert.match(input.revisionId,/^graph-[0-9a-f-]{36}$/);
  assert.equal(url,'/api/v1/screens/versions');
  assert.equal(options.headers['X-CSRF-Token'],context.csrfToken);
  assert.deepEqual(input,{schemaVersion:1,projectId,revisionId:restored.version.revisionId,sourceRevisionId:'old',
    expectedSourceRowVersion:'3',expectedProjectRowVersion:'12',expectedActiveRevisionId:'live',changeNote:'恢复历史接线'});
  assert.deepEqual(r.calls.map(c=>c.id||'POST'),['old','POST',input.revisionId,'old']);
  assert.equal(restored.activeRevisionId,'live');
  assert.equal(r.pending(),null);
});

test('restore fails before writing on stale preview, missing lock, unusable storage, invalid source or cancellation',async()=>{
  const r=recovery();
  for (const patch of [{source:snapshot()},{changeNote:'  '},{source:{...r.source,activeRevisionId:null}},
    {context:{...context,projectId:'wrong'}},{locks:null},{locks:{request:(name,opts,cb)=>cb(null)}},
    {storage:null},{signal:AbortSignal.abort()}]) await assert.rejects(restoreGraphDraft({...r,...patch}));
  r.state.history.screens[0].scene.name='并发修改';
  await assert.rejects(restoreGraphDraft(r),/变化/);
  assert.equal(r.writes().length,0);
  assert.equal(r.pending(),null);
});

test('only definite pre-commit errors clear the restore intent',async()=>{
  for (const reject of [400,401,403,404,409,413,422,503]) {
    const r=recovery();
    r.state.reject=reject;
    await assert.rejects(restoreGraphDraft(r),{status:reject});
    assert.equal(!!r.pending(),reject===503);
    if (reject===503) {
      await assert.rejects(reconcileGraphDraft(r),{status:404});
      await assert.rejects(restoreGraphDraft(r),/待核查/);
      assert(r.pending());
    }
    assert.equal(r.writes().length,1);
  }
});

test('lost acknowledgement is reconciled by the original draft ID with no second POST or data in storage',async()=>{
  const r=recovery();
  r.state.disconnect=true;
  await assert.rejects(restoreGraphDraft(r),{status:0});
  const intent=r.pending();
  assert.equal(intent.revisionId,r.writes()[0].input.revisionId);
  assert(!/changeNote|csrfToken|directory|screens|elements/.test(JSON.stringify(intent)));
  for (const change of [{actorUserId:'other'},{projectId:'other'}])
    assert.equal(pendingGraphRestore({...context,...change},r.storage),null);
  await assert.rejects(restoreGraphDraft({...r,source:r.state.history}),/待核查/);
  assert.deepEqual(await reconcileGraphDraft(r),r.state.created);
  assert.deepEqual(r.calls.slice(-2).map(c=>c.id),[intent.revisionId,'old']);
  assert.equal(r.writes().length,1);
  assert.equal(r.pending(),null);
});

test('mismatched receipt, changed source, edited draft or altered content cannot clear uncertain recovery',async()=>{
  const r=recovery();
  r.state.receipt={revisionId:'other'};
  await assert.rejects(restoreGraphDraft(r),/回执/);
  const pending=r.pending(), saved=structuredClone(r.state);
  for (const change of [s=>s.created.version.revisionRowVersion='2',s=>s.created.version.basedOnRevisionId='other',
    s=>s.history.version.revisionRowVersion='6',s=>s.history.projectRowVersion='17',s=>s.created.directory.equipment.pop(),
    s=>s.created.screens[0].scene.name='异名',s=>s.created.screens.pop()]) {
    Object.assign(r.state,structuredClone(saved));
    change(r.state);
    await assert.rejects(reconcileGraphDraft(r));
    assert.deepEqual(r.pending(),pending);
  }
  const [key]=r.store.keys();
  for (const invalid of ['{',JSON.stringify({...pending,expectedProjectRowVersion:'0'})]) {
    r.store.set(key,invalid);
    assert.deepEqual(r.pending(),{invalid:true});
    await assert.rejects(reconcileGraphDraft(r));
    assert.equal(r.store.get(key),invalid);
  }
  assert.equal(r.writes().length,1);
});

test('compare by stable IDs despite reassigned rows and reordered equipment, terminals or sheets',()=>{
  const left=snapshot(old), right=snapshot();
  right.screens.reverse();
  right.screens[0].rowVersion='1';
  right.directory.equipment.reverse();
  right.directory.primaryWiring.devices[0].terminals.reverse();
  right.directory.primaryWiring.devices.reverse();
  right.directory.primaryWiring.nodes.reverse();
  assert.deepEqual(compareGraphs(left,right),{rows:[],counts:{added:0,removed:0,changed:0},screenCount:0});
  assert.throws(()=>compareGraphs(left,{...right,projectId:'elsewhere'}),/同一工程/);
  right.screens[0].scene.elements.reverse();
  const result=compareGraphs(left,right);
  assert.equal(result.rows.length,1);
  assert.equal(result.rows[0].screenId,'peer');
  assert.match(result.rows[0].details[0],/叠放顺序/);
});

test('a changed terminal shows old and new nodes and can be located on the preferred sheet',()=>{
  const left=snapshot(old), right=snapshot();
  right.directory.primaryWiring.devices[2].terminals[0].nodeId='bus-10';
  for (const r of right.screens) r.scene=retargetPrimaryLead(r.scene,'lead-m1-in','node-bus-10');
  const result=compareGraphs(left,right);
  assert.deepEqual(result.counts,{added:0,removed:0,changed:3});
  assert.equal(result.screenCount,2);
  const terminal=result.rows.find(r=>r.kind==='端子');
  assert.equal(terminal.equipmentId,'m1');
  assert.equal(terminal.terminalId,'in');
  assert.match(terminal.details.join(' '),/电机进线.*10 kV 母线/);
  assert.deepEqual(locateChange(terminal,left,right,'peer'),{screenId:'peer',elementId:'lead-m1-in'});
  const leads=result.rows.filter(r=>r.kind==='引线');
  assert.deepEqual(leads.map(r=>r.screenId),['main','peer']);
  for (const r of leads) assert.equal(locateChange(r,left,right),r);
});

test('removed devices and nodes resolve to the old sheet, and new screens do not match by caption',()=>{
  const left=snapshot(old), right=snapshot();
  right.screens=[row(createScene(projectId,'replacement',left.screens[0].scene.name))];
  right.directory=null;
  right.directoryRowVersion='0';
  const {rows,screenCount}=compareGraphs(left,right);
  assert.equal(screenCount,3);
  assert.deepEqual(rows.filter(r=>r.kind==='画面').map(r=>[r.screenId,r.action]),
    [['main','removed'],['peer','removed'],['replacement','added']]);
  const device=rows.find(r=>r.kind==='设备' && r.equipmentId==='t1');
  assert.deepEqual(locateChange(device,left,right,'main'),{screenId:'main',elementId:'device-t1'});
  const node=rows.find(r=>r.nodeId==='bus-110');
  assert.deepEqual(locateChange(node,left,right,'peer'),{screenId:'peer',elementId:'node-bus-110'});
  assert.deepEqual(locateChange({equipmentId:'missing'},left,right),{});
});

test('cross-sheet port, element and drawing changes retain individual locators',()=>{
  const left=snapshot(old), right=snapshot(), doc=right.screens[0].scene;
  const add=(owner,peer)=>owner.scene.elements.push({...createElement('junction',800,300),id:'pair',
    linkScreenId:peer.screenId,electrical:{role:'port',peerId:'pair',terminal:1,voltageV:10000}});
  add(...right.screens);
  add(right.screens[1],right.screens[0]);
  doc.name='总图';
  doc.elements.find(e=>e.id==='deviceLabel-m1').text='泵站电机';
  const {rows}=compareGraphs(left,right);
  assert.equal(rows.filter(r=>r.kind==='跨图端口' && r.action==='added' && r.elementId==='pair').length,2);
  assert(rows.some(r=>r.kind==='画面' && r.screenName==='总图' && r.details[0].includes('名称')));
  assert(rows.some(r=>r.kind==='图元' && r.elementId==='deviceLabel-m1' && r.details.join().includes('泵站电机')));
});

const byCode=(report,code)=>report.issues.filter(i=>i.code===code);
const point={pointId:'voltage',nodes:['source'],type:'analog',unit:'kV'};
const binding={pointId:'voltage',nodeId:'source',property:'value',unit:'kV',states:[],decimals:1};
function ordinary() {
  const scene=createScene(projectId,'overview','运行总览');
  scene.elements.push({...createElement('value',20,20),id:'reading',binding:{...binding}});
  assert.deepEqual(validateScene(scene),[]);
  return {...snapshot(),screens:[row(scene)],directory:null,directoryRowVersion:'0'};
}
function addUndrawnDevice(doc) {
  const d=doc.directory;
  d.stations.push({...d.stations[0],stationId:'station-2',code:'S02',name:'二区站'});
  const other={...structuredClone(catalog.equipment[0]),stationId:'station-2',equipmentId:'t2',code:'T2',name:'2 号主变',
    slots:[{slotId:'U',name:'电压',allowedPointTypes:['analog'],unit:'kV',required:true}]};
  d.equipment.push(other);
  return other;
}

test('preflight merges repeated drawings, checks undrawn equipment at other stations and separates warnings',async()=>{
  const doc=snapshot();
  const other=addUndrawnDevice(doc);
  const report=await auditGraphSnapshot(doc,new Map(),signal);
  assert.equal(report.screenCount,2);
  assert.equal(report.stations.length,2);
  assert.deepEqual(report.stations[0].coverage,{devices:3,deviceCount:3,nodes:3,nodeCount:3,leads:5,leadCount:5});
  assert.deepEqual(report.stations[1].screenIds,[]);
  assert.equal(report.errors,1);
  assert.equal(report.issues[0].code,'requiredSlot');
  assert.equal(report.issues[0].stationId,'station-2');
  assert.equal(report.issues[0].equipmentId,'t2');
  assert.equal(byCode(report,'pending').length,4);
  assert.equal(report.warnings,4);
  other.pointBindings=[{bindingId:'input',slotId:'U',pointId:'voltage'}];
  const missing=await auditGraphSnapshot(doc,new Map(),signal);
  assert.equal(byCode(missing,'unavailablePoint')[0].equipmentId,'t2');
  const invalid=await auditGraphSnapshot(doc,new Map([['voltage',{...point,nodes:[]}]]),signal);
  assert.equal(byCode(invalid,'noSource')[0].stationId,'station-2');
});

test('preflight checks sources and measurement types on ordinary screens without any device directory',async()=>{
  const doc=ordinary(), element=doc.screens[0].scene.elements[0];
  const read=async p=>auditGraphSnapshot(doc,new Map(p?[[p.pointId,p]]:[]),signal);
  assert.equal((await read(point)).errors,0);
  for (const bad of [null,{...point,nodes:['another']}]) {
    const report=await read(bad);
    const source=byCode(report,'source')[0];
    assert.equal(source.screenId,'overview');
    assert.equal(source.elementId,'reading');
    assert.equal(source.severity,'error');
  }
  element.kind='rectangle';
  element.panel={type:'history',minutes:60};
  assert.deepEqual(validateScene(doc.screens[0].scene),[]);
  assert.equal(byCode(await read({...point,type:'single_point'}),'type').length,1);
  assert.equal((await read(point)).errors,0);
  doc.screens[0].scene.elements.push({...createElement('text',125,60),id:'nav',linkScreenId:'missing'});
  assert.equal(byCode(await read(point),'link')[0].elementId,'nav');
});

test('preflight rejects inconsistent terminals and finds orphaned wiring in drawings without models',async()=>{
  const doc=snapshot();
  doc.screens[1].scene=retargetPrimaryLead(doc.screens[1].scene,'lead-m1-in','node-bus-10');
  const report=await auditGraphSnapshot(doc,new Map(),signal);
  assert.equal(report.stations[0].coverage.leads,4);
  assert.equal(byCode(report,'primaryMismatch')[0].screenId,'peer');
  assert.deepEqual(byCode(report,'terminalConflict').map(i=>i.screenId),['main','peer']);
  doc.directory=null;
  doc.directoryRowVersion='0';
  const orphan=await auditGraphSnapshot(doc,new Map(),signal);
  assert(byCode(orphan,'primaryMismatch').some(i=>i.elementId==='node-bus-110'));
  assert(byCode(orphan,'device').some(i=>i.elementId==='device-t1'));
});

test('preflight checks the embedded drawing graph even without station ownership',async()=>{
  const doc=ordinary();
  doc.screens=[row(createScene(projectId,'a','A')),row(createScene(projectId,'b','B'))];
  for (const {scene} of doc.screens)
    scene.elements.push({...createElement('rectangle',20,20),panel:{type:'embed'},linkScreenId:scene.screenId==='a'?'b':'a'});
  const cyclic=await auditGraphSnapshot(doc,new Map(),signal);
  assert.deepEqual(byCode(cyclic,'composition').map(i=>i.screenId),['a','b']);
  doc.screens[1].scene.elements=[];
  assert.equal((await auditGraphSnapshot(doc,new Map(),signal)).errors,0);
});

test('publication evidence must identify the reviewed project, draft and active revision exactly',()=>{
  const doc=snapshot(), proof=graphPublicationIdentity(doc);
  verifyGraphPublication(proof,{...proof,groups:[],schemaVersion:1});
  assert.throws(()=>verifyGraphPublication({},{}));
  for (const key of Object.keys(proof)) {
    assert.throws(()=>verifyGraphPublication(proof,{...proof,[key]:'other'}));
    const invalid={...proof,[key]:undefined};
    assert.throws(()=>verifyGraphPublication(invalid,invalid));
  }
  assert.throws(()=>graphPublicationIdentity(snapshot(old)));
  assert.throws(()=>graphPublicationIdentity({...doc,activeRevisionId:'later'}));
  assert.throws(()=>graphPublicationIdentity({version:{status:'draft'}}));
  const first=graphPublicationIdentity({...doc,activeRevisionId:null,version:{...draft,basedOnRevisionId:null}});
  assert.equal(first.activeRevisionId,'');
  verifyGraphPublication(first,{...first});
});

test('publication requests explicit server evidence for a draft only',async()=>{
  const doc=snapshot(), ready={ready:true,message:''};
  let url;
  const api=graphVersionClient(context,async path=>{url=path;return reply({...doc,publicationCheck:ready});});
  assert.deepEqual((await api.get('draft',signal,true)).publicationCheck,ready);
  const params=new URL(url,'http://example.test').searchParams;
  assert.equal(params.get('revisionId'),'draft');
  assert.equal(params.get('checkPublication'),'true');
  for(const publicationCheck of [undefined,null,{ready:'yes',message:''},{ready:false,message:''},
    {ready:false,message:'  '},{ready:true,message:'失败'},{ready:false},{ready:false,message:'a'.repeat(501)}])
    await assert.rejects(clientFor({...doc,publicationCheck}).get('draft',signal,true));
  await assert.rejects(clientFor({...snapshot(old),publicationCheck:ready}).get('old',signal,true));
});

test('preflight batches duplicate point references and rejects concurrent point and graph revision changes',async()=>{
  const doc=snapshot(), searches=[];
  const device=addUndrawnDevice(doc);
  device.pointBindings=[{bindingId:'input',slotId:'U',pointId:'voltage'}];
  doc.screens.push(ordinary().screens[0]);
  const identity=graphPublicationIdentity(doc);
  const screens={points:async({search})=>{
    searches.push(search);
    return {...identity,points:[point],nextAfterPointId:null};
  }};
  const client={get:async(id,abort,checkPublication)=>{
    assert.equal(id,draft.revisionId);
    assert.equal(abort,signal);
    assert.equal(checkPublication,true);
    return {...structuredClone(doc),publicationCheck:{ready:true,message:''}};
  }};
  const args={snapshot:doc,screens,client,signal};
  const report=await preflightGraph(args);
  assert.equal(report.errors,0);
  assert.equal(report.pointCount,1);
  assert.deepEqual(searches,['voltage']);
  assert.deepEqual(report.proof,identity);
  const failed={...doc,publicationCheck:{ready:false,message:'设备目录校验失败'}};
  const blocked=await preflightGraph({...args,client:clientFor(failed)});
  assert.equal(blocked.errors,1);
  assert.equal(byCode(blocked,'publication')[0].severity,'error');
  assert.match(byCode(blocked,'publication')[0].message,/设备目录校验失败/);
  const latest=structuredClone(doc);
  latest.screens[0].scene.elements[0].x++;
  await assert.rejects(preflightGraph({...args,client:{get:async()=>({...latest,publicationCheck:{ready:true,message:''}})}}),/变化/);
  const revoked=graphVersionClient(context,async()=>reply({message:'访问已变更'},403));
  await assert.rejects(preflightGraph({...args,client:revoked}),{status:403});
  const stale=async()=>({...identity,points:[point],revisionRowVersion:'11',nextAfterPointId:null});
  await assert.rejects(preflightGraph({...args,screens:{points:stale}}),/点目录/);
  await assert.rejects(preflightGraph({...args,signal:AbortSignal.abort()}),{name:'AbortError'});
});
