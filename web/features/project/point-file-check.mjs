import {validFileReviewEvidence} from './point-file-review.mjs';
// Both HTTP adapters must preserve the same bounded file-check evidence.
export function validPointFileCheck(r,{channelId,file}) {
  return !!r && r.schemaVersion==='1' && r.channelId===channelId && r.fileId===file.fileId && r.sha256===file.sha256
    && typeof r.valid==='boolean' && r.generationEligible===false
    && Number.isSafeInteger(r.issueCount) && r.issueCount>=0 && Array.isArray(r.issues) && r.issues.length<=20 && r.issues.length<=r.issueCount
    && r.valid===(r.issueCount===0) && (!r.issueCount||r.issues.length>0)
    && Array.isArray(r.files) && r.files.every(item=>item&&item.fileId===file.fileId&&item.channelId===channelId&&validFileReviewEvidence(item))
    && Array.isArray(r.warnings) && r.warnings.every(warning=>warning&&typeof warning.code==='string'&&typeof warning.message==='string')
    && r.issues.every(issue=>issue&&typeof issue.message==='string'&&typeof issue.code==='string'&&Number.isInteger(issue.row)&&issue.row>=0);
}
