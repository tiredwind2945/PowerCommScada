import {test} from 'node:test';
import assert from 'node:assert/strict';
import {logTimeFields,logTimeBounds} from '../features/identity/log-time.mjs';
import {auditQuery} from '../features/identity/model.mjs';

test('shared relative presets use the same Beijing-day window for audit and events',()=>{
  const now=Date.parse('2026-12-17T00:00:01Z');
  for(const preset of ['1','24','168','all']){
    const selection={preset};
    const audit=auditQuery(logTimeFields(selection,now)),events=logTimeBounds(selection,now);
    assert.equal(audit.fromUtc??null,events.from===null?null:new Date(events.from).toISOString());
    assert.equal(audit.untilUtc??null,events.until===null?null:new Date(events.until).toISOString());
  }
});
test('custom timestamps are Beijing time and exclusive end must be after start',()=>{
  const selection={preset:'custom',from:'2026-12-17T08:00',until:'2026-12-17T08:30'};
  assert.deepEqual(logTimeBounds(selection),{from:Date.parse('2026-12-17T00:00:00Z'),until:Date.parse('2026-12-17T00:30:00Z')});
  assert.throws(()=>logTimeBounds({...selection,until:selection.from}),/开始时间/);
  assert.throws(()=>logTimeBounds({...selection,from:'2026-02-30T08:00'}),/日期/);
});
