import test from 'node:test';
import assert from 'node:assert/strict';
import {createRequire} from 'node:module';
import {pathToFileURL} from 'node:url';
import React from 'react';
import {renderToStaticMarkup} from 'react-dom/server';
import {build} from 'esbuild';
import {createRule} from '../features/alarms/model.mjs';
import {invalidateAuthorityViews} from '../shared/lifecycle/authority-events.mjs';
import {panelKey, projectAlarms, projectHistory, watchPanelData} from '../features/screens/panel-data.mjs';

const time = seconds => ({seconds:String(seconds),nanos:0});
const quality = {validity:'good',freshness:'fresh',test:false,substituted:false,raw:null};
function sample(second, overrides={}) {
  return {nodeId:'node',configRevision:'pub',instanceId:'inst',streamId:'stream',sessionEpoch:'1',sequence:String(second),
    point:{pointId:'power',bindingId:'b1',channelId:'c1',sourceGeneration:'1',quality,
      value:{kind:'float64',value:second},receivedTime:time(second),sourceTime:null,...overrides}};
}
const segment = (...items) => ({count:String(items.length),numeric:true,minimum:items[0],maximum:items.at(-1),representatives:items});
function history(...segments) {
  const count = String(segments.reduce((n,s) => n + Number(s.count),0));
  return {schemaVersion:1,projectId:'p',pointId:'power',from:time(0),through:time(3600),
    complete:true,snapshotConsistency:'repeatableRead',timeBasis:'received',bucketSeconds:60,maximumGapSeconds:120,
    scannedCount:count,buckets:[{from:time(0),through:time(3600),count,missing:!segments.length,segments}]};
}
function alarm(ruleId, severity, overrides={}) {
  const rule = {...createRule('p','pub'),nodeId:'node',bindingId:'b1',channelId:'c1',pointId:'power',ruleId};
  if (severity) Object.assign(rule,{schemaVersion:3,severity,guidance:''});
  return {rule,state:{rowVersion:'1',active:true,acknowledged:false,synchronized:true,indeterminate:false,
    occurrenceId:'occ-' + ruleId,...overrides}};
}
const alarms = (...states) => ({schemaVersion:1,projectId:'p',configRevision:'pub',states});
const trend = {text:'功率趋势',width:420,height:215,panel:{type:'history',minutes:60},
  binding:{property:'value',nodeId:'node',pointId:'power',unit:'kW'}};
const list = {text:'站内告警',width:420,height:215,panel:{type:'alarms',severity:'all',unconfirmed:false,rows:3}};
const doc = (...elements) => ({scene:{projectId:'p',elements},revisionId:'pub',rowVersion:'1'});

test('trends preserve 64-bit extrema and source identity and split on gaps, quality, server breaks and generation changes', () => {
  const a = sample(10,{value:{kind:'uint64',value:'18446744073709551614'}});
  const b = sample(20,{value:{kind:'uint64',value:'18446744073709551615'}});
  const body = history();
  body.retainedFrom = time(5);
  body.buckets = [
    {segments:[segment(a,b)]},
    {segments:[segment(sample(21),{...sample(22),nodeId:'other'},sample(23))]},
    {segments:[]},
    {segments:[segment(sample(30),sample(40,{quality:{...quality,test:true}}),sample(50)),segment(sample(51))]},
    {segments:[segment(sample(52,{sourceGeneration:'2'}),sample(300,{sourceGeneration:'2'}))]}
  ];
  const result = projectHistory(body,'node');
  assert.equal(result.partial,true);
  assert.equal(result.missing,1);
  assert.deepEqual(result.paths.map(run => run.length),[2,1,1,1,1,1,1,1]);
  assert.match(result.paths[0][0].label,/18446744073709551614/);
  assert.equal(result.maximum,'18446744073709551615');
  assert.equal(result.lastValue,'300');
  assert.match(result.rejected[0].quality,/测试/);
  assert.equal(projectHistory(body,'other').lastValue,'22');
  assert.equal(projectHistory(body,'elsewhere').status,'empty');
  assert.equal(projectHistory(history(segment(a,b)),'node').minimum,'18446744073709551614');
  assert.deepEqual(projectHistory(history(segment(a,b)),'node').paths[0].map(p => p.y),[176,16]);
});

