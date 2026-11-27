import fs from 'node:fs';
import assert from 'node:assert/strict';
import {matchAuxiliaryEquipment,auxiliaryMatchSummary,applyAuxiliaryMatches} from '../../web/features/auxiliary/engineering/point-equipment-matching.mjs';
import {validateDirectory} from '../../web/features/equipment/model.mjs';
const base='.build/chaoyang-pointtable-20261127',read=p=>JSON.parse(fs.readFileSync(p,'utf8')),src=read(base+'/source.json');
const count=values=>Object.fromEntries([...new Set(values)].map(v=>[v,values.filter(x=>x===v).length]));
const expected=src.sheets.filter(s=>s.name!=='遥控').flatMap(s=>s.rows.slice(1).map(r=>({name:String(r.values[1]).trim(),type:s.name==='遥测'?'analog':'single_point',unit:''})));
const rows=points=>points.map(p=>JSON.stringify({name:p.name,type:p.type,unit:p.unit})).sort();
const comparisons=[];let actual;
for(const profile of ['default','manual-names'])for(const business of ['auxiliary','central','forward']){
 const d=read(`${base}/results/${profile}-${business}.json`);assert.equal(d.ready,true);assert.deepEqual(rows(d.points),rows(expected));
 assert.equal(d.points.length,1345);assert.equal(new Set(d.points.map(p=>p.id)).size,1345);
 assert.equal(d.directory.equipment.length,business==='forward'?0:630);
 if(business==='auxiliary')actual??=d;
 const reference=read(`${base}/results/${profile}-auxiliary.json`);assert.deepEqual(d.points,reference.points);
 if(business==='central')assert.deepEqual(d.directory,reference.directory);
 comparisons.push({profile,business,ready:d.ready,points:d.points.length,devices:d.directory.equipment.length,sourceRowsPreserved:true,sameProfilePointsAcrossBusinesses:true});
}
const before=JSON.stringify(actual),review=matchAuxiliaryEquipment(actual.directory,actual.points,{complete:true}),summary=auxiliaryMatchSummary(review);assert.deepEqual(summary,{ready:0,partial:4,unmatched:626});
const applied=applyAuxiliaryMatches(actual.directory,actual.points,review,review.candidates.map(c=>c.equipmentId));assert.equal(JSON.stringify(actual),before);assert.deepEqual(validateDirectory(applied),[]);
for(const [i,e] of applied.equipment.entries()){const old=actual.directory.equipment[i];for(const k of ['equipmentId','stationId','areaId','code','name','pointBindings'])assert.deepEqual(e[k],old[k]);for(const s of old.slots){const n=e.slots.find(x=>x.slotId===s.slotId);for(const k of ['slotId','unit','allowedPointTypes'])assert.deepEqual(n[k],s[k]);}}
const assigned=new Set(actual.directory.equipment.flatMap(e=>e.pointBindings.map(b=>b.pointId))),unassigned=actual.points.filter(p=>!assigned.has(p.id));
const invalidUnitMapping=['auxiliary','central','forward'].map(b=>{const d=read(`${base}/results/manual-units-${b}.json`);assert.equal(d.ready,false);return {business:b,issues:d.report.issues};});
const evidence={workbookSha256:src.sha256,source:src.sheets.map(s=>({sheet:s.name,rows:s.rows.length-1,headers:s.rows[0].values})),comparisons,pointTypes:count(actual.points.map(p=>p.type)),pointUnits:count(actual.points.map(p=>p.unit)),...summary,equipmentRecords:actual.directory.equipment.length,unassignedPointCount:unassigned.length,unassignedPoints:unassigned.map(p=>({name:p.name,type:p.type})),unassignedGroups:count(unassigned.map(p=>p.name.startsWith('备用')?'备用':'IO状态')),warnings:actual.report.warnings,files:actual.report.files,unmatchedReasons:count(review.unmatched.map(r=>r.reason)),unmatchedTypes:count(review.unmatched.map(r=>r.typeId||'no-card')),partialDetails:review.candidates,sourceAndBindingsPreserved:true,invalidUnitMapping};
fs.writeFileSync(base+'/validation.json',JSON.stringify(evidence,null,2)+'\n');
console.log(JSON.stringify({...evidence,unassignedPoints:undefined,files:undefined,partialDetails:undefined},null,2));
