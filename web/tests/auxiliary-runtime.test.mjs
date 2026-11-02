import test from 'node:test';
import assert from 'node:assert/strict';
import {runtimeRows,runtimeCsv,importRuntimeCsv} from '../features/auxiliary/engineering/auxiliary-runtime.mjs';
const records=[{disposition:'input_slot',equipmentId:'e',slotId:'s',channelId:'c',fileId:'f',recordId:'r',sheet:'遥信',row:2}];
const directory={equipment:[{equipmentId:'e',name:'A,"B"',slots:[{slotId:'s',name:'状态',unit:''}]}]};
test('mapping template never infers IOA from row number; CSV preserves quoted names and canonical identities',()=>{
 const rows=runtimeRows(records,directory,[],p=>p+'-id');assert.equal(rows[0].mapping.ioa,null);
 const complete=[{...rows[0],mapping:{...rows[0].mapping,ioa:100,typeId:30}}];
 assert.deepEqual(importRuntimeCsv(runtimeCsv(complete),rows),complete);
 assert.equal(importRuntimeCsv(runtimeCsv(complete),rows)[0].mapping.pointId,'point-id');
});
test('strict mapping rejects missing rows, unknown slots, malformed quotes, duplicate and out-of-range addresses/types',()=>{
 const rows=runtimeRows(records,directory,[],p=>p+'-id'),valid=runtimeCsv([{...rows[0],mapping:{...rows[0].mapping,ioa:100,typeId:30}}]);
 for(const value of [valid.replace('"100"','"16777216"'),valid.replace('"30"','"45"'),valid.replace('"s"','"unknown"'),valid.split('\r\n')[0],valid+valid.split('\r\n')[1],valid.replace('"100"','"100"x')])assert.throws(()=>importRuntimeCsv(value,rows));
 assert.throws(()=>importRuntimeCsv(valid,runtimeRows([...records,{...records[0],slotId:'s2'}],{equipment:[{...directory.equipment[0],slots:[...directory.equipment[0].slots,{slotId:'s2',name:'other'}]}]},[],p=>p+'-id')));
});
test('confirmed mapping identities survive reuse even when clone changes recognition IDs',()=>{
 const rows=runtimeRows(records,directory,[],p=>p+'-id');assert.deepEqual(runtimeRows(records,directory,rows.map(r=>r.mapping)),rows);
 const prior={...rows[0].mapping,equipmentId:'clone-e',slotId:'clone-s'};
 const cloned=runtimeRows([{...records[0],equipmentId:'derived-e',slotId:'derived-s'}],{equipment:[{equipmentId:'clone-e',name:'x',slots:[{slotId:'clone-s',name:'y'}]}]},[prior]);
 assert.equal(cloned[0].mapping.slotId,'clone-s');
});

test('明确表头和字段提供地址与类型候选，歧义、空值和历史映射均不自动推断',async()=>{
 const {suggestRuntimeMappings,runtimeMappingsHaveDuplicateAddresses}=await import('../features/auxiliary/engineering/auxiliary-runtime.mjs');
 const rec={...records[0],cells:['7','113','30','℃']},file={channelId:'c',fileId:'f',sheetName:'遥信',headers:[{index:0,name:'序号'},{index:1,name:'信息体地址'},{index:2,name:'ASDU 类型'},{index:3,name:'单位'}]};
 const sources=[{channelId:'c',files:[{fileId:'f',mapping:{}}]}],rows=runtimeRows([rec],directory,[],p=>p+'-id');
 const suggested=suggestRuntimeMappings(rows,[rec],[file],sources);assert.equal(suggested[0].mapping.ioa,113);assert.equal(suggested[0].mapping.typeId,30);assert.equal(suggested[0].mapping.unit,'℃');
 assert.equal(suggestRuntimeMappings(rows,[rec],[{...file,headers:file.headers.filter(h=>h.index!==1)}],sources)[0].mapping.ioa,null);
 assert.equal(suggestRuntimeMappings(rows,[rec],[{...file,headers:[...file.headers,{index:4,name:'IOA'}]}],sources)[0].mapping.ioa,null);
 assert.equal(suggestRuntimeMappings(rows,[{...rec,cells:['7','','30','']}],[file],sources)[0].mapping.ioa,null);
 const saved=[{...rows[0].mapping,ioa:null,typeId:null,unit:''}];assert.deepEqual(suggestRuntimeMappings(rows,[rec],[file],sources,saved),rows);
 assert.equal(runtimeMappingsHaveDuplicateAddresses([suggested[0],suggested[0]]),true);
});