test('invalid and nonnumeric history never becomes a good reading or a zero', () => {
  for (const changes of [{freshness:'stale'},{substituted:true},{validity:'bad'},{validity:'suspect'}]) {
    const bad = projectHistory(history(segment(sample(2,{quality:{...quality,...changes}}))),'node');
    assert.equal(bad.status,'empty');
    assert.equal(bad.lastValue,undefined);
    assert.equal(bad.rejected.length,1);
  }
  const discrete = sample(1,{value:{kind:'doublePoint',value:'indeterminate'}});
  assert.match(projectHistory(history({...segment(discrete),numeric:false}),'node').message,/数值/);
  assert.equal(projectHistory({...history(),complete:false},'node').status,'error');
  assert.equal(projectHistory({...history(),retainedFrom:{}},'node').status,'error');
});

test('active alarm rows honor severity, confirmation, row limit and uncertainty without implying all-clear', () => {
  const inactive = alarm('inactive','critical',{active:false,synchronized:false});
  const major = {...alarm('major','major',{shelvingActive:true}),inhibitionStatus:'suppressed'};
  const body = alarms(alarm('legacy'),alarm('confirmed','critical',{acknowledged:true}),major,
    alarm('critical','critical',{indeterminate:true}),inactive);
  const read = props => projectAlarms(body,{...list.panel,...props},'pub');
  const result = read({});
  assert.equal(result.total,4);
  assert.equal(result.uncertain,2);
  assert.deepEqual(result.rows.map(r => r.ruleId),['critical','confirmed','major']);
  assert.deepEqual(result.rows[0].flags,['待核实']);
  assert.deepEqual(result.rows[2].flags,['搁置','抑制']);
  assert.equal(read({unconfirmed:true,severity:'critical'}).total,1);
  assert.equal(read({severity:'unclassified'}).rows[0].level,'未分级');
  assert.equal(read({severity:'warning'}).status,'empty');
  assert.match(projectAlarms(alarms(inactive),list.panel,'pub').message,/待核实/);
  assert.equal(projectAlarms(body,list.panel,'old').status,'error');
  assert.equal(projectAlarms(alarms(major,major),list.panel,'pub').status,'error');
});

const flush = () => new Promise(resolve => setImmediate(resolve));
function observe(t,documents,respond) {
  const calls = [], results = [], scheduled = new Map();
  const timers = {setTimeout(fn,ms) {scheduled.set(fn,ms);return fn;}, clearTimeout(fn) {scheduled.delete(fn);}};
  let expired = 0;
  const stop = watchPanelData(documents,v => results.push(v),() => expired++,{
    timers, now:() => 3600000, fetcher:async (url,options) => {
      calls.push({url,options});
      return respond(url,options);
    }
  });
  t.after(stop);
  return {stop,calls,results,scheduled,expired:() => expired,
    value:element => results.at(-1)?.get(panelKey(documents[0].scene,element)),
    async tick(ms) {
      const run = [...scheduled.keys()].filter(fn => scheduled.get(fn) === ms);
      assert.ok(run.length,'scheduled timer ' + ms);
      for (const fn of run) {scheduled.delete(fn);fn();}
      await flush();
    }};
}

test('nested panels share authenticated reads but retain distinct projections, repeat independently, and drop failed results', async t => {
  const other = {...trend,binding:{...trend.binding,nodeId:'other'}};
  const warning = {...list,panel:{...list.panel,severity:'warning'}};
  let status = 200;
  const observer = observe(t,[doc(trend,list),doc(other,warning,trend)], url => Response.json(
    status !== 200 ? {} : url.includes('/alarms/') ? alarms(alarm('trip','major')) : history(segment(sample(10))),{status}));
  await flush();
  assert.equal(observer.calls.length,2);
  for (const {url,options} of observer.calls) {
    assert.match(url,/projectId=p/);
    assert.equal(options.credentials,'same-origin');
    assert.equal(options.cache,'no-store');
    assert.equal(options.method ?? 'GET','GET');
  }
  const url = observer.calls.find(call => call.url.includes('/history/aggregate')).url;
  for (const parameter of ['pointId=power','fromSeconds=0','throughSeconds=3600','bucketSeconds=60','gapSeconds=120'])
    assert.ok(url.includes(parameter));
  assert.equal(observer.value(trend).lastValue,'10');
  assert.equal(observer.value(other).status,'empty');
  assert.equal(observer.value(list).total,1);
  assert.equal(observer.value(warning).total,0);
  status = 403;
  await observer.tick(5000);
  assert.equal(observer.calls.length,3);
  assert.match(observer.value(list).message,/无权/);
  assert.equal(observer.value(list).rows,undefined);
  status = 413;
  await observer.tick(30000);
  assert.equal(observer.calls.length,4);
  assert.match(observer.value(trend).message,/缩短/);
  assert.equal(observer.value(trend).paths,undefined);
  observer.stop();
  assert.equal(observer.scheduled.size,0);
});

