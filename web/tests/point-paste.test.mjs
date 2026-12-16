import assert from 'node:assert/strict';
import test from 'node:test';
import {readPointPaste,maxPastedPoints} from '../features/points/point-paste.mjs';
import {controlPasteFields} from '../features/points/acquisition-control-paste.mjs';
import {createLocalPointClient} from '../features/points/local-client.mjs';

test('paste keeps Excel and text order, preserves original line numbers, and removes one header',()=>{
  assert.deepEqual(readPointPaste('\uFEFF点名称\r\n甲\r\n\r\n"乙 ""A"""\n').map(({line,name})=>[line,name]),[[2,'甲'],[4,'乙 "A"']]);
  assert.throws(()=>readPointPaste('甲\t1'),/第 1 行/);
  assert.throws(()=>readPointPaste(Array(maxPastedPoints+1).fill('甲').join('\n')),/最多/);
});
test('control paste cannot infer command number, action or setpoint feedback',()=>{
  assert.throws(()=>controlPasteFields('风机',false),/3 列/);
  assert.throws(()=>controlPasteFields('风机\t0\t合闸',false),/命令点号/);
  assert.equal(controlPasteFields('风机\t24\t合闸',false)[0].ioa,'24');
  assert.throws(()=>controlPasteFields('空调\t24\t\t0\t100\t1\t1',true),/反馈点名/);
});
function fixture(){
  const row=(id,address,sourceOrder)=>({id,address,sourceOrder,sourceSheet:'Sheet1',sourceSheetOrder:1,
    channelId:'ch',type:'single_point',typeId:1,name:id,unit:'',enabled:true});
  const base={generation:'1',sha256:'abc',configuration:{channels:[{id:'ch'}],mappings:[],points:[row('a',10,1),row('b',11,2)]}};
  const stage={current:{original:base.configuration,candidate:base,onChange(){}}};
  const client=createLocalPointClient({pointStage:stage},()=>assert.fail('staging must not contact a server'));
  const points=[{id:'x',name:'X',type:'single_point',unit:'',inputs:[{channelId:'ch',ioa:11,typeId:1,enabled:true}]},
    {id:'y',name:'Y',type:'single_point',unit:'',inputs:[{channelId:'ch',ioa:12,typeId:1,enabled:true}]}];
  return {base,stage,client,points};
}
test('local insert previews without staging, then applies all pasted rows in order',async()=>{
  const {base,stage,client,points}=fixture(),reference={id:'a'};
  const preview=await client.planPaste('1',points,reference);
  assert.equal(stage.current.candidate,base);
  await client.savePaste('', '1',points,reference,undefined,preview);
  assert.deepEqual(stage.current.candidate.configuration.points.sort((a,b)=>a.sourceOrder-b.sourceOrder)
    .map(p=>[p.id,p.address]),[['a',10],['x',11],['y',12],['b',13]]);
});
test('invalid later local insert and stale preview leave prior staged rows untouched',async()=>{
  const {base,stage,client,points}=fixture();
  await assert.rejects(client.planPaste('1',[points[0],{...points[1],inputs:[{...points[1].inputs[0],ioa:99}]}],{id:'a'}));
  assert.equal(stage.current.candidate,base);
  const preview=await client.planPaste('1',points,{id:'a'});
  stage.current.candidate={...base,configuration:{...base.configuration}};
  await assert.rejects(client.savePaste('', '1',points,{id:'a'},undefined,preview),/变化/);
  assert.deepEqual(stage.current.candidate.configuration.points.map(row=>row.id),['a','b']);
});
