import React,{useId,useRef,useState} from 'react';
import {PointEditorContainer} from './PointMaintenanceLayout.jsx';
import {maxPastedPoints} from './point-paste.mjs';

export function PointPasteDialog({title,prompt,busy,onClose,review,onApply,options}){
  const [text,setText]=useState(''),[rows,setRows]=useState(null),[error,setError]=useState(''),[working,setWorking]=useState(false);
  const running=useRef(false),inputId=useId();
  const locked=busy||working;
  const reset=()=>{setRows(null);setError('');};
  async function perform(apply){
    if(locked||running.current)return;
    running.current=true;setWorking(true);setError('');
    try{
      if(apply){await onApply(rows);onClose();}
      else setRows(await review(text));
    }catch(failure){
      if(apply)setRows(null);
      if(failure?.name!=='AbortError')setError(failure?.message||'操作未完成，请重新核对。');
    }finally{running.current=false;setWorking(false);}
  }
  return <PointEditorContainer drawer title={title} onClose={()=>{if(!locked)onClose();}} busy={locked}
    footer={<><button type="button" className="eg-button" disabled={locked} onClick={onClose}>取消</button>
      {rows?<button type="button" className="eg-button primary" disabled={locked||!rows.length} onClick={()=>void perform(true)}>确认 {rows.length} 个点</button>:
        <button type="button" className="eg-button primary" disabled={locked||!text.trim()} onClick={()=>void perform(false)}>预览</button>}</>}>
    <div className="ps-compact-point-editor" aria-busy={locked}>
      <p>{prompt||'可直接粘贴 Excel 的点名称列，或一行一个点名称。'}每次最多 {maxPastedPoints} 个点。</p>
      {options?.(locked,reset)}
      <label htmlFor={inputId}>粘贴内容<textarea id={inputId} value={text} rows={8} maxLength={128*1024} disabled={locked}
        onChange={event=>{setText(event.target.value);reset();}}/></label>
      {error&&<p className="eg-inline-alert" role="alert">{error}</p>}
      {rows&&<><p role="status">共 {rows.length} 个点，按以下顺序加入配置，保存并生效前不会应用到运行中。</p>
        <ol>{rows.map((row,index)=><li key={index}>{row.name}{row.detail&&<> · {row.detail}</>}</li>)}</ol></>}
    </div>
  </PointEditorContainer>;
}