test('mixed revision, unbound and over-budget requests issue no reads', () => {
  const output = [];
  let calls = 0;
  const start = docs => watchPanelData(docs,v => output.push(v),null,{fetcher:() => {calls++;}});
  start([doc(trend),{...doc(list),revisionId:'other'}])();
  start([doc(...Array.from({length:5},(_,i) => ({...trend,binding:{...trend.binding,pointId:'p'+i}})))])();
  start([doc({...trend,binding:null})])();
  assert.equal(calls,0);
  assert.deepEqual(output.map(map => [...map.values()][0].status),['error','error']);
});

test('authority changes cancel all readers, discard late responses, and stop polling', async t => {
  let resume;
  const delayed = new Promise(resolve => {resume=resolve;});
  const observer = observe(t,[doc(trend,list)],url => url.includes('/alarms/') ? Response.json(alarms(alarm('trip','major'))) : delayed);
  await flush();
  assert.equal(observer.value(list).total,1);
  invalidateAuthorityViews();
  assert.ok(observer.calls.find(c => c.url.includes('/history/')).options.signal.aborted);
  resume(Response.json(history(segment(sample(10)))));
  await flush();
  assert.equal(observer.scheduled.size,0);
  assert.equal(observer.value(list).rows,undefined);
  assert.match(observer.value(trend).message,/授权/);
});

test('two workers cap history fan-out, and timers abort unfinished calls', async t => {
  const elements = [15,60,360,1440].map(minutes => ({...trend,panel:{type:'history',minutes}}));
  const observer = observe(t,[doc(...elements)],(_, {signal}) => new Promise((_,reject) => {
    signal.addEventListener('abort',() => reject(new Error('aborted')),{once:true});
  }));
  assert.equal(observer.calls.length,2);
  await observer.tick(23000);
  assert.equal(observer.calls.length,4);
  assert.equal(observer.value(elements[0]).status,'error');
  observer.stop();
  await flush();
  assert.ok(observer.calls.every(c => c.options.signal.aborted));
  assert.equal(observer.results.length,2);
  assert.equal(observer.scheduled.size,0);
});

test('incomplete aggregates fail closed, and login expiration clears all panels once', async t => {
  let expired = false;
  const observer = observe(t,[doc(trend,list)], url => expired ? Response.json({},{status:401})
    : Response.json(url.includes('/alarms/') ? alarms(alarm('trip','major')) : {...history(),complete:false}));
  await flush();
  assert.equal(observer.value(trend).status,'error');
  assert.equal(observer.value(list).total,1);
  expired = true;
  await observer.tick(5000);
  assert.equal(observer.expired(),1);
  assert.equal(observer.value(list).rows,undefined);
  assert.match(observer.value(trend).message,/过期/);
  assert.equal(observer.scheduled.size,0);
});

test('read-only SVG previews, paused panels, trend segments and active alarm states render without a browser', async () => {
  const require = createRequire(import.meta.url);
  const compiled = await build({entryPoints:[new URL('../features/screens/DataPanels.jsx',import.meta.url).pathname],
    bundle:true,write:false,platform:'node',format:'esm',plugins:[{name:'shared-react',setup(builder) {
      builder.onResolve({filter:/^react$/},() => ({path:pathToFileURL(require.resolve('react')).href,external:true}));
    }}]});
  const {DataPanel} = await import('data:text/javascript;base64,' + Buffer.from(compiled.outputFiles[0].contents).toString('base64'));
  const {scene} = doc(trend,list);
  const render = (element,data) => renderToStaticMarkup(React.createElement(DataPanel,{element,scene,data}));
  assert.match(render({...trend,binding:null}),/未绑定历史点位/);
  assert.match(render(trend),/data-panel-state="preview"/);
  assert.match(render(list,null),/data-panel-state="paused"/);
  assert.match(render(trend,new Map()),/data-panel-state="loading"/);
  const values = new Map([
    [panelKey(scene,trend),projectHistory(history(segment(sample(1),sample(2)),segment(sample(4))),'node')],
    [panelKey(scene,list),projectAlarms(alarms(alarm('trip','critical',{lastPoint:sample(3).point})),list.panel,'pub')]
  ]);
  const chart = render(trend,values), rows = render(list,values);
  assert.equal(chart.match(/data-history-segment=/g).length,2);
  assert.equal(chart.match(/<polyline/g).length,1);
  assert.match(chart,/末个有效值 4 kW/);
  assert.match(chart,/UTC\+8/);
  assert.match(rows,/data-alarm-severity="critical"/);
  assert.match(rows,/未确认/);
  assert.match(rows,/node \/ power/);
  assert.match(rows,/良好/);
  assert.doesNotMatch(chart + rows,/<button|<a |<script|NaN|undefined/);
});
