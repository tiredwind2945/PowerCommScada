import React,{useEffect,useRef,useState} from 'react';

// Read actual site/master-station addresses; never derive a command from feedback addresses.
function addressRows(text,telemetry){
  const lines=text.replace(/^\uFEFF/,'').split(/\r\n|\n|\r/).filter(line=>line.trim());
  const header=telemetry?/^(点名|点名称|名称)\s*,\s*(设备点号|采集地址|点号|IOA)$/i:/^(点名|点名称|名称)\s*,\s*(命令点号|命令地址|IOA)$/i;
  if(!header.test(lines[0]?.replaceAll('"','').trim()||'')||lines.length<2||lines.length>5001)
    throw Error(`CSV 需要两列「点名,${telemetry?'设备点号':'命令点号'}」，最多 5000 条。`);
  return lines.slice(1).map((line,index)=>{
    const match=/^\s*(?:"((?:[^"]|"")*)"|([^",]+))\s*,\s*"?([0-9]{1,8})"?\s*$/.exec(line),address=Number(match?.[3]);
    const name=(match?.[1]?.replaceAll('""','"')??match?.[2]??'').trim();
    if(!name||name.length>200||/[\x00-\x1f]/.test(name)||!Number.isInteger(address)||address<(telemetry?0:1)||address>0xffffff)
      throw Error(`第 ${index+2} 行的点名或命令点号无效。`);
    return {name,address};
  });
}

export function CommandPointAddressField({label='设备命令点号',source='设备命令点表',value,disabled,onChange,pickerOnly=false,occupiedAddresses}){
  const [manual,setManual]=useState(false),[table,setTable]=useState(null),[error,setError]=useState('');
  const [query,setQuery]=useState(''),[selection,setSelection]=useState('');
  const sequence=useRef(0),fileInput=useRef(null);
  const addressLabel=pickerOnly?'设备点号':'命令点号';
  useEffect(()=>()=>{sequence.current++;},[]);
  async function load(file){
    if(!file)return;
    const request=++sequence.current;setTable(null);setError('');setQuery('');setSelection('');
    try{
      if(file.size>1024*1024)throw Error('点表不能超过 1 MiB。');
      const rows=addressRows(new TextDecoder('utf-8',{fatal:true}).decode(await file.arrayBuffer()),pickerOnly);
      if(sequence.current===request){setTable(rows);setManual(false);}
    }catch(e){if(sequence.current===request)setError(e instanceof TypeError?'请将点表另存为 UTF-8 CSV。':e.message);}
  }
  const needle=query.trim().toLocaleLowerCase();
  const shown=(table||[]).map((row,index)=>({...row,index})).filter(row=>!needle||row.name.toLocaleLowerCase().includes(needle)||String(row.address).includes(needle));
  return <div className="pc-command-point-address">
    {!pickerOnly&&(manual?<label>{label}<input type="number" min="1" max="16777215" step="1" required value={value} disabled={disabled} onChange={e=>onChange(e.target.value)}/></label>:
      <p>{label}：{value||'尚未选择'}</p>)}
    <details open={!pickerOnly&&!value?true:undefined}>
      <summary>从{source}选择</summary>
      <input ref={fileInput} type="file" hidden accept=".csv,text/csv" aria-label={`载入点表（点名,${addressLabel}）`} disabled={disabled} onChange={e=>{const file=e.target.files[0];e.target.value='';void load(file);}}/>
      <button type="button" className="eg-button" disabled={disabled} onClick={()=>fileInput.current?.click()}>载入 CSV</button>
      <small>格式：点名,{addressLabel}</small>
      {table&&<><label>搜索点名或点号<input type="search" value={query} disabled={disabled} onChange={e=>{setQuery(e.target.value);setSelection('');}}/></label>
        <label>选择点位<select value={selection} disabled={disabled||!shown.length} onChange={e=>{
          const index=e.target.value;setSelection(index);if(index!=='')onChange(String(table[Number(index)].address));
        }}><option value="">{shown.length?'请选择点名':'没有匹配的点位'}</option>
          {shown.slice(0,100).map(row=><option key={row.index} value={row.index} disabled={occupiedAddresses?.has(row.address)}>{row.name} · {row.address}{occupiedAddresses?.has(row.address)?'（已占用）':''}</option>)}</select></label>
        {shown.length>100&&<small>先搜索点名以缩小范围。</small>}</>}
      {error&&<p role="alert">{error}</p>}
    </details>
    {!pickerOnly&&<button type="button" className="eg-button" disabled={disabled} onClick={()=>setManual(v=>!v)}>{manual?'收起手工输入':'手工指定'}</button>}
  </div>;
}
