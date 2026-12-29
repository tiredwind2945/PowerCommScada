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

export function checkedPreviewPage(page,{channelId,file,preview}){
  const count=n=>Number.isSafeInteger(n)&&n>=0&&n<=11000;
  const strings=(items,limit)=>Array.isArray(items)&&items.length<=limit&&items.every(item=>typeof item==='string');
  const valid=page?.schemaVersion==='1'&&page.channelId===channelId&&page.fileId===file.fileId&&page.sha256===file.sha256
    && strings(page.sheets,32)&&typeof page.sheetName==='string'&&page.sheetName===(preview.sheetName||page.sheets[0]||'')
    && (!page.sheetName||page.sheets.includes(page.sheetName))&&strings(page.headers,64)
    && count(page.headerRow)&&page.headerRow>0&&page.offset===preview.offset&&count(page.total)&&count(page.matched)
    && page.matched<=page.total&&Array.isArray(page.rows)&&page.rows.length<=50
    && page.rows.every((row,i)=>count(row?.row)&&row.row>(i?page.rows[i-1].row:page.headerRow)
      &&strings(row.cells,page.headers.length)&&typeof row.unreadable==='boolean')
    && page.offset+page.rows.length<=page.matched
    && (page.nextOffset===null?page.offset+page.rows.length===page.matched:
      page.rows.length>0&&page.nextOffset===page.offset+page.rows.length&&page.nextOffset<page.matched);
  if(!valid)throw Error('点表预览结果与当前文件或页码不符，请重新加载。');
  return page;
}
