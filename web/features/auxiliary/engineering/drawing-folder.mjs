import {readSetupFile,validateSetupFiles} from '../../project/setup-client.mjs';

export function drawingFolderSelection(files){
 const selected=[],ignored=[];const names=new Set();let size=0;
 for(const file of [...files].sort((a,b)=>(a.webkitRelativePath||a.name).localeCompare(b.webkitRelativePath||b.name,'zh-CN'))){
  if(!/\.pdf$/i.test(file.name)){ignored.push(file.name);continue;}
  if(!file.name.trim()||file.name.length>256||/[\x00-\x1f]/.test(file.name))throw Error('图纸文件名无效。');
  if(names.has(file.name))throw Error(`文件夹中存在同名图纸 ${file.name}，请分别选择并核对。`);
  if(!Number.isSafeInteger(file.size)||file.size<16||file.size>128*1024*1024)throw Error(`${file.name} 的容量无效。`);
  size+=file.size;names.add(file.name);selected.push(file);
 }
 if(!selected.length)throw Error('所选文件夹没有 PDF 图纸。');
 if(selected.length>32||size>128*1024*1024)throw Error('最多选择32份PDF，合计不超过128 MiB；请按站点拆分。');
 return {selected,ignored,size};
}

export async function appendDrawingFolder(state,files,client,isCurrent,onProgress=()=>{}){
 const setup=structuredClone(state.setup);delete setup.generated;delete setup.generatedTemplateVersion;
 if(setup.scheme!=='auxiliary')throw Error('图纸生成仅适用于辅控工程。');
 const {selected}=drawingFolderSelection(files),prior=setup.drawings;
 const incoming=new Set(selected.map(f=>f.name));
 if(selected.reduce((n,f)=>n+f.size,0)+prior.filter(f=>f.format==='pdf'&&!incoming.has(f.name)).reduce((n,f)=>n+(f.size||0),0)>128*1024*1024)throw Error('当前工程PDF合计超过128 MiB。');
 if(prior.length+selected.filter(f=>!prior.some(p=>p.name===f.name)).length>32)throw Error('当前工程图纸合计超过32份，请先整理原图。');
 for(let i=0;i<selected.length;i++){
  if(!isCurrent())throw Error('当前工程或会话已切换。');
  const raw=selected[i],same=prior.filter(p=>p.name===raw.name);if(same.length>1)throw Error(`已保存图纸 ${raw.name} 不唯一，请先核对。`);
  onProgress(`正在读取图纸 ${i+1}/${selected.length}：${raw.name}`);
  const parsed=await readSetupFile(raw,true,{...(same[0]?{fileId:same[0].fileId}:{}),uploadPdf:async fields=>{
   if(same[0]?.sha256===fields.sha256)return {};
   return client.uploadPdf(fields);
  }});
  if(!isCurrent())throw Error('当前工程或会话已切换。');
  if(same[0]?.sha256===parsed.sha256)continue;
  const index=setup.drawings.findIndex(p=>p.fileId===parsed.fileId);
  if(index>=0)setup.drawings[index]=parsed;else setup.drawings.push(parsed);
 }
 validateSetupFiles(setup);return setup;
}
