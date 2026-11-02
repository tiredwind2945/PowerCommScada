import {createScadaRequester,ScadaApiError} from '../../shared/http/scada-http.mjs';
const maxInput=2*1024*1024,maxOutput=8*1024*1024;
const digest=async bytes=>Array.from(new Uint8Array(await crypto.subtle.digest('SHA-256',bytes)),b=>b.toString(16).padStart(2,'0')).join('');
const base64=bytes=>{let result='';for(let n=0;n<bytes.length;n+=32768)result+=String.fromCharCode(...bytes.subarray(n,n+32768));return btoa(result);};
export async function convertDwgFile({projectId,csrfToken,signal,isCurrent=()=>true},file,fetcher) {
  if(!file||file.size<128||file.size>maxInput)throw Error('DWG 原件须为 128 字节至 2 MiB，请先裁剪图纸。');
  const bytes=new Uint8Array(await file.arrayBuffer());
  if(!['AC1015','AC1018','AC1021','AC1024','AC1027','AC1032'].includes(new TextDecoder().decode(bytes.subarray(0,6))))throw Error('DWG 文件头或版本无效，请使用 2000～2018 格式原图。');
  if(!/^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$/.test(projectId)||!csrfToken)throw Error('DWG 转换需要当前工程和登录会话。');
  if(!isCurrent()||signal?.aborted)throw Error('CAD 转换已取消。');
  const sourceSha256=await digest(bytes);
  const result=await createScadaRequester(fetcher)('/api/v1/engineering/cad-convert?'+new URLSearchParams({projectId}),{method:'POST',signal,headers:{'Content-Type':'application/json','X-CSRF-Token':csrfToken},body:JSON.stringify({schemaVersion:'1',projectId,sourceSha256,contentBase64:base64(bytes)})});
  if(!isCurrent()||signal?.aborted)throw Error('CAD 转换已取消。');
  if(result?.schemaVersion!=='1'||result.projectId!==projectId||result.sourceSha256!==sourceSha256||result.format!=='dxf'||!/^[a-f0-9]{64}$/.test(result.sha256)||typeof result.contentBase64!=='string'||result.contentBase64.length>Math.ceil(maxOutput/3)*4)throw new ScadaApiError(502,'DWG 转换响应无法核验。');
  let text;try{text=atob(result.contentBase64);}catch{throw new ScadaApiError(502,'转换后的 DXF 编码无效。');}
  const output=Uint8Array.from(text,c=>c.charCodeAt(0));
  if(!output.length||output.length>maxOutput||base64(output)!==result.contentBase64||await digest(output)!==result.sha256)throw new ScadaApiError(502,'转换后的 DXF 摘要或容量无法核验。');
  return new File([output],file.name.replace(/\.dwg$/i,'.dxf'),{type:'application/dxf'});
}
