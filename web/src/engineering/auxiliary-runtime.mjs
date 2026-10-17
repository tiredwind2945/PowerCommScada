// Addresses are supplied explicitly. Manufacturer row numbers never become IOAs.
export function runtimeRows(records,directory,previous=[],makeId=prefix=>prefix+'-'+crypto.randomUUID()){
 const slots=new Map(directory.equipment.flatMap(e=>e.slots.map(s=>[s.slotId,{equipment:e,slot:s}]))),old=new Map(previous.map(m=>[m.slotId,m]));
 return records.filter(r=>r.disposition==='input_slot').map(r=>{
  const prior=old.get(r.slotId)||previous.find(m=>m.fileId===r.fileId&&m.sourceSheet===r.sheet&&m.sourceRow===r.row&&m.channelId===r.channelId),actual=slots.get(prior?.slotId||r.slotId);if(!actual||actual.equipment.equipmentId!==(prior?.equipmentId||r.equipmentId))throw Error('设备结构与资料记录不一致，请先重新核对结构。');
  return {name:actual.equipment.name+' / '+actual.slot.name,mapping:prior?{...prior}:{equipmentId:r.equipmentId,slotId:r.slotId,pointId:makeId('point'),inputBindingId:makeId('input'),equipmentBindingId:makeId('binding'),channelId:r.channelId,fileId:r.fileId,sourceKey:r.recordId,sourceSheet:r.sheet,sourceRow:r.row,ioa:null,typeId:null,unit:actual.slot.unit||''}};
 });
}
const header=['测点编码','测点名称','信息体地址','ASDU类型','单位'];
const quote=value=>'"'+String(value??'').replaceAll('"','""')+'"';
export function runtimeCsv(rows){return '\uFEFF'+[header,...rows.map(r=>[r.mapping.slotId,r.name,r.mapping.ioa,r.mapping.typeId,r.mapping.unit])].map(r=>r.map(quote).join(',')).join('\r\n')+'\r\n';}
function parseCsv(text){
 if(typeof text!=='string'||new TextEncoder().encode(text).length>2*1024*1024)throw Error('地址映射文件须为 UTF-8 CSV，且不超过 2 MiB。');
 const lines=[],row=[];let cell='',quoted=false,closed=false;text=text.replace(/^\uFEFF/,'');
 for(let i=0;i<=text.length;i++){
  const c=text[i];if(quoted){if(c==='"'){if(text[i+1]==='"'){cell+='"';i++;}else{quoted=false;closed=true;}}else if(c===undefined)throw Error('CSV 引号未闭合。');else cell+=c;continue;}
  if(c==='"'&&!cell&&!closed){quoted=true;continue;}
  if(c===','||c==='\n'||c==='\r'||c===undefined){row.push(cell);cell='';closed=false;if(row.length>5)throw Error('CSV 必须保留模板中的 5 列。');if(c!==','){if(row.some(Boolean))lines.push([...row]);row.length=0;if(c==='\r'&&text[i+1]==='\n')i++;if(lines.length>2001)throw Error('地址映射最多 2000 行。');}continue;}
  if(closed)throw Error('CSV 引号后存在多余字符。');cell+=c;if(cell.length>1024)throw Error('CSV 单元格过长。');
 }return lines;
}
export function importRuntimeCsv(text,rows){
 const [labels,...values]=parseCsv(text);if(!labels||labels.join('|')!==header.join('|'))throw Error('CSV 表头与地址映射模板不一致。');
 const bySlot=new Map(rows.map(r=>[r.mapping.slotId,r])),seen=new Set(),addresses=new Set();
 const mapped=values.map((v,i)=>{
  if(v.length!==5||!bySlot.has(v[0])||seen.has(v[0]))throw Error(`第 ${i+2} 行测点编码不存在或重复。`);seen.add(v[0]);
  if(!/^(0|[1-9][0-9]{0,7})$/.test(v[2])||Number(v[2])>16777215||!['1','3','13','30','31','36'].includes(v[3])||v[4].length>64)throw Error(`第 ${i+2} 行 IOA、ASDU 类型或单位无效。`);
  const old=bySlot.get(v[0]),address=old.mapping.channelId+':'+v[2];if(addresses.has(address))throw Error(`第 ${i+2} 行通道内 IOA 重复。`);addresses.add(address);
  return {...old,mapping:{...old.mapping,ioa:Number(v[2]),typeId:Number(v[3]),unit:v[4]}};
 });
 if(mapped.length!==rows.length)throw Error(`需要覆盖全部 ${rows.length} 个监测点，当前提供 ${mapped.length} 行。`);
 return mapped;
}
