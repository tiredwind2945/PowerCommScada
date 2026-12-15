import React,{useEffect,useMemo,useRef,useState} from 'react';
import {Badge,Dialog} from '../../shared/ui/engineering-ui.jsx';
import {checkedControlJournalArchive,createLocalControlJournalClient,downloadLocalControlJson,maxControlJournalBytes}
  from './local-control-journal-client.mjs';

export function LocalControlJournalPanel({csrfToken,canExport,canRecover,onClose,makeClient=createLocalControlJournalClient}){
  const client=useMemo(()=>makeClient({csrfToken}),[csrfToken,makeClient]);
  const [pending,setPending]=useState(''),[preview,setPreview]=useState(null),[checked,setChecked]=useState(false),
    [receipt,setReceipt]=useState(null),[error,setError]=useState(''),[uncertain,setUncertain]=useState(false);
  const fileInput=useRef(null),archive=useRef(null),task=useRef(null),alive=useRef(true);
  useEffect(()=>{alive.current=true;return ()=>{alive.current=false;task.current?.abort();archive.current=null;};},[]);
  const clear=()=>{archive.current=null;setPreview(null);setChecked(false);};
  async function run(kind,operation){
    if(task.current)return;
    const control=new AbortController();task.current=control;setPending(kind);setError('');
    try{
      const value=await operation(control.signal);
      return control.signal.aborted?undefined:value;
    }catch(failure){
      if(control.signal.aborted)return;
      if(kind==='恢复'&&failure.unknown){
        setUncertain(true);
        setError('恢复结果未知。请先导出当前控制日志核对，不要重复恢复。');
      }else setError(kind==='导出'&&failure.status===404?'当前没有可导出的控制日志。':failure.message);
      if(failure.status===401||failure.status===403)clear();
    }finally{
      if(task.current===control){task.current=null;if(alive.current)setPending('');}
    }
  }
  async function choose(file){
    if(!file||!canRecover||!csrfToken||uncertain||task.current)return;
    clear();setReceipt(null);
    if(file.size>maxControlJournalBytes){setError('控制日志备份大小不能超过 32 MiB。');return;}
    const result=await run('预览',async signal=>{
      let document;
      try{document=JSON.parse(await file.text());}catch{throw Error('无法读取日志备份中的 JSON。');}
      const selected=checkedControlJournalArchive(document);
      const summary=await client.preview(selected,signal);
      return {selected,summary};
    });
    if(result&&alive.current){
      archive.current=result.selected;
      setPreview({...result.summary,fileName:file.name});
    }
  }
  async function recover(){
    if(!checked||!preview||!archive.current||!canRecover||!csrfToken||uncertain||task.current)return;
    const selected=archive.current,{sha256}=preview;
    clear();
    const result=await run('恢复',signal=>client.recover(selected,sha256,signal));
    if(result&&alive.current)setReceipt(result);
  }
  async function backup(){
    if(!canExport||task.current)return;
    const result=await run('导出',signal=>client.backup(signal));
    if(result&&alive.current)downloadLocalControlJson(result,'forward-control-journal.json');
  }
  return <Dialog title="控制日志备份与恢复" titleAside={<Badge>只恢复历史</Badge>} onClose={onClose} busy={!!pending} wide
    footer={<button type="button" className="pc-control" disabled={!!pending} onClick={onClose}>返回控制路由</button>}>
    <section className="fcr-page" aria-label="控制日志备份和历史恢复">
      <p className="fcr-safety">恢复不会执行、重发命令或解除未知结果互锁。备份含操作员和命令历史，请按现场记录保管。</p>
      <div className="fcr-tools">
        {canExport&&<button type="button" className="pc-control" disabled={!!pending} onClick={()=>void backup()}>导出控制日志</button>}
        {canRecover&&<button type="button" className="pc-control" disabled={!!pending||uncertain||!csrfToken}
          onClick={()=>fileInput.current?.click()}>选择日志备份并预览</button>}
        <input hidden ref={fileInput} type="file" accept=".json,application/json" aria-label="选择控制日志备份"
          onChange={event=>{const file=event.target.files?.[0];event.target.value='';void choose(file);}}/>
      </div>
      {pending&&<p role="status">正在{pending}控制日志…</p>}
      {error&&<p role="alert" className="fcr-error">{error}</p>}
      {preview&&<div className="fcr-form" aria-label="控制日志恢复预览">
        <p><strong>{preview.fileName}</strong></p>
        <dl className="fcr-preview-counts">
          <div><dt>备份命令</dt><dd>{preview.commands}</dd></div>
          <div><dt>保留未知结果互锁</dt><dd>{preview.unknownInterlocks}</dd></div>
        </dl>
        <label className="fcr-check"><input type="checkbox" checked={checked} disabled={!!pending}
          onChange={event=>setChecked(event.target.checked)}/>我确认仅恢复历史，不下发命令，不解除互锁。</label>
        <div className="fcr-row-actions">
          <button type="button" className="pc-control" disabled={!!pending} onClick={clear}>取消预览</button>
          <button type="button" className="pc-control pc-control--primary" disabled={!checked||!!pending||!canRecover||!csrfToken||uncertain}
            onClick={()=>void recover()}>确认仅恢复历史</button>
        </div>
      </div>}
      {receipt&&<p role="status" className="fcr-status">已归档 {receipt.archivedCount} 条命令；未执行或解除互锁。</p>}
    </section>
  </Dialog>;
}
