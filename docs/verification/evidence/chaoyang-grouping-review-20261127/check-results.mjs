import fs from 'node:fs';import assert from 'node:assert/strict';
import {matchAuxiliaryEquipment,auxiliaryMatchSummary,applyAuxiliaryMatches} from '../../web/features/auxiliary/engineering/point-equipment-matching.mjs';
import {validateDirectory} from '../../web/features/equipment/model.mjs';
const base='.build/chaoyang-fix-20261127',read=p=>JSON.parse(fs.readFileSync(p));
const comparisons=[];
for(const profile of ['default','manual-names','reviewed'])for(const business of ['auxiliary','central','forward']){
 const d=read(`${base}/results/${profile}-${business}.json`),ref=read(`${base}/results/${profile}-auxiliary.json`),old=read(`.build/chaoyang-pointtable-20261127/results/${profile==='reviewed'?'default':profile}-${business}.json`);
 assert.equal(d.ready,true);assert.equal(d.points.length,1345);assert.equal(d.directory.equipment.length,business==='forward'?0:402);assert.deepEqual(d.points,ref.points);
 const identity=p=>p.map(({unit,...v})=>v);assert.deepEqual(identity(d.points),identity(old.points));if(profile!=='reviewed')assert.deepEqual(d.points,old.points);
 if(business==='central')assert.deepEqual(d.directory,ref.directory);
 comparisons.push({profile,business,points:d.points.length,equipment:d.directory.equipment.length,sourceIdentityTypeAndIoaPreserved:true});
}
const d=read(`${base}/results/reviewed-auxiliary.json`),before=JSON.stringify(d),r=matchAuxiliaryEquipment(d.directory,d.points,{complete:true}),summary=auxiliaryMatchSummary(r);assert.deepEqual(summary,{ready:310,partial:4,unmatched:88});
const applied=applyAuxiliaryMatches(d.directory,d.points,r,r.candidates.map(c=>c.equipmentId));assert.deepEqual(validateDirectory(applied),[]);assert.equal(JSON.stringify(d),before);
for(const [i,e] of applied.equipment.entries())for(const k of ['equipmentId','stationId','areaId','code','name','pointBindings'])assert.deepEqual(e[k],d.directory.equipment[i][k]);
const assigned=new Set(d.directory.equipment.flatMap(e=>e.pointBindings.map(b=>b.pointId))),unassigned=d.points.filter(p=>!assigned.has(p.id));assert.equal(unassigned.length,81);
const count=xs=>Object.fromEntries([...new Set(xs)].map(x=>[x,xs.filter(y=>y===x).length]));
const result={comparisons,summary,equipment:402,unassigned:81,unitCounts:count(d.points.map(p=>p.unit)),manualTypes:count(r.unmatched.map(c=>c.typeId||'no-card')),partial:r.candidates.filter(c=>c.missing.length>0).map(c=>({name:c.name,missing:c.missing})),testUnitsOnly:true,bindingsPreserved:true};
fs.writeFileSync(base+'/validation.json',JSON.stringify(result,null,2)+'\n');console.log(JSON.stringify(result,null,2));
const src=read('.build/chaoyang-pointtable-20261127/source.json');fs.writeFileSync(base+'/corpus.json',JSON.stringify({records:src.sheets.flatMap(s=>s.rows.slice(1).map(r=>({name:String(r.values[1]),sheet:s.name})))}));
