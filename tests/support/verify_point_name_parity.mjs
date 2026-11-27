import fs from 'node:fs';
import {spawnSync} from 'node:child_process';
import assert from 'node:assert/strict';
import {recognizePointName,pointStructure,ruleVersion} from '../../web/shared/point-recognition/index.mjs';
const [driver,corpusPath]=process.argv.slice(2);
const fixture=JSON.parse(fs.readFileSync(new URL('../fixtures/point-recognition-v1.json',import.meta.url),'utf8'));
const cases=[...fixture.cases,...['空调适配器1#温度','空调控制器1#湿度','S2_IO红外空调适配器2#运行状态','空调与风机状态','温控开关','预留12','','A'.repeat(513),'SF6_220风机控制','1号主变气室相对压力','SF6_110kVGIS室#SF6监测1_SF6浓度','SF6_110kVGIS室#SF6监测1_O2浓度'].map(name=>({name,sheet:'遥信'})),{name:'温度',sheet:'遥测',contextName:'2号主变'},{name:'风机开关',sheet:''}];
cases.push(...['双鉴1_消防泵房北_入侵报警','双鉴1_消防泵房北_防拆报警','双鉴1_消防泵房北_电源状态','双鉴1_消防泵房北_屏蔽','双鉴2_消防泵房北_入侵报警','双鉴1_南门_入侵报警','SF6监测1_开关室_O2浓度报警','SF6密度继电器远传_备1母线SF6表计_通讯异常报警','水位传感器1_1#集水井_水位值','空调与风机_房间_工作状态','未知设备_水位高报警','双鉴37_控制室南门屏蔽'].map(name=>({name,sheet:'遥信'})));
cases.push(...['六氟化硫密度传感器_压力','密度监测仪_温度','密度','SF6监测1_开关室_SF6浓度','SF6密度继电器远传_110kV备1开关SF6表计_温度'].map(name=>({name,sheet:'遥测'})));
if(corpusPath){if(fs.statSync(corpusPath).size>32*1024*1024)throw Error('Corpus exceeds 32 MiB');cases.push(...JSON.parse(fs.readFileSync(corpusPath,'utf8')).records);}
for(let offset=0;offset<cases.length;offset+=2000){
 const batch=cases.slice(offset,offset+2000),run=spawnSync(driver,[],{input:JSON.stringify(batch),encoding:'utf8',maxBuffer:32*1024*1024});
 assert.equal(run.status,0,run.stderr);const actual=JSON.parse(run.stdout);
 const expected=batch.map(row=>{const recognition=recognizePointName(row);return {recognition,structure:pointStructure(recognition,row.contextName)};});
 for(let i=0;i<batch.length;i++)assert.deepEqual(actual[i],JSON.parse(JSON.stringify(expected[i])),JSON.stringify(batch[i]));
}
console.log(JSON.stringify({ruleVersion,compared:cases.length,recognitionAndGroupingParity:true}));
