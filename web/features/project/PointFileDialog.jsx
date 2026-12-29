import React,{useEffect,useRef,useState} from 'react';
import {Table,WarningCircle,SlidersHorizontal,CaretRight,CheckCircle,MagnifyingGlass,CaretLeft} from '@phosphor-icons/react';
import {Dialog} from '../../shared/ui/engineering-ui.jsx';
import {PointFileReview} from './PointFileReview.jsx';
import {summarizePointFileWarnings} from './PointFileWarnings.jsx';
import './point-file-dialog.css';

function problemCount(report){
  return (report?.issueCount||0)+summarizePointFileWarnings(report?.items||[]).length;
}

export function FileCheckStatus({report,disabled,onView,compact=false}){
  if(!report)return compact?null:<small className="pf-status">当前设置尚未检查</small>;
  if(!problemCount(report))return compact?null:<small className="pf-status pf-passed"><CheckCircle size={15} aria-hidden="true"/>点表检查通过</small>;
  const text=report.issueCount?'检查未通过 · '+report.issueCount+' 项问题':problemCount(report)+' 项待核对'+(compact?'':'，可继续');
  return <button type="button" disabled={disabled} aria-label={text+'，查看详情'} className={'pf-status pf-link '+(report.issueCount?'pf-error':'pf-warning')}
    onClick={event=>onView('issues',event.currentTarget)}><WarningCircle size={15} aria-hidden="true"/>{text}<CaretRight aria-hidden="true" size={13}/></button>;
}

function SourceCell({value}){
  if(!value||value.length<=32&&!value.includes('\n'))return value;
  return <details className="pf-long"><summary><span>{value.slice(0,24)}…</span></summary><div>{value}</div></details>;
}

function columnKind(name){
  if(/^(序号|点号|编号|点序号|单位|告警类别|告警分级|类型)$/.test(name))return 'pf-short';
  if(/名称|点名|描述|信号名/.test(name))return 'pf-name';
  return 'pf-value';
}

function PointPreview({client,channelId,file,close,disabled}){
  const [sheetName,setSheet]=useState(''),[sheets,setSheets]=useState([]);
  const [text,setText]=useState(''),[search,setSearch]=useState('');
  const [offsets,setOffsets]=useState([0]),[retry,setRetry]=useState(0);
  const [page,setPage]=useState(null),[error,setError]=useState('');
  const offset=offsets.at(-1),pending=text.trim()!==search;
  useEffect(()=>{
    if(!pending)return;
    const timer=setTimeout(()=>{setSearch(text.trim());setOffsets([0]);},300);
    return ()=>clearTimeout(timer);
  },[text,pending]);
  useEffect(()=>{
    if(pending)return;
    const controller=new AbortController();
    const {signal}=controller;
    setPage(null);setError('');
    client.previewPointFile({channelId,file,preview:{sheetName,search,offset},signal}).then(result=>{
      if(signal.aborted)return;
      setPage(result);setSheets(result.sheets);
    }).catch(reason=>{
      if(!signal.aborted)setError(reason.message||'预览加载失败，请重试。');
    });
    return ()=>controller.abort();
  },[client,channelId,file,sheetName,search,offset,retry,pending]);
  const loading=pending||(!page&&!error);
  return <div className="pf-preview">
    <div className="pf-tools">
      {sheets.length>0&&<label>工作表<select aria-label="工作表" value={sheetName||sheets[0]} onChange={e=>{
        setSheet(e.target.value);setOffsets([0]);
      }}>{sheets.map(name=><option key={name}>{name}</option>)}</select></label>}
      {page&&!pending&&<span role="status">共 {page.total} 行{search&&'，匹配 '+page.matched+' 行'}</span>}
      <div className="pf-search"><MagnifyingGlass size={17} aria-hidden="true"/><input type="search" aria-label="搜索当前工作表" placeholder="搜索点号、名称或备注" maxLength={128} value={text}
        onChange={e=>setText(e.target.value)}/>
      </div>
    </div>
    {loading?<p role="status">正在读取点表…</p>:error?<div role="alert">{error} <button type="button" className="eg-button" onClick={()=>setRetry(v=>v+1)}>重试</button></div>:
      <div className="pf-grid" key={JSON.stringify([page.sheetName,search,offset])}>
        <table aria-label="点表原始内容" style={{minWidth:page.headers.reduce((width,title)=>
          width+({'pf-name':280,'pf-short':80,'pf-value':150})[columnKind(title)],76)}}>
          <thead><tr><th>原表行</th>{page.headers.map((title,i)=><th key={i} className={columnKind(title)}>{title||'第 '+(i+1)+' 列'}</th>)}</tr></thead>
          <tbody>{page.rows.map(row=><tr key={row.row}>
            <td>{row.row}{row.unreadable&&<small>部分值未读取</small>}</td>
            {page.headers.map((title,i)=><td key={i} className={columnKind(title)}><SourceCell value={row.cells[i]}/></td>)}
          </tr>)}</tbody>
        </table>
        {!page.matched&&<p>{search?'没有匹配的行，请更换搜索词。':'当前工作表没有数据行。'}</p>}
      </div>}
    <div className="pf-pages">
      <span>原件预览 · 不改变导入范围</span>
      {page&&!pending&&page.matched>0&&<span>{offset+1}–{offset+page.rows.length} / {page.matched} 行</span>}
      <button type="button" className="eg-button" disabled={loading||offsets.length===1} onClick={()=>setOffsets(list=>list.slice(0,-1))}><CaretLeft size={15} aria-hidden="true"/>上一页</button>
      <button type="button" className="eg-button" disabled={loading||page?.nextOffset==null} onClick={()=>setOffsets(list=>[...list,page.nextOffset])}>下一页<CaretRight size={15} aria-hidden="true"/></button>
      <button type="button" className="eg-button pf-back" disabled={disabled} onClick={close}>返回</button>
    </div>
  </div>;
}

