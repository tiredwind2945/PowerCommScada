import React,{useCallback,useEffect,useId,useMemo,useRef,useState} from 'react';
import {Dialog,EmptyState,Field} from '../../shared/ui/engineering-ui.jsx';
import {createLocalControlRequest} from '../forwarding/local-control-http.mjs';
import {createLocalForwardClient} from '../project/local-forward-client.mjs';
import {PointEditorContainer} from './PointMaintenanceLayout.jsx';
import './local-acquisition-control.css';

const endpoint='/api/forward-local/v1/control-targets';
const hex=/^[a-f0-9]{64}$/;
const id=/^[A-Za-z0-9][A-Za-z0-9_.:-]{0,63}$/;
const positive=/^[1-9][0-9]{0,19}$/;
const labels={open:'分闸',close:'合闸',setpoint:'短浮点设定'};
const empty={targetId:'',equipmentId:'',pointId:'',ioa:'',minimum:'',maximum:'',step:'',feedbackPointId:'',tolerance:''};
const labelFor=(row,points)=>points.find(p=>p.id===row)?.name||row;
const selectedOptions=(points,selected='')=>!selected||points.some(p=>p.id===selected)?points:[...points,{id:selected,name:selected}];
const validTarget=t=>id.test(t?.targetId||'')&&id.test(t.channelId||'')&&id.test(t.pointId||'')&&id.test(t.equipmentId||'')
  &&Object.hasOwn(labels,t.action)&&Number.isInteger(t.ca)&&t.ca>=1&&t.ca<=65535&&Number.isInteger(t.ioa)&&t.ioa>=0&&t.ioa<=16777215
  &&typeof t.editable==='boolean'
  &&(t.action!=='setpoint'||['unit','minimum','maximum','step','feedbackPointId','tolerance'].every(key=>typeof t[key]==='string'));
