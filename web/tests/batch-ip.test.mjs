import test from 'node:test';
import assert from 'node:assert/strict';
import {nextIpv4,updateBatchIp} from '../workspaces/engineering/batch-ip.mjs';

test('IPv4 suggestions advance with carry and never wrap or guess IPv6',()=>{
 assert.equal(nextIpv4('172.18.87.100'),'172.18.87.101');
 assert.equal(nextIpv4('172.18.87.255'),'172.18.88.0');
 assert.equal(nextIpv4('255.255.255.254'),'255.255.255.255');
 for(const input of ['255.255.255.255','172.18.87.','172.18.87.999','172.18.087.1','::1',''])assert.equal(nextIpv4(input),'',input);
});
test('suggestions follow edits while manually entered addresses are preserved',()=>{
 const original=[{id:'a',ip:''},{id:'b',ip:''},{id:'c',ip:''}];
 let rows=updateBatchIp(original,'a','172.18.87.100');assert.equal(rows[1].ip,'172.18.87.101');assert.equal(rows[2].ip,'');assert.equal(original[1].ip,'');
 rows=updateBatchIp(rows,'a','172.18.87.110');assert.equal(rows[1].ip,'172.18.87.111');
 rows=updateBatchIp(rows,'b','10.0.0.8');assert.equal(rows[2].ip,'10.0.0.9');
 rows=updateBatchIp(rows,'a','172.18.87.120');assert.equal(rows[1].ip,'10.0.0.8');assert.equal(rows[2].ip,'10.0.0.9');
 rows=updateBatchIp(rows,'b',rows[1].ip,{manual:false});assert.equal(rows[2].ip,'10.0.0.9');
});
test('incomplete input clears only its own suggestion and existing user input remains',()=>{
 let rows=updateBatchIp([{id:'a',ip:''},{id:'b',ip:''}], 'a','192.0.2.1');
 rows=updateBatchIp(rows,'a','192.0.2.');assert.equal(rows[1].ip,'');
 rows=updateBatchIp([{id:'a',ip:''},{id:'b',ip:'10.0.0.5'}], 'a','192.0.2.1');assert.equal(rows[1].ip,'10.0.0.5');
});
test('a sequence of suggestions follows edits to its source and stops at a manual address',()=>{
 let rows=[{id:'a',ip:''},{id:'b',ip:''},{id:'c',ip:''},{id:'d',ip:''}];
 rows=updateBatchIp(rows,'a','172.18.87.100');
 rows=updateBatchIp(rows,'b',rows[1].ip,{manual:false});
 rows=updateBatchIp(rows,'c',rows[2].ip,{manual:false});
 rows=updateBatchIp(rows,'a','172.18.87.110');assert.deepEqual(rows.map(row=>row.ip),['172.18.87.110','172.18.87.111','172.18.87.112','172.18.87.113']);
 rows=updateBatchIp(rows,'c','10.0.0.1');rows=updateBatchIp(rows,'a','172.18.87.120');assert.deepEqual(rows.map(row=>row.ip),['172.18.87.120','172.18.87.121','10.0.0.1','10.0.0.2']);
 rows=updateBatchIp(rows,'a','172.18.87.');assert.deepEqual(rows.map(row=>row.ip),['172.18.87.','','10.0.0.1','10.0.0.2']);
 rows=updateBatchIp(rows,'a','172.18.87.130');assert.equal(rows[1].ip,'172.18.87.131');assert.equal(rows[2].ip,'10.0.0.1');
});