function PointIssues({report,adviceForIssue,onCheck,disabled}){
  if(!report)return <div><p>当前点表设置尚未检查。</p><button type="button" className="eg-button" disabled={disabled} onClick={onCheck}>检查点表</button></div>;
  const warnings=summarizePointFileWarnings(report.items);
  return <div className="pf-issues">
    {report.issueCount>0&&<>
      <h3>检查未通过，需处理 {report.issueCount} 项问题</h3>
      <ol>{report.issues.map((issue,i)=><li key={i}>
        {issue.sheetName&&issue.sheetName+' · '}{issue.row>0&&'第 '+issue.row+' 行 · '}{issue.message}
        {adviceForIssue(issue)&&<small>{adviceForIssue(issue)}</small>}
      </li>)}</ol>
      {report.issueCount>report.issues.length&&<p>仅显示前 {report.issues.length} 项问题。</p>}
    </>}
    {!!warnings.length&&<><h3><WarningCircle size={19} aria-hidden="true"/>以下提示不影响继续导入</h3><ul>{warnings.map((message,i)=><li key={i}>{message}</li>)}</ul></>}
    {!problemCount(report)&&<p>点表检查通过，没有待核对项。</p>}
  </div>;
}

export function PointFileDialog({client,channelId,file,initialTab,report,evidence,disabled,onApply,onCheck,onClose,adviceForIssue}){
  const [tab,setTab]=useState(initialTab),[previewOpened,setOpened]=useState(initialTab==='preview');
  const [dirty,setDirty]=useState(false),[discard,setDiscard]=useState(false);
  const [applied,setApplied]=useState(false);
  const close=()=>dirty?setDiscard(true):onClose();
  const tabs=[['preview','点表预览',Table],['issues','待核对项',WarningCircle],['review','单位与地址',SlidersHorizontal]];
  const buttons=useRef([]);
  function select(key){
    if(key==='preview')setOpened(true);
    setTab(key);
  }
  return <>
    <Dialog title={<><Table weight="duotone" size={24} aria-hidden="true"/>查看点表<span title={file.name}>{file.name}</span></>} wide className={'pf-dialog'+(tab==='issues'?' pf-show-issues':'')} onClose={close} busy={disabled}
      footer={tab!=='preview'&&<>
        {dirty&&<span className="pf-note">单位与地址有未应用的修改</span>}
        {!dirty&&applied&&report&&<span role="status" className="pf-note">{report.issueCount?'已应用设置，请处理检查问题。':'已应用设置并完成检查。'}</span>}
        <button type="button" className="eg-button" disabled={disabled} onClick={close}>返回</button>
        {tab==='review'&&onApply&&<button type="submit" form="pf-review" className="eg-button primary" disabled={disabled||!dirty}>应用并重新检查</button>}
      </>}>
      <div className="pf-tabs" role="tablist" aria-label="查看点表">
        {tabs.map(([key,label,Icon],i)=><button type="button" role="tab" key={key} ref={node=>{buttons.current[i]=node;}}
          id={'pf-tab-'+key} aria-selected={tab===key} aria-controls={'pf-panel-'+key} tabIndex={tab===key?0:-1}
          onKeyDown={event=>{
            if(!['ArrowRight','ArrowLeft'].includes(event.key))return;
            event.preventDefault();
            const next=(i+(event.key==='ArrowRight'?1:tabs.length-1))%tabs.length;
            select(tabs[next][0]);buttons.current[next].focus();
          }} onClick={()=>select(key)}><Icon size={18} aria-hidden="true"/>{label}
            {key==='issues'&&problemCount(report)>0&&<span className="pf-count">{problemCount(report)}</span>}</button>)}
      </div>
      <div role="tabpanel" aria-labelledby="pf-tab-preview" id="pf-panel-preview" hidden={tab!=='preview'}>
        {previewOpened&&<PointPreview {...{client,channelId,file,close,disabled}}/>}
      </div>
      <div role="tabpanel" aria-labelledby="pf-tab-issues" id="pf-panel-issues" hidden={tab!=='issues'}>
        <PointIssues {...{report,adviceForIssue,onCheck,disabled}}/>
      </div>
      <div role="tabpanel" aria-labelledby="pf-tab-review" id="pf-panel-review" hidden={tab!=='review'}>
        <PointFileReview {...{file,evidence,disabled,onCheck}} readOnly={!onApply} onDirty={setDirty}
          onApply={reviews=>{setApplied(true);onApply(reviews);}}/>
      </div>
    </Dialog>
    {discard&&<Dialog title="放弃未应用的修改？" onClose={()=>setDiscard(false)} footer={<>
      <button type="button" className="eg-button" onClick={()=>setDiscard(false)}>继续核对</button>
      <button type="button" className="eg-button" onClick={onClose}>放弃修改</button>
    </>}><p>只放弃本次未应用的单位与地址修改，点表和通道信息会保留。</p></Dialog>}
  </>;
}
