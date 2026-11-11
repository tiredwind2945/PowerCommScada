import {test} from 'node:test';
import assert from 'node:assert/strict';
import {getCachedIndex,saveCachedIndex} from '../features/data/index-cache.mjs';
function memory(){const values=new Map();return {getItem:k=>values.get(k)||null,setItem:(k,v)=>values.set(k,v),removeItem:k=>values.delete(k)};}
const stamp='a'.repeat(64), other='b'.repeat(64);
const index={fingerprint:stamp,count:201,cursors:['','p100','p200'],complete:true};
test('only the same actor, query and freshly verified authorization stamp may reuse an index',()=>{
 const store=memory();saveCachedIndex(store,'user','channel-1',index);
 assert.deepEqual(getCachedIndex(store,'user','channel-1',stamp),index);
 assert.equal(getCachedIndex(store,'user','channel-1',other),null);
 assert.equal(getCachedIndex(store,'user','channel-2',stamp),null);
 assert.equal(getCachedIndex(store,'other-user','channel-1',stamp),null);
 assert.equal(getCachedIndex(store,'user','channel-1',stamp),null);
});
test('incomplete, malformed, excessive or unavailable storage fails closed',()=>{
 const store=memory();saveCachedIndex(store,'user','x',{...index,complete:false});assert.equal(getCachedIndex(store,'user','x',stamp),null);
 saveCachedIndex(store,'user','x',{...index,cursors:['','p100']});assert.equal(getCachedIndex(store,'user','x',stamp),null);
 saveCachedIndex(store,'user','x',{...index,cursors:['','p100','p100']});assert.equal(getCachedIndex(store,'user','x',stamp),null);
 assert.equal(getCachedIndex(null,'user','x',stamp),null);
});
