import test from 'node:test';
import assert from 'node:assert/strict';
import {fitsForwardControlPoints} from '../features/forwarding/control-capacity.mjs';
import {checkedLocalControlCatalog} from '../features/points/local-control-point-stage.mjs';

test('the open/close pair consumes one address, not two points',()=>{
  const targets=Array.from({length:2048},(_,i)=>['open','close'].map(action=>({
    targetId:`t-${i}-${action}`,channelId:'channel',pointId:`point-${i}`,equipmentId:`device-${i}`,
    action,ca:1,ioa:i+1,editable:true,
  }))).flat();
  const catalog={schemaVersion:1,available:true,stale:false,editable:true,catalogSha256:'a'.repeat(64),
    acquisitionGeneration:'1',acquisitionSha256:'b'.repeat(64),targets};
  assert.equal(checkedLocalControlCatalog(catalog).targets.length,4096);
  const replacement=[...targets.slice(1),{...targets[0],ioa:2049}];
  assert.equal(fitsForwardControlPoints(replacement),false);
  assert.throws(()=>checkedLocalControlCatalog({...catalog,targets:replacement}));
});
