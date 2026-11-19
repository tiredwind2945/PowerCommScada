import {randomUuid} from '../../shared/crypto/browser-crypto.mjs';
import React, {useEffect, useRef, useState} from 'react';
import {Dialog} from '../../shared/ui/engineering-ui.jsx';
import {IpAddressInput} from '../../shared/ui/IpAddressInput.jsx';
import {ipValid} from '../../shared/validation/host.mjs';
import {newSource, readSetupFile, setupInputLimits, validateSetupFiles} from '../../features/project/setup-client.mjs';
import {updateBatchIp} from './batch-ip.mjs';
import './batch-point-import.css';

const fileAccept='.csv,.tsv,.xls,.xlsx,.txt';
const makeRow=file=>({id:randomUuid(),channelId:'channel-'+randomUuid(),file,ip:'',status:'waiting',message:'',upload:null,result:null});

export function BatchPointImport({setup, client, isCurrent, onSessionExpired, onClose, onApply}) {
  const [rows,setRows]=useState([]);
  const [busy,setBusy]=useState(false),[progress,setProgress]=useState(null),[error,setError]=useState('');
  const alive=useRef(true),running=useRef(false);
  useEffect(()=>()=>{alive.current=false;},[]);
  const active=()=>alive.current&&isCurrent();
  const update=(id,fields)=>setRows(previous=>previous.map(row=>row.id===id?{...row,...fields}:row));
  const candidate=items=>({...setup,sources:[...setup.sources,...items.map(row=>({...newSource(),files:[{format:row.file.name.split('.').pop().toLowerCase(),size:row.file.size}]}))]});
  function select(files,replaceId){
    if(!files.length||running.current)return;
    const next=replaceId?rows.map(row=>row.id===replaceId?{...makeRow(files[0]),id:row.id,ip:row.ip,autoFrom:row.autoFrom}:row):[...rows,...files.map(makeRow)];
    try{validateSetupFiles(candidate(next));setRows(next);setError('');}
    catch(e){setError(e.message);}
  }
  async function check(){
    if(running.current||!rows.length)return;
    if(rows.some(row=>!ipValid(row.ip.trim()))){setError('请先为每份点表填写有效的装置 IP 地址。');return;}
    running.current=true;setBusy(true);setError('');
    const checked=rows.map(row=>({...row}));
    const pending=checked.filter(row=>row.status!=='valid');
    // Read at most one next file while the server checks the current file.
    // The local parser uses a single worker, so requests remain sequential.
    const prepare=row=>readSetupFile(row.file).then(file=>({file}),error=>({error}));
    let nextRead=pending.length?prepare(pending[0]):null;
    try{
      for(let index=0;index<pending.length;index++){
        const row=pending[index];if(!active())return;
        setProgress({index:index+1,total:pending.length,name:row.file.name});update(row.id,{status:'checking',message:''});
        try{
          const prepared=await nextRead;
          nextRead=null;
          if(prepared.error)throw prepared.error;
          const upload={...prepared.file,ioaStart:1,autoRecognize:true};
          if(!active())return;
          nextRead=index+1<pending.length?prepare(pending[index+1]):null;
          const result=await client.checkPointFile({channelId:row.channelId,file:upload});
          if(!active())return;
          const message=result.valid?(result.warnings||[]).map(w=>w.message).join('；'):result.issues.map(issue=>`${issue.row>0?`第 ${issue.row} 行：`:''}${issue.message}`).join('；');
          const fields={status:result.valid?'valid':'invalid',message,upload,result};Object.assign(row,fields);update(row.id,fields);
        }catch(e){
          if(!active())return;
          const fields={status:'invalid',message:e.message||'检查未完成，请重试。',upload:null,result:null};Object.assign(row,fields);update(row.id,fields);
          if(e.status===401){onSessionExpired?.();return;}
          if(e.status===0||e.status===403||e.status===429||e.status>=500){setError('点表检查暂时中断，请检查网络或权限后重试。已完成的结果和填写的地址会保留。');return;}
          if(!nextRead&&index+1<pending.length)nextRead=prepare(pending[index+1]);
        }
      }
      if(!active())return;
      if(checked.some(row=>row.status!=='valid')){setError('部分点表检查未通过，请处理后重试。');return;}
      apply(checked);
    }finally{running.current=false;if(alive.current){setRows(previous=>previous.map(row=>row.status==='checking'?{...row,status:'waiting',message:'检查已中断，请重试。'}:row));setBusy(false);setProgress(null);}}
  }
  function apply(checked){
    if(!active()||!checked.length)return;
    if(checked.some(row=>row.status!=='valid'||!row.upload||!ipValid(row.ip.trim()))){setError('请填写有效的装置 IP，并确认所有点表检查通过。');return;}
    const sources=checked.map(row=>({...newSource(),channelId:row.channelId,name:row.file.name.replace(/\.[^.]*$/,'').trim().slice(0,128)||'采集通道',remoteAddress:row.ip.trim(),port:2404,commonAddress:1,files:[row.upload]}));
    try{validateSetupFiles({...setup,sources:[...setup.sources,...sources]});onApply(sources,checked);}
    catch(e){setError(e.message||'无法加入草稿。');}
  }
  const filled=rows.filter(row=>ipValid(row.ip.trim())).length,valid=rows.filter(row=>row.status==='valid').length;
  const limits=setupInputLimits(setup.scheme);
  const close=()=>{if(!rows.length||window.confirm('关闭后，本次选择的点表和填写的地址不会保留。确定关闭吗？'))onClose();};
  const duplicateNames=rows.some((row,index)=>rows.findIndex(other=>other.file.name===row.file.name)!==index);
  const ips=[...setup.sources.map(source=>source.remoteAddress),...rows.map(row=>row.ip)].filter(ip=>ipValid((ip||'').trim())).map(ip=>ip.trim().toLowerCase());
  const duplicateIps=new Set(ips).size!==ips.length;
  return <Dialog title="批量导入点表" titleAside={<span className="ps-batch-channel-count">当前已有 {setup.sources.length} / {limits.sources} 条通道</span>} wide busy={busy} onClose={close} footer={<><span className="ps-batch-footer-note">加入后还需保存草稿，发布后生效。</span><button type="button" className="eg-button" disabled={busy} onClick={close}>取消</button><button type="button" className="eg-button primary" disabled={busy||!rows.length} onClick={()=>void check()}>{busy?'正在检查…':'检查并加入草稿'}</button></>}>
    <div className="ps-batch-import">
      <div className="ps-batch-tools"><label className="ps-batch-select eg-button">选择点表<input type="file" multiple accept={fileAccept} disabled={busy} onChange={event=>{select([...event.target.files]);event.target.value='';}}/></label><span>已选 {rows.length} 份 · 有效 IP {filled} / {rows.length} · 检查通过 {valid} / {rows.length}</span></div>
      <p className="ps-batch-hint">填写 IPv4 后，下一行空地址自动加 1；按 Tab 可依次填写。请核对每台装置地址，已手动填写的地址不会覆盖。</p>
      {(duplicateNames||duplicateIps)&&<p className="ps-batch-warning" role="status">{duplicateNames?'存在同名点表，请核对对应装置。':''}{duplicateIps?'存在重复 IP（含已有通道），请核对装置地址。':''}</p>}
      {error&&<p className="eg-inline-alert" role="alert">{error}</p>}
      {progress&&<p role="status" aria-live="polite">正在检查第 {progress.index} / {progress.total} 份：{progress.name}</p>}
      <div className="ps-batch-table-wrap"><table><thead><tr><th scope="col">点表名称</th><th scope="col">装置 IP 地址</th><th scope="col">检查状态</th><th scope="col">操作</th></tr></thead><tbody>{rows.map(row=><tr key={row.id}><td><span className="ps-batch-name" title={row.file.name}><span>{row.file.name}</span></span></td><td><IpAddressInput aria-label={`${row.file.name} 装置 IP 地址`} value={row.ip} disabled={busy} showEmptyError={false} placeholder="请填写装置 IP 地址" onKeyDown={event=>{if(event.key!=='Tab'||event.shiftKey||event.ctrlKey||event.altKey||event.metaKey)return;const inputs=[...event.currentTarget.closest('table').querySelectorAll('.pc-ip-field input:not(:disabled)')];const next=inputs[inputs.indexOf(event.currentTarget)+1];if(next){event.preventDefault();setRows(previous=>updateBatchIp(previous,row.id,row.ip,{manual:false}));next.focus();}}} onChange={ip=>setRows(previous=>updateBatchIp(previous,row.id,ip))}/>{row.ip&&!ipValid(row.ip.trim())&&<small className="ps-batch-error">请输入有效 IP 地址</small>}</td><td><span className="ps-batch-status">{row.status==='valid'?'检查通过':row.status==='checking'?'检查中':row.status==='invalid'?'需处理':'待检查'}</span>{row.message&&<small className={row.status==='invalid'?'ps-batch-error':'ps-batch-warning'}>{row.message}</small>}</td><td><div className="ps-batch-actions"><label className="ps-batch-replace">更换<input type="file" accept={fileAccept} disabled={busy} aria-label={`更换 ${row.file.name}`} onChange={event=>{select([...event.target.files],row.id);event.target.value='';}}/></label><button type="button" disabled={busy} aria-label={`移除 ${row.file.name}`} onClick={()=>setRows(previous=>previous.filter(item=>item.id!==row.id))}>移除</button></div></td></tr>)}</tbody></table>{!rows.length&&<p className="ps-batch-empty">请选择一个或多个点表文件。</p>}</div>
      {rows.some(row=>row.status==='invalid')&&<p className="ps-batch-hint">请根据提示更换或移除有问题的点表，再点击“检查并加入草稿”重试；其他文件及已填地址会保留。</p>}
    </div>
  </Dialog>;
}
