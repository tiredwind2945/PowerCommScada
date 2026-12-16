import test from 'node:test';
import assert from 'node:assert/strict';
import {checkedLocalControlCatalog,listStagedTargets} from '../features/points/local-control-point-stage.mjs';

const target=(targetId,channelId,action,mode)=>({
  targetId,channelId,action,equipmentId:targetId,pointId:targetId,ca:1,ioa:12,editable:true,
  ...(mode?{downstreamMode:mode}:{}),
  ...(action==='setpoint'?{unit:'V',minimum:'1',maximum:'5',step:'1',feedbackPointId:'feedback',tolerance:'0.1'}:{})
});
const catalog={schemaVersion:1,available:true,stale:false,editable:true,acquisitionGeneration:'1',
  acquisitionSha256:'0'.repeat(64),catalogSha256:'e'.repeat(64),
  targets:[target('open','main','open'),target('setpoint','main','setpoint'),target('other','another','close')]};

test('legacy mixed per-point modes are unchanged without an explicit channel mode operation',()=>{
  const data={...catalog,targets:[catalog.targets[0],{...catalog.targets[1],downstreamMode:'direct'},catalog.targets[2]]};
  assert.deepEqual(listStagedTargets(checkedLocalControlCatalog(data)),data.targets);
});

test('same channel setting projects both types and leaves other channels alone',()=>{
  const rows=listStagedTargets(checkedLocalControlCatalog(catalog),[{action:'channelMode',
    channelMode:{channelId:'main',mode:'direct'}}]);
  assert.deepEqual(rows.map(row=>row.downstreamMode),['direct','direct',undefined]);
  assert.deepEqual(catalog.targets.map(row=>row.downstreamMode),[undefined,undefined,undefined]);
  assert.equal(rows[0].ioa,catalog.targets[0].ioa);
});

test('catalog rejects invalid inherited and effective modes',()=>{
  assert.throws(()=>checkedLocalControlCatalog({...catalog,channelModes:{main:'unknown'}}));
  assert.throws(()=>checkedLocalControlCatalog({...catalog,channelModes:{main:'direct'}}));
  assert.throws(()=>checkedLocalControlCatalog({...catalog,targets:[target('open','main','open','unknown')]}));
  assert.deepEqual(checkedLocalControlCatalog({...catalog,channelModes:{main:'selectBeforeExecute'}}).channelModes,{main:'selectBeforeExecute'});
});
