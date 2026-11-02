import fs from 'node:fs';
import {recognizePointSet,limits,ruleVersion} from '../../web/shared/point-recognition/index.mjs';
const [input,output]=process.argv.slice(2);
if(!input||!output)throw Error('Usage: node tests/support/point_recognition_report.mjs corpus.json report.json');
if(fs.statSync(input).size>32*1024*1024)throw Error('Corpus exceeds 32 MiB');
const corpus=JSON.parse(fs.readFileSync(input,'utf8'));
if(!Array.isArray(corpus.records)||corpus.records.length>100000)throw Error('Corpus exceeds 100000 names');
const golden=JSON.parse(fs.readFileSync(new URL('../fixtures/point-recognition-v1.json',import.meta.url),'utf8'));
for(const source of golden.sources)if(!corpus.files.some(file=>file.file===source.file&&file.sha256===source.sha256))throw Error('Source fixture changed or missing; review expectations: '+source.file);
const sourceKey=row=>JSON.stringify([row.fileId,row.sheet,row.row]),actual=new Map(corpus.records.map(row=>[sourceKey(row),row]));
for(const expected of golden.cases){const row=actual.get(sourceKey(expected));if(!row||row.name!==expected.name||row.contextName!==expected.contextName)throw Error('Source row changed: '+sourceKey(expected));}
const begin=performance.now(),rows=[],stations={},totals={};
for(let offset=0;offset<corpus.records.length;offset+=limits.reportRows){
 const records=corpus.records.slice(offset,offset+limits.reportRows),batch=recognizePointSet(records);
 for(const [key,value] of Object.entries(batch.counts))totals[key]=(totals[key]||0)+value;
 for(const row of batch.rows){const station=records[row.index].station;stations[station]??={total:0,counts:{}};stations[station].total++;stations[station].counts[row.recognition.status]=(stations[station].counts[row.recognition.status]||0)+1;rows.push({...row,index:offset+row.index,station});}
}
const report={schemaVersion:1,ruleVersion,files:corpus.files,total:rows.length,counts:totals,stations,elapsedMs:Number((performance.now()-begin).toFixed(2)),bindingEligible:false,rows};
const bySource=new Map(rows.map(row=>[sourceKey(row.source),row.recognition]));
for(const row of golden.cases){const result=bySource.get(sourceKey(row));if(result.status!==row.expected.status||(result.device.id??null)!==row.expected.device||(result.signal.id??null)!==row.expected.signal)throw Error('Reviewed expectation failed: '+row.name);}
report.reviewedCasesPassed=golden.cases.length;
fs.writeFileSync(output,JSON.stringify(report,null,2)+'\n');
console.log(JSON.stringify({ruleVersion,total:report.total,counts:totals,stations,reviewedCasesPassed:report.reviewedCasesPassed,elapsedMs:report.elapsedMs}));
