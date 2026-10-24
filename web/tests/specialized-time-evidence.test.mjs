import test from 'node:test';
import assert from 'node:assert/strict';
import reference from '../../config/examples/specialized-monitoring/reference.json' with {type:'json'};
import {assertIndependentTimes,SOURCE_TIME_EVIDENCE} from '../../tests/tools/specialized-monitoring/time-evidence.mjs';

const simulation = reference;
function point(typeId = 30) {
  return {pointId:'isolated-time-evidence',value:{kind:typeId === 30 ? 'singlePoint' : 'float64',value:typeId === 30 ? false : 220.5},
    sourceTime:{seconds:'1792717198',nanos:123000000,precision:'millisecond',trust:'trusted'},
    receivedTime:{seconds:'1792717200',nanos:123000000}};
}

test('TI30 and TI36 preserve distinct trusted CP56 source and receive timestamps with the frozen two-second offset', () => {
  assert.equal(simulation.sourceTimeOffsetMillis,2000);
  assert.deepEqual(SOURCE_TIME_EVIDENCE,{sourceTimeOffsetMillis:2000,minimumDifferenceMillis:1500,maximumDifferenceMillis:15000});
  for(const typeId of [30,36])assert.equal(assertIndependentTimes(point(typeId),typeId,simulation),2000);
});

test('copied receive timestamps are rejected even when source precision and trust labels are preserved', () => {
  for(const copy of [p=>p.sourceTime={...p.receivedTime},p=>Object.assign(p.sourceTime,p.receivedTime)]){
    const p=point();copy(p);assert.throws(()=>assertIndependentTimes(p,30,simulation));
  }
  const p=point();p.receivedTime={seconds:p.sourceTime.seconds,nanos:p.sourceTime.nanos};
  assert.throws(()=>assertIndependentTimes(p,30,simulation),/at least 1500 ms/);
});

test('missing timestamps, inverted order and an absent or changed simulator offset cannot qualify as independent evidence', () => {
  for(const key of ['sourceTime','receivedTime']){
    const p=point();delete p[key];assert.throws(()=>assertIndependentTimes(p,30,simulation),/required/);
  }
  const p=point();p.sourceTime.seconds='1792717201';
  assert.throws(()=>assertIndependentTimes(p,30,simulation),/at least 1500 ms/);
  for(const config of [undefined,{}, {...simulation,sourceTimeOffsetMillis:0},{...simulation,sourceTimeOffsetMillis:2001}])
    assert.throws(()=>assertIndependentTimes(point(),30,config),/frozen 2000 ms/);
});

test('CP56 source precision, trust and millisecond alignment are checked separately from the time difference', () => {
  for(const precision of ['unknown','second','microsecond','nanosecond']){
    const p=point();p.sourceTime.precision=precision;assert.throws(()=>assertIndependentTimes(p,30,simulation),/millisecond precision/);
  }
  for(const trust of ['untrusted','unknown',undefined]){
    const p=point();p.sourceTime.trust=trust;assert.throws(()=>assertIndependentTimes(p,30,simulation),/must remain trusted/);
  }
  const p=point();p.sourceTime.nanos+=1;
  assert.throws(()=>assertIndependentTimes(p,30,simulation),/sub-millisecond/);
});

test('the isolated queue allowance has inclusive limits and rejects excessive lag without rounding nanoseconds', () => {
  const earliest=point();earliest.sourceTime.nanos=623000000;
  assert.equal(assertIndependentTimes(earliest,30,simulation),1500);
  const latest=point();latest.sourceTime.seconds='1792717185';
  assert.equal(assertIndependentTimes(latest,30,simulation),15000);
  const tooEarly=point();tooEarly.sourceTime.nanos=624000000;
  assert.throws(()=>assertIndependentTimes(tooEarly,30,simulation),/at least 1500 ms/);
  const tooLate=point();tooLate.sourceTime.seconds='1792717185';tooLate.receivedTime.nanos+=1;
  assert.throws(()=>assertIndependentTimes(tooLate,30,simulation),/15000 ms/);
});

test('invalid integer timestamps and protocol/value mismatches cannot enter accepted time evidence', () => {
  for(const key of ['sourceTime','receivedTime'])for(const invalid of [{seconds:1792717198},{seconds:'01792717198'},
      {seconds:'9223372036854775808'},{nanos:-1},{nanos:1000000000},{nanos:0.5}]){
    const p=point();Object.assign(p[key],invalid);assert.throws(()=>assertIndependentTimes(p,30,simulation));
  }
  assert.throws(()=>assertIndependentTimes(point(),1,simulation),/TI30\/TI36/);
  assert.throws(()=>assertIndependentTimes(point(36),30,simulation),/value kind/);
  assert.throws(()=>assertIndependentTimes(point(30),36,simulation),/value kind/);
});
