import React, {useEffect, useRef, useState} from 'react';
import {Dialog} from '../../shared/ui/engineering-ui.jsx';
import {IpAddressInput} from '../../shared/ui/IpAddressInput.jsx';
import {ipValid} from '../../shared/validation/host.mjs';
import {newSource, readSetupFile, setupInputLimits, validateSetupFiles} from '../../features/project/setup-client.mjs';
import {updateBatchIp} from './batch-ip.mjs';
import './batch-point-import.css';

const fileAccept='.csv,.tsv,.xls,.xlsx,.txt';
const makeRow=file=>({id:crypto.randomUUID(),channelId:'channel-'+crypto.randomUUID(),file,ip:'',status:'waiting',message:'',upload:null,result:null});

export function BatchPointImport({setup, client, isCurrent, onSessionExpired, onClose, onApply}) {
  const [rows,setRows]=useState([]),[filter,setFilter]=useState(''),[onlyPending,setOnlyPending]=useState(false);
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
    running.current=true;setBusy(true);setError('');
    const pending=rows.filter(row=>row.status!=='valid');
    try{
      for(let index=0;index<pending.length;index++){
        const row=pending[index];if(!active())return;
        setProgress({index:index+1,total:pending.length,name:row.file.name});update(row.id,{status:'checking',message:''});
        try{
          const upload={...await readSetupFile(row.file),ioaStart:1,autoRecognize:true};
          if(!active())return;
          const result=await client.checkPointFile({channelId:row.channelId,file:upload});
          if(!active())return;
          const message=result.valid?(result.warnings||[]).map(w=>w.message).join('；'):result.issues.map(issue=>`${issue.row>0?`第 ${issue.row} 行：`:''}${issue.message}`).join('；');
          update(row.id,{status:result.valid?'valid':'invalid',message,upload,result});
        }catch(e){
          if(!active())return;
          update(row.id,{status:'invalid',message:e.message||'检查未完成，请重试。',upload:null,result:null});
          if(e.status===401){onSessionExpired?.();return;}
          if(e.status===0||e.status===403||e.status===429||e.status>=500){setError('点表检查暂时中断，请检查网络或权限后重试。已完成的结果和填写的地址会保留。');return;}
        }
      }
    }finally{running.current=false;if(alive.current){setRows(previous=>previous.map(row=>row.status==='checking'?{...row,status:'waiting',message:'检查已中断，请重试。'}:row));setBusy(false);setProgress(null);}}
  }
  function apply(){
    if(running.current||!active()||!rows.length)return;
    if(rows.some(row=>row.status!=='valid'||!row.upload||!ipValid(row.ip.trim()))){setError('请填写有效的装置 IP，并确认所有点表检查通过。');return;}
    const sources=rows.map(row=>({...newSource(),channelId:row.channelId,name:row.file.name.replace(/\.[^.]*$/,'').trim().slice(0,128)||'采集通道',remoteAddress:row.ip.trim(),port:2404,commonAddress:1,files:[row.upload]}));
    try{validateSetupFiles({...setup,sources:[...setup.sources,...sources]});onApply(sources,rows);}
    catch(e){setError(e.message||'无法加入草稿。');}
  }
  const filled=rows.filter(row=>ipValid(row.ip.trim())).length,valid=rows.filter(row=>row.status==='valid').length;
  const visible=rows.filter(row=>(!onlyPending||row.status!=='valid'||!ipValid(row.ip.trim()))&&row.file.name.toLowerCase().includes(filter.toLowerCase()));
  const limits=setupInputLimits(setup.scheme);
  const close=()=>{if(!rows.length||window.confirm('关闭后，本次选择的点表和填写的地址不会保留。确定关闭吗？'))onClose();};
  const duplicateNames=rows.some((row,index)=>rows.findIndex(other=>other.file.name===row.file.name)!==index);
  const ips=[...setup.sources.map(source=>source.remoteAddress),...rows.map(row=>row.ip)].filter(ip=>ipValid((ip||'').trim())).map(ip=>ip.trim().toLowerCase());
  const duplicateIps=new Set(ips).size!==ips.length;
  return <Dialog title="批量导入点表" wide busy={busy} onClose={close} footer={<><span className="ps-batch-footer-note">加入后还需保存草稿，发布后生效。</span><button type="button" className="eg-button" disabled={busy} onClick={close}>取消</button><button type="button" className="eg-button" disabled={busy||!rows.length||valid===rows.length} onClick={()=>void check()}>检查点表</button><button type="button" className="eg-button primary" disabled={busy||!rows.length||valid!==rows.length||filled!==rows.length} onClick={apply}>加入草稿</button></>}>
    <div className="ps-batch-import">
      <p>一份点表创建一条采集通道。IEC 104 · 端口 2404 · 公共地址 1。检查通过不代表装置已连接。</p>
      <div className="ps-batch-tools"><label className="ps-batch-select eg-button">选择点表<input type="file" multiple accept={fileAccept} disabled={busy} onChange={event=>{select([...event.target.files]);event.target.value='';}}/></label><span>已选 {rows.length} 份 · 有效 IP {filled} / {rows.length} · 检查通过 {valid} / {rows.length}</span></div>
      <p className="ps-batch-hint">当前已有 {setup.sources.length} / {limits.sources} 条通道；每份文件不超过 2 MiB，非 PDF 原始文件合计不超过 {limits.rawBytes/1024/1024} MiB。</p>
      <p className="ps-batch-hint">填写 IPv4 后，下一行空地址自动加 1；按 Tab 可依次填写。请核对每台装置地址，已手动填写的地址不会覆盖。</p>
      <div className="ps-batch-filters"><label className="ps-batch-search"><span>搜索点表</span><input type="search" value={filter} disabled={busy} onChange={event=>setFilter(event.target.value)} placeholder="文件名"/></label><label className="ps-batch-filter-toggle"><input type="checkbox" checked={onlyPending} disabled={busy} onChange={event=>setOnlyPending(event.target.checked)}/><span>只看待处理</span></label></div>
      {(duplicateNames||duplicateIps)&&<p className="ps-batch-warning" role="status">{duplicateNames?'存在同名点表，请核对对应装置。':''}{duplicateIps?'存在重复 IP（含已有通道），请核对装置地址。':''}</p>}
      {error&&<p className="eg-inline-alert" role="alert">{error}</p>}
      {progress&&<p role="status" aria-live="polite">正在检查第 {progress.index} / {progress.total} 份：{progress.name}</p>}
      <div className="ps-batch-table-wrap"><table><thead><tr><th scope="col">点表名称</th><th scope="col">装置 IP 地址</th><th scope="col">检查状态</th><th scope="col">操作</th></tr></thead><tbody>{visible.map(row=><tr key={row.id}><td><span className="ps-batch-name" title={row.file.name}>{row.file.name}</span></td><td><IpAddressInput aria-label={`${row.file.name} 装置 IP 地址`} value={row.ip} disabled={busy} placeholder="例如 192.168.1.10" onKeyDown={event=>{if(event.key!=='Tab'||event.shiftKey||event.ctrlKey||event.altKey||event.metaKey)return;const inputs=[...event.currentTarget.closest('table').querySelectorAll('.pc-ip-field input:not(:disabled)')];const next=inputs[inputs.indexOf(event.currentTarget)+1];if(next){event.preventDefault();setRows(previous=>updateBatchIp(previous,row.id,row.ip,{manual:false}));next.focus();}}} onChange={ip=>setRows(previous=>updateBatchIp(previous,row.id,ip))}/>{row.ip&&!ipValid(row.ip.trim())&&<small className="ps-batch-error">请输入有效 IP 地址</small>}</td><td><span>{row.status==='valid'?'检查通过':row.status==='checking'?'检查中':row.status==='invalid'?'需处理':'待检查'}</span>{row.message&&<small className={row.status==='invalid'?'ps-batch-error':'ps-batch-warning'}>{row.message}</small>}</td><td><label className="ps-batch-replace">更换<input type="file" accept={fileAccept} disabled={busy} aria-label={`更换 ${row.file.name}`} onChange={event=>{select([...event.target.files],row.id);event.target.value='';}}/></label><button type="button" disabled={busy} aria-label={`移除 ${row.file.name}`} onClick={()=>setRows(previous=>previous.filter(item=>item.id!==row.id))}>移除</button></td></tr>)}</tbody></table>{!visible.length&&<p className="ps-batch-empty">{rows.length?'没有符合条件的点表':'请选择一个或多个点表文件。'}</p>}</div>
      {rows.some(row=>row.status==='invalid')&&<p className="ps-batch-hint">请根据提示更换或移除有问题的点表，再点击“检查点表”重试；其他文件及已填地址会保留。</p>}
    </div>
  </Dialog>;
}
