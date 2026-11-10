import test from 'node:test';
import assert from 'node:assert/strict';
import {pointForwardingMappings} from '../features/data/point-forwarding.mjs';

const config = {
  destinations: [
    {destinationId:'a', name:'上级一', enabled:true, protocol:'iec104Server', iec104Server:{listenAddress:'127.0.0.1',port:2404}},
    {destinationId:'b', name:'上级二', enabled:false, protocol:'udpSender', udpSender:{remoteAddress:'127.0.0.2',remotePort:9000}}
  ],
  mappings: [
    {mappingId:'one', sourcePointId:'p', destinationId:'a', enabled:true, iec104Address:{ioa:22,typeId:1}},
    {mappingId:'two', sourcePointId:'p', destinationId:'b', enabled:true, udpAddress:{key:'X',monitorIndex:0}},
    {mappingId:'other', sourcePointId:'other', destinationId:'a', enabled:true, iec104Address:{ioa:23,typeId:1}}
  ],
  iec104Ranges:[{rangeId:'r',destinationId:'a',sourceChannelId:'c',sourceTypeId:1,firstInputIoa:10,lastInputIoa:20,firstOutputIoa:100,outputTypeId:30,enabled:true}]
};

test('仅展示该点的逐点和区间映射，保持配置状态及协议地址', () => {
  const rows=pointForwardingMappings(config,'p',[{bindingId:'i',channelId:'c',typeId:1,ioa:12,enabled:true}]);
  assert.deepEqual(rows.map(row=>[row.name,row.endpoint,row.address,row.status]),[
    ['上级一','127.0.0.1:2404','IOA 22 · 类型 1','映射已启用'],
    ['上级二','127.0.0.2:9000','输出键 X · 索引 0','目标已停用'],
    ['上级一','127.0.0.1:2404','IOA 102 · 类型 30','映射已启用']
  ]);
  assert.equal(pointForwardingMappings(config,'unmapped',[]).length,0);
  assert.equal(pointForwardingMappings(config,'p',[{bindingId:'i',channelId:'c',typeId:1,ioa:21,enabled:true}]).length,2);
  assert.equal(pointForwardingMappings(config,'p',[{bindingId:'i',channelId:'c',typeId:1,ioa:12,enabled:false}])[2].status,'来源已停用');
});
