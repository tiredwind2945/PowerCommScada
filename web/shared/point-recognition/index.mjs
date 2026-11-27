import {deviceRules,signalRules,ruleVersion,normalization,prefixRules,structureRules} from './rules.mjs';
export {ruleVersion};
export const limits=Object.freeze({nameLength:512,reportRows:2000,cacheEntries:2048});
const cache=new Map();
const freeze=value=>{if(value&&typeof value==='object'){Object.values(value).forEach(freeze);Object.freeze(value);}return value;};
export function normalizePointName(value){
 return normalization.reduce((text,rule)=>text.replace(rule.pattern,rule.replacement),String(value??'').normalize('NFKC').trim());
}
function matches(text,rules){
 return rules.flatMap(rule=>{const hit=rule.pattern.exec(text);return hit?[{id:rule.id,label:rule.label,module:rule.module,typeHint:rule.typeHint,unitHint:rule.unitHint,priority:rule.priority,ruleId:rule.ruleId,matched:hit[0],index:hit.index}]:[];});
}
function decide(candidates){
 if(!candidates.length)return {status:'unmatched',candidates:[]};
 const priority=Math.max(...candidates.map(c=>c.priority)),best=candidates.filter(c=>c.priority===priority);
 if(best.length!==1)return {status:'ambiguous',candidates:best,context:candidates.filter(c=>c.priority<priority)};
 return {status:'matched',...best[0],candidates:best,context:candidates.filter(c=>c.priority<priority)};
}
function subjectOf(normalized){
 let subject=normalized;const prefixes=[];
 for(const {ruleId,pattern} of prefixRules){const match=subject.match(pattern);if(match){prefixes.push({ruleId,text:match[0]});subject=subject.slice(match[0].length);}}
 // SF6 is often the acquiring host for a fan point. A clearly named terminal
 // after # takes precedence; an O2-only suffix still retains its SF6 context.
 const sf6=subject.match(/^([^#]*(?:SF\s*6|六氟化硫)[^#]*)#(.+)$/i);
 if(sf6&&matches(sf6[1],deviceRules).filter(c=>c.priority>=100).every(c=>c.id==='sf6')&&matches(sf6[2],deviceRules).some(c=>c.priority>=100)){
  prefixes.push({ruleId:'prefix.sf6Host',text:sf6[1]+'#'});subject=sf6[2];
 }
 const fan=subject.match(/^([^#]*(?:SF\s*6|六氟化硫)[^#]*?)(风机(?:运行状态|状态|控制|开关)\d*)$/i);
 if(fan&&!/[与及和、+]/.test(fan[1])&&matches(fan[1],deviceRules).filter(c=>c.priority>=100).every(c=>c.id==='sf6')){
  prefixes.push({ruleId:'prefix.sf6FanHost',text:fan[1]});subject=fan[2];
 }
 return {subject,prefixes};
}
function analyze(name,sheet,contextName){
 const normalized=normalizePointName(name),direction=/遥控|遥调/.test(sheet)?'output':/遥信|遥测/.test(sheet)?'input':'unknown';
 const base={schemaVersion:1,ruleVersion,originalName:name,normalizedName:normalized,direction,bindingEligible:false};
 if(!normalized||name.length>limits.nameLength)return {...base,status:'invalid',reason:normalized?'名称超过512字符':'名称为空',prefixes:[],device:decide([]),signal:decide([])};
 if(/^(?:备用|预留)\s*\d*$/.test(normalized))return {...base,status:'reserved',prefixes:[],device:decide([]),signal:decide([])};
 if(/^触发标志逻辑节点/.test(normalized))return {...base,status:'system',prefixes:[],device:decide([]),signal:decide([])};
 const {subject,prefixes}=subjectOf(normalized),device=decide(matches(subject,deviceRules)),signal=decide(matches(subject,signalRules));
 if(signal.id==='switch'){
  const candidates=[{id:'state',label:'开关状态',typeHint:'discrete',ruleId:'signal.switchInput',matched:signal.matched},{id:'control',label:'开关控制资料',typeHint:'command',ruleId:'signal.switchOutput',matched:signal.matched}];
  if(direction==='unknown'){delete signal.id;delete signal.label;delete signal.typeHint;signal.status='ambiguous';signal.candidates=candidates;}
  else {const selected=candidates[direction==='output'?1:0];Object.assign(signal,selected,{candidates:[selected],source:'sheet'});}
 }
 if(signal.status==='unmatched'&&direction==='output')Object.assign(signal,{status:'matched',id:'control',label:'控制／调节资料',typeHint:'command',ruleId:'signal.outputSheet',matched:sheet,candidates:[{id:'control',label:'控制／调节资料',typeHint:'command',ruleId:'signal.outputSheet',matched:sheet}],source:'sheet'});
 // Separate interval columns may supply equipment context, never a majority
 // override of a conflicting or already identified point name.
 if(device.status==='unmatched'&&contextName){const fromContext=decide(matches(subjectOf(normalizePointName(contextName)).subject,deviceRules));if(fromContext.status!=='unmatched')Object.assign(device,fromContext,{source:'context'});}
 const ambiguous=device.status==='ambiguous'||signal.status==='ambiguous';
 const status=ambiguous?'ambiguous':device.status==='matched'&&signal.status==='matched'?'matched':device.status==='matched'||signal.status==='matched'?'partial':'unmatched';
 return {...base,subject,prefixes,device,signal,status};
}
export function recognizePointName({name='',sheet='',contextName=''}={}){
 name=String(name??'');sheet=String(sheet??'');contextName=String(contextName??'');
 // Oversized input is rejected before cache insertion or regular expressions.
 if(name.length>limits.nameLength||sheet.length>limits.nameLength||contextName.length>limits.nameLength)return freeze({schemaVersion:1,ruleVersion,originalName:name.slice(0,limits.nameLength),originalNameTruncated:name.length>limits.nameLength,normalizedName:'',direction:'unknown',bindingEligible:false,status:'invalid',reason:'名称或上下文超过512字符',prefixes:[],device:decide([]),signal:decide([])});
 const key=JSON.stringify([name,sheet,contextName]);
 if(cache.has(key)){const hit=cache.get(key);cache.delete(key);cache.set(key,hit);return hit;}
 const result=freeze(analyze(name,sheet,contextName));cache.set(key,result);
 if(cache.size>limits.cacheEntries)cache.delete(cache.keys().next().value);
 return result;
}
// Retain room, index and host namespaces. Only a unique device permits merging.
export function pointStructure(recognition,contextName=''){
 const {device,signal,normalizedName:name,subject='',status}=recognition;
 if(device.status!=='matched'||['invalid','reserved','system'].includes(status))return {automatic:false,module:'general',groupName:name,ruleId:'structure.separate'};
 let group=name;
 for(const rule of structureRules){if(!rule.deviceIds.includes(device.id))continue;const match=rule.pattern.exec(name);if(match&&(!rule.requireDeviceInGroup||decide(matches(subjectOf(match[1]).subject,deviceRules)).id===device.id))return {automatic:true,module:device.module,deviceId:device.id,groupName:match[1],ruleId:rule.ruleId};}
 if(signal.status==='matched'&&Number.isInteger(signal.index)){
  const offset=name.length-subject.length,head=name.slice(0,offset+signal.index).replace(/[\s#_:、-]+$/g,'');
  if(matches(head,deviceRules).some(candidate=>candidate.id===device.id))group=head;
 }
 const divider=group.indexOf('##');
 if(divider>0&&decide(matches(group.slice(0,divider),deviceRules)).id===device.id)group=group.slice(0,divider);
 if(device.source==='context')group=normalizePointName(contextName)+'#'+group;
 return {automatic:true,module:device.module,deviceId:device.id,groupName:group||name,ruleId:'structure.deviceSignal'};
}
export function recognizePointSet(records,{limit=limits.reportRows}={}){
 if(!Array.isArray(records)||!Number.isInteger(limit)||limit<1||limit>limits.reportRows||records.length>limit)throw Error(`名称识别最多处理${limits.reportRows}条记录，请分批检查。`);
 const counts={matched:0,partial:0,ambiguous:0,unmatched:0,reserved:0,system:0,invalid:0,output:0};
 const rows=records.map((record,index)=>{
  const recognition=recognizePointName(record);counts[recognition.status]++;if(recognition.direction==='output')counts.output++;
  const source=Object.fromEntries(['recordId','pointId','channelId','fileId','sheet','row'].filter(key=>record[key]!==undefined).map(key=>[key,record[key]]));
  return {index,source,recognition};
 });
 return {schemaVersion:1,ruleVersion,total:rows.length,counts,rows,bindingEligible:false};
}
