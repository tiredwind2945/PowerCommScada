import fs from 'node:fs';
import path from 'node:path';
import assert from 'node:assert/strict';
import {createDataClient} from '../../../web/features/data/client.mjs';
import {openTrial,until,writeEvidence,publishedFixture} from './session.mjs';
const root=path.resolve(process.argv[2]),phase=process.argv[3];assert.ok(['before','after'].includes(phase));
const session=await openTrial(root),{manifest,api,fetcher}=session,{projectId,nodeId}=manifest;
const points=JSON.parse(fs.readFileSync(path.join(root,'engineering/point-table.json'))),active=(await api('/api/v1/projects?limit=20')).projects.find(p=>p.projectId===projectId).activeRevisionId;publishedFixture(root,active);
const old=phase==='after'?JSON.parse(fs.readFileSync(path.join(root,'counter-restart-before.json'))):null;
const data=createDataClient({projectId,purpose:'history'},fetcher),range=old?.range||{from:{seconds:'0',nanos:0},through:{seconds:String(Math.floor(Date.now()/1000)-1),nanos:0}};
try{
  const records=[];
  for(const point of points){
    const latest=await until(()=>api('/api/v1/realtime/points/latest?'+new URLSearchParams({projectId,nodeId,pointId:point.pointId})),r=>r.availability==='current'&&r.point.value.value===String(point.value));
    assert.equal(latest.configRevision,active);assert.equal(latest.point.quality.raw.protocol,'iec104-bcr');assert.equal(latest.point.sourceTime===null,point.typeId===15);
    const page=await data.history(point.pointId,'realtime',range,null,undefined,100);assert.equal(page.truncated,false);assert.ok(page.samples.length>0);
    records.push({pointId:point.pointId,samples:page.samples});
  }
  if(old){assert.equal(old.revisionId,active);assert.deepEqual(records,old.records,'Original counter history changed or lost across both process restarts');}
  const result={schemaVersion:1,scenarioProfile:'counter-input',phase,revisionId:active,range,records,originalHistoryPreserved:!!old};writeEvidence(root,'counter-restart-'+phase+'.json',result);
  console.log(JSON.stringify({phase,historyPoints:2,samples:records.reduce((n,p)=>n+p.samples.length,0),originalHistoryPreserved:!!old}));
}finally{await session.logout();}
