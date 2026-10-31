import test from 'node:test';
import assert from 'node:assert/strict';
import {webcrypto} from 'node:crypto';
import {createDestination, emptyConfiguration} from '../features/forwarding/model.mjs';
import {importForwardingCsv} from '../features/forwarding/csv-import.mjs';
globalThis.crypto ||= webcrypto;
function fixture(protocol='iec104Server'){
  const destination=createDestination(protocol,'node-1');
  const configuration=emptyConfiguration('project-1');configuration.destinations.push(destination);
  const points=[{id:'point-1',name:'名称可变',type:'single_point',sourceStatus:'active',inputs:[{enabled:true,nodeId:'node-1',channelId:'c1',typeId:1}]},{id:'point-2',name:'另一点',type:'analog',sourceStatus:'active',inputs:[{enabled:true,nodeId:'node-1',channelId:'c1',typeId:13}]}];
  return {configuration,destinationId:destination.destinationId,points,sourceVersion:'7',revisionVersion:'7'};
}
test('导入按稳定 ID 和已读取版本匹配，结果留在独立本地副本',()=>{const f=fixture(),before=JSON.stringify(f.configuration);const result=importForwardingCsv({...f,text:'pointId,ioa,typeId\r\npoint-1,10,30\r\npoint-2,11,36\r\n'});assert.equal(result.count,2);assert.equal(result.configuration.mappings[1].sourcePointId,'point-2');assert.equal(result.configuration.mappings[1].iec104Address.ioa,11);assert.equal(JSON.stringify(f.configuration),before);});
test('任一未读点、其他节点、重号或类型不符均整体拒绝',()=>{for(const text of ['pointId,ioa,typeId\npoint-1,10,30\nmissing,11,36','pointId,ioa,typeId\npoint-1,10,30\npoint-2,10,36','pointId,ioa,typeId\npoint-1,10,30\npoint-2,11,30','pointId,ioa,typeId\npoint-1,10,30\npoint-1,11,30']){const f=fixture(),before=JSON.stringify(f.configuration);assert.throws(()=>importForwardingCsv({...f,text}));assert.equal(JSON.stringify(f.configuration),before);}const f=fixture();f.points[1].inputs[0].nodeId='other';assert.throws(()=>importForwardingCsv({...f,text:'pointId,ioa,typeId\npoint-1,10,30\npoint-2,11,36'}),/所选节点/);});
test('版本错误、格式歧义和既有映射冲突拒绝',()=>{const f=fixture();assert.throws(()=>importForwardingCsv({...f,sourceVersion:'6',text:'pointId,ioa,typeId\npoint-1,1,30'}),/版本/);for(const text of ['pointId,ioa,typeId\n"point-1",1,30','pointId,ioa,typeId\npoint-1,01,30','pointId,ioa,typeId\npoint-1,1,30\n\n'])assert.throws(()=>importForwardingCsv({...f,text}));const once=importForwardingCsv({...f,text:'pointId,ioa,typeId\npoint-1,1,30'}).configuration;assert.throws(()=>importForwardingCsv({...f,configuration:once,text:'pointId,ioa,typeId\npoint-1,2,30'}),/已映射/);assert.throws(()=>importForwardingCsv({...f,configuration:once,text:'pointId,ioa,typeId\npoint-2,1,36'}),/重复/);});
test('UDP 明确输出键，重复键或不支持的协议拒绝',()=>{const f=fixture('udpSender');const result=importForwardingCsv({...f,text:'pointId,key\npoint-1,south.temperature'});assert.equal(result.configuration.mappings[0].udpAddress.key,'south.temperature');assert.throws(()=>importForwardingCsv({...f,text:'pointId,key\npoint-1,same\npoint-2,same'}),/重复/);const modbus=fixture('modbusTcpServer');assert.throws(()=>importForwardingCsv({...modbus,text:'pointId,key\npoint-1,a'}),/仅支持/);});
