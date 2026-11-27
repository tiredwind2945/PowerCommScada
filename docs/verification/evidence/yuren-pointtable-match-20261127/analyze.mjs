// Run from repository root after import-probe has produced the nine plan JSON files.
import fs from 'node:fs';
import assert from 'node:assert/strict';
import {matchAuxiliaryEquipment,applyAuxiliaryMatches} from '../../../../web/features/auxiliary/engineering/point-equipment-matching.mjs';
import {validateDirectory} from '../../../../web/features/equipment/model.mjs';
const input=process.argv[2];if(!input)throw Error('Pass the isolated probe result directory');
const read=(mode,scheme)=>JSON.parse(fs.readFileSync(`${input}/${mode}-${scheme}.json`));
const count=values=>values.reduce((out,key)=>(out[key]=(out[key]||0)+1,out),{});
const summary={plans:[],matching:[],invariants:[],examples:{}};
for(const mode of ['default','manual-names','manual-units'])for(const scheme of ['auxiliary','central','forward']){
 const p=read(mode,scheme);summary.plans.push({mode,scheme,ready:p.ready,points:p.points.length,equipment:p.directory.equipment?.length||0,issues:p.report.issues.map(x=>({code:x.code,message:x.message})),warnings:p.report.warnings});
}
for(const mode of ['manual-names','manual-units']){
 const p=read(mode,'auxiliary'),before=structuredClone(p),r=matchAuxiliaryEquipment(p.directory,p.points,{complete:true});
 const next=applyAuxiliaryMatches(p.directory,p.points,r,r.candidates.map(c=>c.equipmentId));
 assert.deepEqual(p,before);assert.equal(next.equipment.length,p.directory.equipment.length);
 for(let i=0;i<next.equipment.length;i++){
  const a=p.directory.equipment[i],b=next.equipment[i];assert.equal(a.equipmentId,b.equipmentId);assert.deepEqual(a.pointBindings,b.pointBindings);
  for(const slot of a.slots)assert(b.slots.some(s=>s.slotId===slot.slotId));
 }
 assert.deepEqual(validateDirectory(next),[]);assert.equal(matchAuxiliaryEquipment(next,p.points,{complete:true}).candidates.length,0);
 for(const scheme of ['central','forward'])assert.deepEqual(p.points,read(mode,scheme).points);
 summary.matching.push({mode,candidates:r.candidates.length,unmatched:r.unmatched.length,preserved:r.preserved,types:count(r.candidates.map(c=>c.typeId)),mappedRoles:r.candidates.reduce((n,c)=>n+c.mappings.length,0),partial:r.candidates.filter(c=>c.missing.length).length,reasons:count(r.unmatched.map(c=>c.reason)),analogUnits:count(p.points.filter(x=>x.type==='analog').map(x=>x.unit))});
 summary.invariants.push({mode,unchangedOriginalInput:true,preservedEquipmentIdentity:true,preservedBindingsAndSlots:true,validDirectory:true,idempotent:true,identicalPointProjectionAcrossThreeSchemes:true});
}
const p=read('manual-units','auxiliary');
for(const text of ['双鉴1_','离心风机1_','水浸传感器1_','照明灯1_','门禁1_','水位传感器1_','空调内机1_','SF6监测1_'])summary.examples[text]=p.directory.equipment.filter(e=>e.name.includes(text)).map(e=>({name:e.name,category:e.category,slots:e.slots.map(s=>s.name)}));
summary.examples.numberingGap=p.points.find(x=>x.name==='温湿度传感器8_消防设备房_通信中断');
summary.examples.unassignedSparePoints=p.points.filter(x=>x.name==='备用').length;
console.log(JSON.stringify(summary,null,2));
