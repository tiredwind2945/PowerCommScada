import fs from 'node:fs/promises';
import path from 'node:path';
import assert from 'node:assert/strict';
import { Workbook, SpreadsheetFile } from '@oai/artifact-tool';

const root='/home/epacs/Code/powercommscada';
const out=path.dirname(new URL(import.meta.url).pathname);
const catalog=JSON.parse(await fs.readFile(path.join(root,'contracts/equipment/v1/card-template-catalog.json'),'utf8'));
const profiles=JSON.parse(await fs.readFile(path.join(root,'contracts/equipment/v1/auxiliary-monitoring-profiles.json'),'utf8')).profiles;
const templates=catalog.templates.filter(t=>t.version===2);
const rooms={air:'控制室',fan:'蓄电池室',sensor:'继保室',water:'电缆夹层',smoke:'通信室',manual:'门厅',door:'门厅',infrared:'走廊',light:'控制室',pump:'集水井',level:'集水井',sf6:'GIS室',pd:'主变区',oil:'主变区',ups:'通信室',fireController:'消防值班室',fireDevice:'继保室',fireWater:'消防泵房',intrusion:'围墙防区',access:'主入口',camera:'站区入口',patrol:'设备巡视区',transformer:'主变区',gis:'GIS室',arrester:'避雷器区',breaker:'开关场',dcPower:'直流室',acPower:'交流配电室'};
const shortNames={air:'空调',fan:'排风机',sensor:'温湿度传感器',water:'水浸探测器',smoke:'烟感探测器',manual:'手动报警按钮',door:'门磁',infrared:'红外探测器',light:'照明回路',pump:'排水泵',level:'液位计',sf6:'SF6氧气监测',pd:'局放监测',oil:'油温监测',ups:'UPS电源'};
const headers=['序号','源点编码','点名称','点类型','信息体地址','类型标识','单位','设备编码','设备名称','设备类别','属性编码','站点编码','站点名称','公共地址','建议配置','角色编号','必选角色','有效原值','试显值A','试显值B','楼层建议','房间建议','含义说明'];
const points=[],devices=[],omissions=[];
let yx=1,yc=16385,counter=20001;
function sample(type,id,role,unit){
 if(type==='single_point'){
  const positive=['running','auto','automatic','remote','state','armed','locked','online','recording'];
  return positive.includes(role.id)?[1,0]:[0,1];
 }
 if(type==='counter')return [120,123];
 const values={setpoint:[24,26],roomTemperature:[25.6,34.2],humidity:[54.2,82],load:[35,85],associatedLevel:[0.35,1.8],level:[0.6,2.2],oxygen:[20.9,18],concentration:[320,1200],discharge:[12.6,65],winding:[58,105],outputVoltage:[220,205],inputVoltage:[221,200],batteryVoltage:[216,190],oilTemperature:[46.8,92],hydrogen:[18,180],acetylene:[0.3,6],ironCurrent:[18,160],pressure:[0.55,0.32],density:[35,29],leakageCurrent:[0.45,0.9],resistiveCurrent:[0.08,0.2],voltage:id==='dcPower'?[220,195]:[220,205],current:[2.6,5.2]};
 if(values[role.id])return values[role.id];
 if(role.id==='temperature')return id==='oil'?[46.8,92]:[25.6,34.2];
 if(unit==='MPa')return [0.55,0.32];
 return [1.2,2.4];
}
function addDevice(def,kind,index){
 const id=def.id,room=rooms[id],code=`${kind==='template'?'T':'M'}_${id.toUpperCase()}_${String(index).padStart(2,'0')}`;
 const name=`${room}${shortNames[id]||def.label}${index}号`;
 const config=kind==='template'?`${id}@v2`:def.id;
 const device={code,name,kind,config,module:def.module,room,roles:[]};
 for(const role of def.roles){
  const type=kind==='template'?(role.type==='singlePoint'?'single_point':'analog'):role.types.find(t=>['single_point','analog','counter'].includes(t));
  if(!type){omissions.push({config,role:role.id,label:role.label,reason:'当前IEC104自动运行模型不直接导入枚举/文本；该角色保持未配置，不能用模拟量替代。'});continue;}
  const unit=role.unit??role.units[0],label=role.name||role.label;
  const ioa=type==='single_point'?yx++:type==='counter'?counter++:yc++;
  const typeId=type==='single_point'?1:type==='counter'?15:13;
  const [a,b]=sample(type,id,role,unit),source=`${code}.${role.id}`;
  const meaning=type==='single_point'?`0=${role.off||'未置位'}；1=${role.on||'已置位'}`:type==='counter'?'累计计数；比较值为增加后的读数':`原始工程值，单位${unit||'未配置'}；比较值不自动形成告警`;
  const p={source,device:code,name:`${name}_${label}`,type,ioa,typeId,unit,config,role:role.id,label,required:!!role.required,a,b,active:type==='single_point'?1:null,module:def.module,room,meaning};
  p.row=[0,source,p.name,type,ioa,typeId,unit,code,name,def.module,role.id,'AUXV2_TEST','辅控v2全设备试显站',1,config,role.id,role.required?'必选':'选配',p.active,a,b,1,room,meaning];
  points.push(p);device.roles.push(p);
 }
 devices.push(device);
}
for(const template of templates)for(const index of [1,2])addDevice(template,'template',index);
for(const profile of profiles)addDevice(profile,'monitoring',1);
for(let i=0;i<points.length;i++)points[i].row[0]=i+1;
assert.equal(templates.length,15);assert.equal(profiles.length,14);assert.equal(devices.length,44);
assert.equal(new Set(points.map(p=>p.source)).size,points.length);
assert.equal(new Set(points.map(p=>p.ioa)).size,points.length);
assert.equal(omissions.length,1);assert.equal(omissions[0].role,'result');
for(const t of templates){const roles=points.filter(p=>p.config===`${t.id}@v2`);assert.equal(roles.length,t.roles.length*2);for(const r of t.roles)assert.equal(roles.filter(p=>p.role===r.id).length,2);}
for(const d of devices)assert.ok(d.roles.length<=32);
const singles=points.filter(p=>p.type==='single_point'),measurements=points.filter(p=>p.type!=='single_point');
const csv=v=>v===null?'':/[",\r\n]/.test(String(v))?'"'+String(v).replaceAll('"','""')+'"':String(v);
await fs.writeFile(path.join(out,'辅控v2全设备IEC104试显点表.csv'),'\ufeff'+[headers,...points.map(p=>p.row)].map(row=>row.map(csv).join(',')).join('\r\n')+'\r\n');
await fs.writeFile(path.join(out,'point_data.json'),JSON.stringify({headers,points,devices,omissions},null,2));

const wb=Workbook.create();
const yxSheet=wb.worksheets.add('遥信表'),ycSheet=wb.worksheets.add('遥测表'),guide=wb.worksheets.add('使用与绑定');
for(const [sheet,rows] of [[yxSheet,singles],[ycSheet,measurements]]){
 sheet.showGridLines=false;sheet.tabColor='#24446B';
 sheet.getRange(`A1:W${rows.length+1}`).values=[headers,...rows.map(p=>p.row)];
 sheet.getRange(`A1:W${rows.length+1}`).format.font={name:'Arial',size:10,color:'#172B4D'};
 sheet.getRange(`A1:W${rows.length+1}`).format.rowHeight=25;
 sheet.getRange(`A1:W${rows.length+1}`).format.verticalAlignment='center';
 sheet.getRange('A1:W1').format={fill:'#24446B',font:{name:'Arial',size:10,bold:true,color:'#FFFFFF'},horizontalAlignment:'center',rowHeight:30};
 const widths={A:7,B:34,C:49,D:15,E:14,F:12,G:9,H:24,I:34,J:15,K:20,L:20,M:26,N:12,O:19,P:20,Q:12,R:12,S:12,T:12,U:12,V:20,W:62};
 for(const [col,width] of Object.entries(widths))sheet.getRange(`${col}1:${col}${rows.length+1}`).format.columnWidth=width;
 for(const col of ['A','E','F','N','R','U'])sheet.getRange(`${col}2:${col}${rows.length+1}`).setNumberFormat('0');
 for(const col of ['S','T'])sheet.getRange(`${col}2:${col}${rows.length+1}`).setNumberFormat(sheet===yxSheet?'0':'0.00');
 sheet.tables.add(`A1:W${rows.length+1}`,true,sheet===yxSheet?'DigitalPoints':'MeasuredPoints');
 sheet.freezePanes.freezeRows(1);sheet.freezePanes.freezeColumns(2);
 sheet.getRange(`O2:T${rows.length+1}`).format.fill='#FFF5DA';
}
guide.showGridLines=false;guide.tabColor='#7D8CA0';
const intro=[
 ['辅控 v2 全设备 IEC104 试显点表',''],
 ['生成日期','2026-11-26'],
 ['设备及点数',`${devices.length}台设备，${points.length}点（单点${singles.length}、模拟量${points.filter(p=>p.type==='analog').length}、累计量${points.filter(p=>p.type==='counter').length}）。`],
 ['覆盖范围','15类卡片模板各2台，14类专用监视各1台，包含所有可由当前104输入提供的必选和选配角色。'],
 ['导入入口','工程 → 采集配置 → 添加/编辑IEC104通道 → 上传本文件，自动读取“遥信表”和“遥测表”。'],
 ['通道参数','选择实际登记的采集节点，填写试验装置IP/端口；公共地址1，装置时区Asia/Shanghai。地址由用户填写。'],
 ['地址规则',`TI1单点${singles[0].ioa}–${singles.at(-1).ioa}；TI13模拟量16385–${yc-1}；TI15累计量20001–${counter-1}。`],
 ['CSV备选','同目录CSV为相同点位的单表版本；XLSX与CSV选一种导入，不重复添加。'],
 ['附加工作表','“使用与绑定”不是点表，自动导入时跳过此工作表的提示属于预期。数据页表头均为第1行。'],
 ['试显值A/B','黄色列为示例原始值，由104模拟装置发送。上传点表不会自动产生实时值，也不会自动写入示例值。'],
 ['卡片配置','普通点表导入先按设备编码建立分组；专用卡片需在设备建模中选择模板v2，按下表将角色绑定到已导入的点槽。'],
 ['单点极性','本示例所有单点activeValue=true（原值1有效）；设备正常与故障、开与关含义见各行说明。'],
 ['专用监视','M_设备选择对应专用监视类别并绑定角色；消防末端另配同站消防主机、回路、防火区域，门禁/入侵另配防区。'],
 ['位置显示','楼层/房间列为试验建议，不会自动建立工程区域或地图坐标；如需底图定位，另行配置实际区域与位置。'],
 ['显示条件','保存并生效后，模拟装置须按公共地址、IOA、TI发送当前良好质量值；坏质量/未收到数据应显示待同步。'],
 ['告警与历史','比较值B用于对照显示；阈值、活动告警、SOE和趋势仍需原告警规则/留史策略，不由点表补造。'],
 ['不直接支持的角色','patrol.result（巡视结果原值）仅支持枚举/文本，当前104自动导入不直接支持；保持未配置，不转换成模拟量。'],
 ['已知范围','此文件提供显示输入，不包含遥控/遥调目标，不扩展定时、巡检、通行授权或计划报表功能。'],
 ['来源','项目当前设备卡片模板目录、专用监视角色目录及工程IEC104点表字段规则（2026-11-26）；名称、地址、试显值均为合成测试数据。'],
 ];
guide.getRange(`A2:B${intro.length+1}`).values=intro;
guide.getRange(`A2:H${intro.length+1}`).format.font={name:'Arial',size:10,color:'#172B4D'};
guide.getRange(`A2:A${intro.length+1}`).format.columnWidth=23;
guide.getRange(`B2:B${intro.length+1}`).format.columnWidth=118;
guide.getRange(`A2:B${intro.length+1}`).format.rowHeight=34;
guide.getRange(`B2:B${intro.length+1}`).format.wrapText=true;
guide.getRange('A2:B2').format.font={name:'Arial',size:14,bold:true,color:'#172B4D'};
guide.getRange('A3:A20').format.font.bold=true;
const start=24;
const mapHeaders=['设备编码','设备名称','模板/专用监视','角色编号','角色名称','必选/选配','源点编码','IOA','TI','单位','有效原值','试显值A','试显值B'];
guide.getRange(`A${start}:M${start+points.length}`).values=[mapHeaders,...points.map(p=>[p.device,devices.find(d=>d.code===p.device).name,p.config,p.role,p.label,p.required?'必选':'选配',p.source,p.ioa,p.typeId,p.unit,p.active,p.a,p.b])];
guide.getRange(`A${start}:M${start+points.length}`).format.font={name:'Arial',size:10,color:'#172B4D'};
guide.getRange(`A${start}:M${start+points.length}`).format.rowHeight=25;
guide.getRange(`A${start}:M${start}`).format={fill:'#24446B',font:{name:'Arial',size:10,bold:true,color:'#FFFFFF'},horizontalAlignment:'center',rowHeight:30};
// B must remain wide enough for the instructions above. Mapping rows use that same width.
for(const [col,width] of Object.entries({A:24,C:23,D:22,E:22,F:15,G:35,H:12,I:9,J:10,K:13,L:12,M:12}))guide.getRange(`${col}${start}:${col}${start+points.length}`).format.columnWidth=width;
guide.tables.add(`A${start}:M${start+points.length}`,true,'RoleBindings');
wb.recalculate();
for(const [sheet,range,suffix] of [['遥信表','A1:J10',''],['遥信表','K1:W10','-right'],['遥测表','A1:J10',''],['遥测表','K1:W10','-right'],['使用与绑定','A2:B20',''],['使用与绑定','C24:M34','-roles']]){
 const preview=await wb.render({sheetName:sheet,range,scale:1.4,format:'png'});
 await fs.writeFile(path.join(out,`preview-${sheet}${suffix}.png`),new Uint8Array(await preview.arrayBuffer()));
}
const check=await wb.inspect({kind:'table',range:'遥测表!A1:J4',include:'values,formulas',tableMaxRows:4,tableMaxCols:10,maxChars:1800});
console.log(check.ndjson);
const exported=await SpreadsheetFile.exportXlsx(wb);
await exported.save(path.join(out,'辅控v2全设备IEC104试显点表.xlsx'));
const stats={deviceCount:devices.length,templateTypes:templates.length,monitoringTypes:profiles.length,pointCount:points.length,singlePoints:singles.length,analogPoints:points.filter(p=>p.type==='analog').length,counterPoints:points.filter(p=>p.type==='counter').length,omissions,files:['辅控v2全设备IEC104试显点表.xlsx','辅控v2全设备IEC104试显点表.csv']};
await fs.writeFile(path.join(out,'validation.json'),JSON.stringify(stats,null,2));
console.log(JSON.stringify(stats));
