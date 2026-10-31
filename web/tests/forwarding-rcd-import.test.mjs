import test from 'node:test';
import assert from 'node:assert/strict';
import {webcrypto} from 'node:crypto';
import {createDestination,emptyConfiguration} from '../features/forwarding/model.mjs';
import {importForwardingCsv} from '../features/forwarding/csv-import.mjs';
import {rcdRowCsv} from '../features/forwarding/rcd-import.mjs';
import {createForwardingClient} from '../features/forwarding/client.mjs';
globalThis.crypto ||= webcrypto;

test('RCD 明确选择逻辑点和输出地址后，仅将兼容记录加入编辑区',()=>{
 const destination=createDestination('iec104Server','n1'),point={id:'p1',name:'测点',type:'single_point',sourceStatus:'active',inputs:[{enabled:true,nodeId:'n1',channelId:'c1',typeId:1}]};
 const row={kind:'yx',type:'SinglePoint',polarity:'Positive',timeTag:true,composite:false,duplicateOutput:false};
 const fields={row,point,ioa:'100',confirmed:true,destination};const text=rcdRowCsv(fields);assert.equal(text,'pointId,ioa,typeId\np1,100,30');
 const configuration=emptyConfiguration('project');configuration.destinations.push(destination);
 const result=importForwardingCsv({configuration,destinationId:destination.destinationId,points:[point],text,sourceVersion:'1',revisionVersion:'1'});assert.equal(configuration.mappings.length,0);assert.equal(result.configuration.mappings[0].iec104Address.ioa,100);
 for(const change of [{confirmed:false},{ioa:''},{row:{...row,composite:true}},{row:{...row,duplicateOutput:true}},{row:{...row,kind:'yk'}},{row:{...row,polarity:'Negative'}},{row:{...row,timeTag:false}}])assert.throws(()=>rcdRowCsv({...fields,...change}));
 const analog={id:'p2',type:'analog',inputs:[{enabled:true,typeId:13}]},yc={kind:'yc',type:'FloatValue',factor:1,offset:0,threshold:0,timeTag:true,composite:false,duplicateOutput:false};
 assert.match(rcdRowCsv({...fields,row:yc,point:analog}),/p2,100,36/);
 for(const changed of [{factor:2},{offset:1},{threshold:0.1},{type:'IntValue'},{type:''}])assert.throws(()=>rcdRowCsv({...fields,row:{...yc,...changed},point:analog}));
});
test('RCD 检查响应绑定工程、草稿和版本，异常结果拒绝',async()=>{
 let payload;const context={projectId:'project',revisionId:'draft',csrfToken:'csrf'};
 const base={schemaVersion:1,projectId:'project',revisionId:'draft',revisionRowVersion:'7',rows:[{kind:'yx',outputNumber:1,reference:'ref',description:'name',type:'SinglePoint',polarity:'Positive',timeTag:true,composite:false,duplicateOutput:false}],ignoredCompositeSections:true,compositeClassificationUncertain:false};
 const fetcher=async(url,options)=>{payload={url,options};return {ok:true,status:200,json:async()=>base};};
 const client=createForwardingClient(context,fetcher);assert.equal((await client.inspectRcd('QUJD')).revisionRowVersion,'7');assert.equal(JSON.parse(payload.options.body).revisionId,'draft');assert.equal(payload.options.headers['X-CSRF-Token'],'csrf');
 base.compositeClassificationUncertain=true;await assert.rejects(client.inspectRcd('QUJD'),/无法核验|记录无效/);
});
