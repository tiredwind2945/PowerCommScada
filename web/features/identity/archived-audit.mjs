import {validVersion, validateRecord} from './model.mjs';
const digest=value=>typeof value==='string'&&/^[a-f0-9]{64}$/.test(value);
const exact=(value,keys)=>value&&typeof value==='object'&&!Array.isArray(value)&&Object.keys(value).length===keys.length&&keys.every(key=>Object.hasOwn(value,key));
export function validateArchivedAudit(body,receipt,projectId,auditScope){
  if(!receipt||receipt.action!=='audit.retention.record'||receipt.moduleId!=='audit.retention'||!validVersion(receipt.auditId)
    ||!['project','instance'].includes(auditScope)||(auditScope==='project'?receipt.projectId!==projectId:receipt.projectId!==''))return false;
  if(!exact(body,['schemaVersion','projectId','auditScope','receiptAuditId','archiveSetSha256','archiveSha256s','original'])
    ||body.schemaVersion!==1||body.projectId!==projectId||body.auditScope!==auditScope||body.receiptAuditId!==receipt.auditId||!digest(body.archiveSetSha256))return false;
  const pins=body.archiveSha256s,o=body.original,e=o?.event;
  if(!Array.isArray(pins)||!pins.length||pins.length>32||pins.some((pin,i)=>!digest(pin)||i>0&&pin<=pins[i-1])
    ||!pins.includes(receipt.details?.archiveSha256)||!exact(o,['sequence','event','payloadSha256'])||!validVersion(o.sequence)
    ||o.sequence!==receipt.details?.retiredSequence||BigInt(o.sequence)>=BigInt(receipt.auditId)
    ||o.payloadSha256!==receipt.details?.retiredPayloadSha256||!digest(o.payloadSha256)||e?.schemaVersion!==1||e.recordType!=='auditEvent'
    ||e.stableId!==receipt.subjectId||e.projectId!==receipt.projectId)return false;
  return validateRecord('audit',{...e,auditId:o.sequence,payloadSha256:o.payloadSha256},projectId)
    &&new TextEncoder().encode(JSON.stringify(body)).length<=32768;
}
