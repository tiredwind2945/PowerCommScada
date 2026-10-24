import fs from 'node:fs';
import path from 'node:path';
import assert from 'node:assert/strict';
import {createDataClient} from '../../../web/features/data/client.mjs';
import {createControlClient} from '../../../web/features/control/client.mjs';
import {createEquipmentClient} from '../../../web/features/equipment/client.mjs';
import {equipmentTrendChoices,loadEquipmentTrends,plotEquipmentTrend} from '../../../web/features/auxiliary/equipment-trends.mjs';
import {openTrial,until,writeEvidence,publishedFixture} from './session.mjs';
const root=path.resolve(process.argv[2]),session=await openTrial(root),{manifest,api,fetcher,csrfToken}=session,{projectId,nodeId}=manifest;
const points=JSON.parse(fs.readFileSync(path.join(root,'engineering/point-table.json'))),saved=JSON.parse(fs.readFileSync(path.join(root,'provisioned.json'))),revisionId=saved.revisionId;publishedFixture(root,revisionId);
const start=String(Math.floor(Date.now()/1000)-1),data=createDataClient({projectId,purpose:'history'},fetcher),evidence={schemaVersion:1,scenarioProfile:'counter-input',readOnly:true,revisionId,checks:[]};
const latest=point=>api('/api/v1/realtime/points/latest?'+new URLSearchParams({projectId,nodeId,pointId:point.pointId}));
const scenario=(overrides={},qualityOverrides={})=>writeEvidence(root,'scenario.json',{mode:'normal',overrides,qualityOverrides});
const range=()=>({from:{seconds:start,nanos:0},through:{seconds:String(Math.floor(Date.now()/1000)+2),nanos:0}});
async function expect(point,value,bits){
  const result=await until(()=>latest(point),r=>r.availability==='current'&&r.point.value.value===String(value)&&r.point.quality.raw?.bits===String(bits));
  assert.equal(result.point.value.kind,'int64');assert.equal(result.point.bindingId,point.iec104Inputs[0].bindingId);assert.equal(result.point.channelId,point.channelId);
  assert.deepEqual(result.point.quality,{validity:bits&128?'bad':'good',freshness:'fresh',test:false,substituted:false,raw:{protocol:'iec104-bcr',bits:String(bits)}});
  if(point.typeId===15)assert.equal(result.point.sourceTime,null);
  else{assert.equal(result.point.sourceTime.precision,'millisecond');assert.equal(result.point.sourceTime.trust,'trusted');const ms=time=>BigInt(time.seconds)*1000n+BigInt(time.nanos)/1000000n;const offset=ms(result.point.receivedTime)-ms(result.point.sourceTime);assert.ok(offset>=1500n&&offset<15000n);}
  return result;
}
try{
  await assert.rejects(()=>createControlClient({projectId,csrfToken},fetcher).published(),{status:404});
  const directory=(await createEquipmentClient({projectId,csrfToken},fetcher).published()).directory;
  scenario();evidence.baseline=await Promise.all(points.map(p=>expect(p,p.value,0)));
  const alternate=Object.fromEntries(points.map(p=>[p.sourcePointId,p.alternateValue]));scenario(alternate);evidence.alternate=await Promise.all(points.map(p=>expect(p,p.alternateValue,0)));
  evidence.quality=[];
  for(const bits of [31,63,127,255]){scenario(alternate,Object.fromEntries(points.map(p=>[p.sourcePointId,bits])));evidence.quality.push({bits,states:await Promise.all(points.map(p=>expect(p,p.alternateValue,bits)))});}
  scenario();await Promise.all(points.map(p=>expect(p,p.value,0)));
  const records=await until(()=>data.points({projectId,limit:32}),result=>result.points.length===2&&result.points.every(p=>p.valueKind==='counter'&&p.canReadHistory&&p.historySources.includes('realtime')));
  evidence.history=[];
  for(const point of points){
    const rows=await until(()=>data.history(point.pointId,'realtime',range()),result=>[0,31,63,127,255].every(bits=>result.samples.some(s=>s.point.quality.raw?.bits===String(bits))));
    for(const sample of rows.samples){assert.equal(sample.point.value.kind,'int64');assert.equal(sample.point.quality.raw.protocol,'iec104-bcr');assert.equal(sample.configRevision,revisionId);}
    assert.ok(rows.samples.some(s=>s.point.value.value===String(point.alternateValue)));evidence.history.push(rows);
    const device=directory.equipment.find(e=>e.code===point.channelId+':'+point.equipmentCode),choice=equipmentTrendChoices(device).find(c=>c.role.id===point.role);assert.ok(choice);
    const window=range(),result=await loadEquipmentTrends(data,{projectId,revisionId,choices:[choice],range:window});
    const plot=plotEquipmentTrend(result.series[0].samples,choice,revisionId,result.metadata[0],window);assert.ok(plot.points.length>0);assert.ok(plot.omissions.some(item=>item.reason==='品质异常，仅保留原值'));
    evidence.checks.push({role:point.role,historySamples:rows.samples.length,choiceConfigured:true});
  }
  assert.equal(fs.readdirSync(path.join(root,'forward')).some(name=>/simulation|protocol.*control/.test(name)),false);
  assert.ok(!fs.readFileSync(path.join(root,'simulator.log'),'utf8').includes('UNEXPECTED_CONTROL'));evidence.controlFrames=0;
  writeEvidence(root,'counter-acceptance.json',evidence);console.log('Counter TI15/TI37 values, BCR transitions, history, professional role bindings and zero control passed.');
}finally{scenario();await session.logout();}