function checkedCatalog(data){
  if(data?.schemaVersion!==1||typeof data.available!=='boolean'||typeof data.stale!=='boolean'||typeof data.editable!=='boolean'
      ||typeof data.catalogSha256!=='string'||data.catalogSha256!==''&&!hex.test(data.catalogSha256)
      ||data.available&&(!positive.test(data.acquisitionGeneration)||!hex.test(data.acquisitionSha256))
      ||!Array.isArray(data.targets)||data.targets.length>256||!data.targets.every(validTarget)
      ||new Set(data.targets.map(t=>t.targetId)).size!==data.targets.length)
    throw Error('控制点目录响应无法核验，请重新读取。');
  return data;
}
export function LocalAcquisitionControlPoints({context,channelId,kind,onPendingChange}){
  const analog=kind==='setpoint',label=analog?'遥调':'遥控';
  const request=useMemo(()=>createLocalControlRequest({endpoint,csrfToken:context.csrfToken}),[context.csrfToken]);
  const local=useMemo(()=>createLocalForwardClient({csrfToken:context.csrfToken}),[context.csrfToken]);
  const [catalog,setCatalog]=useState(null),[channel,setChannel]=useState(null),[editor,setEditor]=useState(null),[remove,setRemove]=useState(null);
  const [working,setWorking]=useState(false),[blocked,setBlocked]=useState(false),[feedback,setFeedback]=useState(''),[notice,setNotice]=useState('');
  const [choices,setChoices]=useState([]),[search,setSearch]=useState(''),[appliedSearch,setAppliedSearch]=useState('');
  const task=useRef(null),formId=useId(),searchId=useId();
  const pending=!!editor||!!remove||working;
  useEffect(()=>{onPendingChange?.(pending);return()=>onPendingChange?.(false);},[onPendingChange,pending]);
  const refresh=useCallback(async()=>{
    if(task.current||!channelId)return;
    const abort=new AbortController();task.current=abort;setWorking(true);setFeedback('');
    try{
      const [cfg,dir]=await Promise.all([request('',undefined,abort.signal).then(checkedCatalog),local.directory(abort.signal)]);
      if(abort.signal.aborted)return;
      if(dir.generation!==cfg.acquisitionGeneration||cfg.available&&dir.sha256!==cfg.acquisitionSha256)throw Error('采集配置已变化，请重新读取。');
      setCatalog(cfg);setChannel(dir.configuration.channels.find(c=>c.id===channelId)??null);
      setEditor(null);setRemove(null);setBlocked(false);
    }catch(error){if(!abort.signal.aborted){setCatalog(null);setBlocked(true);setFeedback(error.message);}}
    finally{if(task.current===abort){task.current=null;setWorking(false);}}
  },[request,local,channelId]);
  useEffect(()=>{
    setCatalog(null);setChannel(null);setEditor(null);setRemove(null);setNotice('');setChoices([]);
    void refresh();
    return()=>{task.current?.abort();task.current=null;};
  },[refresh,context.epoch]);
  const eligible=channel?.protocol==='iec104'&&channel.enabled!==false;
  const editable=!!(catalog?.editable&&context.editable&&eligible&&!blocked);
  const visible=(catalog?.targets??[]).filter(row=>row.channelId===channelId&&(row.action==='setpoint')===analog);
  const loadChoices=!!editor;
  useEffect(()=>{
    setChoices([]);
    if(!loadChoices||!catalog?.available||!channelId)return;
    const abort=new AbortController();
    const args={generation:catalog.acquisitionGeneration,sha256:catalog.acquisitionSha256,channelId,limit:'50',
      pointType:analog?'analog':'single_point',q:appliedSearch,searchFields:'nameId'};
    void local.catalog(args,abort.signal).then(response=>{
      if(abort.signal.aborted)return;
      if(response.generation!==args.generation||response.sha256!==args.sha256||!Array.isArray(response.catalog?.points)
          ||response.catalog.points.length>50)throw Error('采集点已变化，请重新读取。');
      setChoices(response.catalog.points.filter(p=>p.channelId===channelId&&p.enabled!==false&&id.test(p.id)));
    }).catch(error=>{if(!abort.signal.aborted)setFeedback(error.message);});
    return()=>abort.abort();
  },[loadChoices,channelId,catalog,appliedSearch,analog,local]);
  function edit(row){
    setSearch('');setAppliedSearch('');setNotice('');setFeedback('');
    setEditor(row?{...row}:{...empty,action:analog?'setpoint':'close'});
  }
  const patch=values=>setEditor(row=>row?{...row,...values}:null);
  async function write(part,extra){
    if(!editable||task.current)return;
    const abort=new AbortController();task.current=abort;setWorking(true);setFeedback('');setNotice('');
    try{
      const result=checkedCatalog(await request(part,{schemaVersion:1,acquisitionSha256:catalog.acquisitionSha256,
        expectedCatalogSha256:catalog.catalogSha256,...extra},abort.signal));
      if(abort.signal.aborted)return;
      if(!result.available||result.acquisitionSha256!==catalog.acquisitionSha256||result.catalogSha256===catalog.catalogSha256){
        setBlocked(true);throw Error('保存结果无法核验，请重新读取。');
      }
      setCatalog(result);setEditor(null);setRemove(null);
      setNotice(part==='/remove'?'控制点已删除。':'采集侧控制点已保存，可在转发点维护中选择。未下发命令。');
    }catch(error){
      if(!abort.signal.aborted){
        if(error.unknown||error.status===409){setBlocked(true);setRemove(null);}
        setFeedback(error.unknown?'保存结果待核验。请重新读取控制点，不要重复保存。':error.message);
      }
    }finally{if(task.current===abort){task.current=null;setWorking(false);}}
  }
  function submit(event){
    event.preventDefault();
    const {targetId,equipmentId,pointId,action,ioa,minimum,maximum,step,feedbackPointId,tolerance}=editor;
    if(!/^[0-9]+$/.test(String(ioa))||Number(ioa)<1||Number(ioa)>16777215){setFeedback('命令 IOA 必须是 1 到 16777215 的整数。');return;}
    if(!id.test(equipmentId)||!id.test(pointId)||analog&&(!id.test(feedbackPointId)||feedbackPointId===pointId)){
      setFeedback('请选择有效关联点。遥调的反馈点必须是另一个遥测点。');return;
    }
    void write('/save',{target:{targetId,equipmentId,pointId,action,ioa:Number(ioa),channelId,
      ...(analog?{minimum,maximum,step,feedbackPointId,tolerance}:{})}});
  }
  if(!channelId)return <EmptyState title="请先选择采集通道"/>;
  return <section className="lac-config" aria-label={'采集'+label+'点'}>
    <div className="lac-tools">
      <strong>{channel?.name??channelId} · {label}{eligible?' · CA '+channel.commonAddress:''}</strong>
      <button type="button" className="eg-button" disabled={working||!!remove||!!editor&&!blocked} onClick={()=>void refresh()}>重新读取</button>
      <button type="button" className="eg-button primary" disabled={!editable||working||!!editor||!!remove} onClick={()=>edit()}>添加{label}点</button>
    </div>
    <p className="lac-note">此处维护下游{label}点。上级命令点号请到「转发点维护」配置；保存不下发命令。</p>
    {feedback&&!editor&&<p role="alert" className="lac-error">{feedback}</p>}
    {notice&&<p role="status">{notice}</p>}
    {catalog?.stale&&<EmptyState title="目录与当前采集配置不一致">当前控制点不会自动重新绑定。请先核对已有下游点配置。</EmptyState>}
    {catalog&&!eligible&&channel&&<EmptyState title="当前通道不支持控制点维护">请选择已启用的 IEC 104 采集通道。</EmptyState>}
    {catalog?.available&&eligible&&(visible.length?<div className="eg-table-wrap lac-table">
      <table className="eg-data-table"><thead><tr><th>命令 IOA</th><th>动作</th><th>关联采集点</th><th>设备标识</th>
      {analog&&<><th>量程 / 单位</th><th>反馈点</th></>}<th>操作</th></tr></thead><tbody>
        {visible.map(row=><tr key={row.targetId} className={editor?.targetId===row.targetId?'selected':undefined}><td>{row.ioa}</td><td>{labels[row.action]}</td><td>{labelFor(row.pointId,choices)}</td><td>{row.equipmentId}</td>
          {analog&&<><td>{row.minimum} ～ {row.maximum} {row.unit}</td><td>{labelFor(row.feedbackPointId,choices)}</td></>}
          <td>{row.editable?<><button type="button" className="ps-point-action" disabled={!editable||working||!!editor||!!remove} onClick={()=>edit(row)}>编辑</button>
            <button type="button" className="ps-point-action" disabled={!editable||working||!!editor||!!remove} onClick={()=>setRemove(row)}>删除</button></>:<span>仅查看</span>}</td>
        </tr>)}</tbody></table></div>:<EmptyState title={'暂无'+label+'点'}/>)}
    {editor&&<PointEditorContainer drawer title={`${editor.targetId?'编辑':'添加'}${label}点`} busy={working}
      onClose={()=>{if(!working)setEditor(null);}} footer={<>
        <button type="button" className="eg-button" disabled={working} onClick={()=>setEditor(null)}>取消</button>
        <button type="submit" form={formId} className="eg-button primary" disabled={!editable||working}>保存{label}点</button>
      </>}>
      <form id={formId} className="ps-compact-point-editor" onSubmit={submit} aria-label={label+'点配置'}>
      <div className="lac-search"><label htmlFor={searchId}>查找关联采集点</label>
        <input id={searchId} type="search" maxLength={128} value={search} disabled={working} onChange={e=>setSearch(e.target.value)}
          onKeyDown={e=>{if(e.key==='Enter'){e.preventDefault();setAppliedSearch(search.trim());}}}/>
        <button type="button" className="eg-button" disabled={working} onClick={()=>setAppliedSearch(search.trim())}>搜索</button></div>
      <div className="lac-fields">
        <Field standard label="命令 IOA"><input type="number" required min="1" max="16777215" value={editor.ioa} disabled={working} onChange={e=>patch({ioa:e.target.value})}/></Field>
        {!analog&&<Field standard label="遥控动作"><select value={editor.action} disabled={working||!!editor.targetId}
          onChange={e=>patch({action:e.target.value})}><option value="close">合闸</option><option value="open">分闸</option></select></Field>}
        <Field standard label={analog?'关联的遥测点':'关联的单点遥信'}><select value={editor.pointId} required disabled={working||!!editor.targetId}
          onChange={e=>patch({pointId:e.target.value,equipmentId:editor.equipmentId||e.target.value})}><option value="">请选择采集点</option>
          {selectedOptions(choices,editor.pointId).map(p=><option key={p.id} value={p.id}>{p.name} · {p.id}</option>)}</select></Field>
        <Field standard label="设备标识"><input required maxLength={64} value={editor.equipmentId} disabled={working||!!editor.targetId}
          onChange={e=>patch({equipmentId:e.target.value})}/></Field>
        {analog&&<>
          <Field standard label="独立反馈遥测点"><select required value={editor.feedbackPointId} disabled={working}
            onChange={e=>patch({feedbackPointId:e.target.value})}><option value="">请选择另一个同单位遥测点</option>
            {selectedOptions(choices,editor.feedbackPointId).filter(p=>p.id!==editor.pointId).map(p=><option key={p.id} value={p.id}>{p.name} · {p.id}</option>)}</select></Field>
          {[['minimum','最小值',true],['maximum','最大值',true],['step','步长（可选）',false],['tolerance','反馈允许偏差',true]].map(([key,text,required])=>
            <Field key={key} standard label={text}><input required={required} inputMode="decimal" maxLength={64} value={editor[key]} disabled={working}
              onChange={e=>patch({[key]:e.target.value})}/></Field>)}
        </>}
      </div>
      {feedback&&<p role="alert" className="lac-error">{feedback}</p>}
      {blocked&&<button type="button" className="eg-button" disabled={working} onClick={()=>void refresh()}>重新读取</button>}
      </form>
    </PointEditorContainer>}
    {remove&&<Dialog title={'删除'+label+'点'} onClose={()=>{if(!working)setRemove(null);}} busy={working}
      footer={<><button type="button" disabled={working} onClick={()=>setRemove(null)}>取消</button>
      <button type="button" className="eg-button danger" disabled={!editable||working}
        onClick={()=>void write('/remove',{targetId:remove.targetId})}>确认删除</button></>}>
      <p>删除命令 IOA {remove.ioa} 的{label}点配置？原采集关联点保持不变。</p>
    </Dialog>}
  </section>;
}
