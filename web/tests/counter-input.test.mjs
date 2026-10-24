import test from 'node:test';
import assert from 'node:assert/strict';
import {catalog,pointCsv} from '../../tests/tools/counter-input/catalog.mjs';
import {validateTrial} from '../../tests/tools/counter-input/session.mjs';
import {catalog as specialized} from '../../tests/tools/specialized-monitoring/catalog.mjs';

test('counter trial is independent, typed, exact and read-only',()=>{
  const fixture=catalog();assert.equal(fixture.readOnly,true);assert.equal(fixture.purpose,'simulation');
  assert.equal(fixture.points.length,2);assert.deepEqual(fixture.points.map(p=>p.typeId),[15,37]);
  assert.deepEqual(fixture.points.map(p=>p.type),['counter','counter']);
  for(const point of fixture.points){assert.equal(point.historyPolicy.inputSource,'realtime');assert.equal(point.historyPolicy.floatDeadband,0);assert.equal(point.historyPolicy.periodicMillis,null);assert.equal(point.historyPolicy.onQualityChange,true);}
  assert.match(pointCsv(fixture.points),/counter/);assert.equal(specialized().points.length,38);
});
test('counter trial refuses control switches, foreign profiles and sources',()=>{
  const fixture={...catalog(),origin:'http://127.0.0.1:18765',channels:[{channelId:'counter-monitoring',module:'monitoring',port:18766}]};
  const config={http:{listenAddress:'127.0.0.1',port:18765},control:{enabled:false,protocolEnabled:false,automaticProtocolEnabled:false,protocolReleaseEnabled:false}};
  assert.equal(validateTrial(fixture,config).hostname,'127.0.0.1');
  for(const flag of Object.keys(config.control))assert.throws(()=>validateTrial(fixture,{...config,control:{...config.control,[flag]:true}}));
  assert.throws(()=>validateTrial({...fixture,scenarioProfile:'specialized-monitoring'},config));
  assert.throws(()=>validateTrial({...fixture,origin:'http://192.0.2.1:18765'},config));
});
