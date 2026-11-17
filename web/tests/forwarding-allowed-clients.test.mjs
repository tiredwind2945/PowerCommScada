import test from 'node:test';
import assert from 'node:assert/strict';
import {validAllowedClientAddresses,validateConfiguration,emptyConfiguration,createDestination} from '../features/forwarding/model.mjs';
test('IP lists require distinct, specific valid addresses',()=>{
  assert.equal(validAllowedClientAddresses(['192.0.2.1','2001:db8::1']),true);
  for(const invalid of [[],[''],['0.0.0.0'],['::'],['224.0.0.1'],['ff02::1'],['127.0.0.1','127.0.0.1'],['example.com']]) assert.equal(validAllowedClientAddresses(invalid),false);
});
test('legacy targets remain valid and an explicit empty list is rejected',()=>{
  const c=emptyConfiguration('project');const d=createDestination('iec104Server','node');c.destinations.push(d);
  assert.deepEqual(validateConfiguration(c),[]);
  d.iec104Server.allowedClientAddresses=[];assert.ok(validateConfiguration(c).length);
  d.iec104Server.allowedClientAddresses=['192.0.2.1'];assert.deepEqual(validateConfiguration(c),[]);
});
