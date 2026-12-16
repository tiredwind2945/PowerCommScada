export const maxPastedPoints=100;

export function readPointPaste(text,{columns=1}={}){
  if(typeof text!=='string'||text.length>128*1024)throw Error('粘贴内容过大，请分批处理。');
  const rows=[];
  for(const [index,raw] of text.replace(/^\uFEFF/,'').split(/\r\n|\n|\r/).entries()){
    if(!raw.trim())continue;
    const fields=raw.split('\t').map(value=>{
      const field=value.trim();
      return field.startsWith('"')&&field.endsWith('"')?field.slice(1,-1).replace(/""/g,'"').trim():field;
    });
    const line=index+1,name=fields[0];
    if(!rows.length&&['点名称','点名','名称','点位名称','遥信名称','遥测名称','遥脉名称','遥控名称','遥调名称'].includes(name)&&(fields.length===1||fields.length===columns))continue;
    if(fields.length!==columns)throw Error(`第 ${line} 行需要 ${columns} 列，请按要求从 Excel 复制。`);
    if(!name||name.length>200||/[\u0000-\u001f\u007f]/.test(name))throw Error(`第 ${line} 行的点名称无效。`);
    rows.push({line,name,fields});
    if(rows.length>maxPastedPoints)throw Error(`一次最多 ${maxPastedPoints} 个点，请分批处理。`);
  }
  if(!rows.length)throw Error('请粘贴至少一个点名称。');
  return rows;
}
