import {fitsForwardControlPoints,forwardControlPointCapacityIssue,maxForwardControlEditOperations} from '../forwarding/control-capacity.mjs';
import React,{useCallback,useEffect,useId,useMemo,useRef,useState} from 'react';
import {Dialog,Field} from '../../shared/ui/engineering-ui.jsx';
import {createLocalControlRequest} from '../forwarding/local-control-http.mjs';
import {createLocalForwardClient} from '../project/local-forward-client.mjs';
import {numberedOption,optionNumbers} from './numbered-options.mjs';
import {PointPasteDialog} from './PointPasteDialog.jsx';
import {checkPasteConflict,controlPasteFields,controlPastePrompt} from './acquisition-control-paste.mjs';
import {CommandPointAddressField} from './CommandPointAddressField.jsx';
import {checkedLocalControlCatalog,downstreamModes,labels,listStagedTargets,localControlTargetsEndpoint as endpoint} from './local-control-point-stage.mjs';
import {AcquisitionControlPointList} from './AcquisitionControlPointList.jsx';
import {PointEditorContainer} from './PointMaintenanceLayout.jsx';
import {Iec104ModeDialog} from './Iec104ChannelMode.jsx';
import './local-acquisition-control.css';

const id=/^[A-Za-z0-9][A-Za-z0-9_.:-]{0,63}$/;
const empty={targetId:'',equipmentId:'',pointId:'',ioa:'',minimum:'',maximum:'',step:'',feedbackPointId:'',tolerance:''};
const selectedOptions=(points,selected='',name='')=>!selected||points.some(p=>p.id===selected)?points:[...points,{id:selected,name:name||''}];
export function LocalAcquisitionControlPoints({context,channelId,kind,onPendingChange,tabs,typePanel}){
  const analog=kind==='setpoint',label=analog?'遥调':'遥控';
  const request=useMemo(()=>createLocalControlRequest({endpoint,csrfToken:context.csrfToken}),[context.csrfToken]);
  const local=useMemo(()=>createLocalForwardClient({csrfToken:context.csrfToken}),[context.csrfToken]);
  const [catalog,setCatalog]=useState(null),[channel,setChannel]=useState(null),[editor,setEditor]=useState(null),[remove,setRemove]=useState(null);
  const [modeEdit,setModeEdit]=useState(null);
  const [paste,setPaste]=useState(null);
  const [working,setWorking]=useState(false),[blocked,setBlocked]=useState(false),[feedback,setFeedback]=useState('');
  const [query,setQuery]=useState(''),[filter,setFilter]=useState(''),[page,setPage]=useState(1),[pageSize,setPageSize]=useState(50);
  const stage=context.controlPointStage;
  const [choices,setChoices]=useState([]),[search,setSearch]=useState(''),[appliedSearch,setAppliedSearch]=useState('');
  const task=useRef(null),seenRefresh=useRef(context.refreshVersion),formId=useId(),searchId=useId();
  const pending=!!editor||!!remove||!!paste||!!modeEdit||working;
  useEffect(()=>{onPendingChange?.(pending);return()=>onPendingChange?.(false);},[onPendingChange,pending]);
  const refresh=useCallback(async()=>{
    if(task.current||!channelId)return;
    const abort=new AbortController();task.current=abort;setWorking(true);setFeedback('');
    try{
      const [cfg,dir]=await Promise.all([request('',undefined,abort.signal).then(checkedLocalControlCatalog),local.directory(abort.signal)]);
      if(abort.signal.aborted)return;
      if(dir.generation!==cfg.acquisitionGeneration||cfg.available&&dir.sha256!==cfg.acquisitionSha256)throw Error('采集配置已变化，请重新读取。');
      setCatalog(cfg);setChannel(dir.configuration.channels.find(c=>c.id===channelId)??null);
      setEditor(null);setRemove(null);setBlocked(false);
    }catch(error){if(!abort.signal.aborted){setCatalog(null);setBlocked(true);setFeedback(error.message);}}
    finally{if(task.current===abort){task.current=null;setWorking(false);}}
  },[request,local,channelId]);
  useEffect(()=>{
    setCatalog(null);setChannel(null);setPaste(null);setModeEdit(null);setEditor(null);setRemove(null);setChoices([]);setQuery('');setFilter('');setPage(1);
    void refresh();
    return()=>{task.current?.abort();task.current=null;};
  },[refresh,context.epoch]);
  useEffect(()=>{
    if(seenRefresh.current===context.refreshVersion)return;
    seenRefresh.current=context.refreshVersion;
    void refresh();
  },[refresh,context.refreshVersion]);
  const eligible=channel?.protocol==='iec104'&&channel.enabled!==false;
  const baseline=stage?.current.catalog;
  const conflicted=!!(baseline&&catalog&&(baseline.catalogSha256!==catalog.catalogSha256||baseline.acquisitionSha256!==catalog.acquisitionSha256));
  const modePending=stage?.current.operations.find(op=>op.action==='channelMode');
  const editable=!!(!modePending&&stage&&catalog?.editable&&context.editable&&eligible&&!blocked&&!conflicted);
  const channelRows=listStagedTargets(catalog,conflicted?[]:stage?.current.operations).filter(row=>row.channelId===channelId);
  const rows=channelRows.filter(row=>(row.action==='setpoint')===analog);
  const modeForPoint=row=>row.downstreamMode||'selectBeforeExecute';
  const savedModes=catalog?.channelModes||{};
  const explicitMode=modePending?.channelMode.channelId===channelId?modePending.channelMode.mode:
    Object.hasOwn(savedModes,channelId)?savedModes[channelId]:undefined;
  const currentMode=explicitMode?downstreamModes[explicitMode]:channelRows.some(row=>modeForPoint(row)==='direct')
    ?'沿用原点位设置':'预置后执行';
  const modeAffected=modeEdit?channelRows.filter(row=>modeForPoint(row)!==modeEdit.mode):[];
  const canEditMode=editable&&!pending&&!stage?.current.operations.length;
  function saveMode(){
    if(!modeEdit?.confirmed||!editable||working||stage.current.operations.length||modeEdit.catalog!==catalog
      ||modeAffected.some(row=>!row.editable)||modeEdit.mode===explicitMode)return;
    stage.current.catalog=catalog;
    stage.current.operations=[{action:'channelMode',key:'channel-mode-'+channelId,channelMode:{channelId,mode:modeEdit.mode}}];
    stage.current.onChange();setModeEdit(null);setFeedback('已暂存本通道执行方式，保存前不会改变运行配置。');
  }
  const filtered=rows.filter(row=>[row.pointName,row.feedbackPointName,row.pointId,row.ioa].some(v=>String(v??'').toLowerCase().includes(filter.toLowerCase())));
  const totalPages=Math.max(1,Math.ceil(filtered.length/pageSize)),currentPage=Math.min(page,totalPages);
  const visible=filtered.slice((currentPage-1)*pageSize,currentPage*pageSize);
  const loadChoices=!!editor;
  const choiceNumbers=optionNumbers(choices);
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
  function edit(row,afterTargetId=''){
    setSearch('');setAppliedSearch('');setFeedback('');
    setEditor(row?{...row}:{...empty,afterTargetId,action:analog?'setpoint':'close'});
  }
  const patch=values=>setEditor(row=>row?{...row,...values}:null);
  function queue(key,operation){
    if(!editable||working)return false;
    const pending=stage.current;
    const index=pending.operations.findIndex(op=>op.key===key);
    let next=[...pending.operations];
    if(operation.action==='remove'&&index>=0&&!next[index].target?.targetId&&next[index].action==='save')
      next.splice(index,1);
    else if(index>=0)next[index]=operation;
    else next.push(operation);
    if(next.length>maxForwardControlEditOperations){setFeedback(`本次最多修改 ${maxForwardControlEditOperations} 条，请先保存。`);return false;}
    if(!fitsForwardControlPoints(listStagedTargets(catalog,next))){setFeedback(forwardControlPointCapacityIssue);return false;}
    pending.catalog=next.length?(pending.catalog??catalog):null;
    pending.operations=next;pending.onChange();
    return true;
  }
  function submit(event){
    event.preventDefault();
    const {targetId,pointId,action,ioa,minimum,maximum,step,feedbackPointId,tolerance,afterTargetId}=editor;
    const existing=targetId?stage.current.operations.find(op=>op.key===targetId):null;
    const savedId=existing?.target?.targetId??targetId;
    const equipmentId=editor.equipmentId||pointId;
    if(!/^[0-9]+$/.test(String(ioa))||Number(ioa)<1||Number(ioa)>16777215){setFeedback('请从设备命令点表选一个有效点号。');return;}
    if(!id.test(equipmentId)||!id.test(pointId)||analog&&(!id.test(feedbackPointId)||feedbackPointId===pointId)){
      setFeedback('请选择有效关联点；遥调还需要一个不同的同单位反馈点。');return;
    }
    if(rows.some(row=>row.targetId!==targetId&&row.ioa===Number(ioa)&&
      (row.action===action||row.pointId!==pointId||row.equipmentId!==equipmentId))){
      setFeedback('该命令点号已被其他点使用。请核对设备命令点表。');return;
    }
    const key=targetId||'pending-'+crypto.randomUUID();
    const anchor=existing?.target?.afterTargetId||afterTargetId;
    const target={targetId:savedId,equipmentId,pointId,action,ioa:Number(ioa),channelId,
      ...(anchor?{afterTargetId:anchor}:{}),...(analog?{minimum,maximum,step,feedbackPointId,tolerance}:{})};
    const point=choices.find(p=>p.id===pointId),feedbackPoint=choices.find(p=>p.id===feedbackPointId);
    const view={...target,targetId:key,ca:channel.commonAddress,editable:true,downstreamMode:editor.downstreamMode||explicitMode||'selectBeforeExecute',
      pointName:point?.name||editor.pointName,feedbackPointName:feedbackPoint?.name||editor.feedbackPointName,
      unit:point?.unit||editor.unit||''};
    if(queue(key,{action:'save',key,target,view})){setEditor(null);setFeedback('');}
  }
  async function reviewPaste(text){
    if(!editable||!paste||task.current)throw Error('当前目录不可修改，请重新读取。');
    const baseline=stage.current.operations, all=listStagedTargets(catalog,baseline),
      fields=controlPasteFields(text,analog), occupied=all.filter(row=>row.channelId===channelId);
    if(baseline.length+fields.length>maxForwardControlEditOperations)
      throw Error(`本次最多修改 ${maxForwardControlEditOperations} 条，请先保存。`);
    if(paste.afterTargetId&&!occupied.some(row=>row.targetId===paste.afterTargetId))
      throw Error('插入参考点已变化，请重新选择。');
    const abort=new AbortController();task.current=abort;setWorking(true);
    try{
      const arrivals=new Map(), result=[];
      const args={generation:catalog.acquisitionGeneration,sha256:catalog.acquisitionSha256,channelId,limit:'100',
        pointType:analog?'analog':'single_point',searchFields:'nameId'};
      async function find(name,line){
        if(arrivals.has(name))return arrivals.get(name);
        const exact=[],seen=new Set();
        let total;
        for(let index=1;index<=20;index++){
          const response=await local.catalog({...args,q:name,pageNumber:String(index)},abort.signal), page=response.catalog;
          abort.signal.throwIfAborted();
          if(response.generation!==args.generation||response.sha256!==args.sha256||!page||!Number.isSafeInteger(page.count)
            ||page.count<0||page.count>2000||page.pageNumber!==index||total!==undefined&&total!==page.count
            ||!Array.isArray(page.points)||page.points.length!==Math.min(100,Math.max(0,page.count-100*(index-1))))
            throw Error(`第 ${line} 行：无法核实当前通道完整的名称匹配，请缩小范围或重新读取。`);
          total=page.count;
          for(const point of page.points){
            if(seen.has(point.id)||point.channelId!==channelId||point.type!==args.pointType||!id.test(point.id))
              throw Error('采集目录响应无法核验，请重新读取。');
            seen.add(point.id);
            if(point.name===name)exact.push(point);
          }
          if(exact.length>1||index*100>=total)break;
        }
        if(exact.length!==1||exact[0].enabled===false)
          throw Error(`第 ${line} 行：本通道没有唯一且启用的同类点“${name}”。`);
        arrivals.set(name,exact[0]);
        return exact[0];
      }
      for(const row of fields){
        const point=await find(row.name,row.line);
        const partner=analog?await find(row.feedbackName,row.line):null;
        if(analog&&(point.id===partner.id||!point.unit?.trim()||point.unit!==partner.unit))
          throw Error(`第 ${row.line} 行：反馈点必须是本通道另一个同单位遥测点。`);
        const key='pending-'+crypto.randomUUID();
        const target={targetId:'',equipmentId:point.id,pointId:point.id,action:row.action,ioa:Number(row.ioa),channelId,
          ...(paste.afterTargetId?{afterTargetId:paste.afterTargetId}:{}),
          ...(analog?{minimum:row.minimum,maximum:row.maximum,step:row.step,feedbackPointId:partner.id,tolerance:row.tolerance}:{})};
        const view={...target,targetId:key,ca:channel.commonAddress,editable:true,downstreamMode:editor.downstreamMode||explicitMode||'selectBeforeExecute',pointName:point.name,feedbackPointName:partner?.name,unit:point.unit||''};
        checkPasteConflict(occupied,target,t=>t.ioa,row.line);
        occupied.push(view);
        result.push({name:row.name,detail:`${labels[row.action]} / ${row.ioa}${partner?` / 反馈：${partner.name} / ${row.minimum}～${row.maximum}（步长 ${row.step}，允许偏差 ${row.tolerance}）`:''}`,
          operation:{action:'save',key,target,view},baseline,catalog});
      }
      if(!fitsForwardControlPoints([...all,...result.map(row=>row.operation.view)]))throw Error(forwardControlPointCapacityIssue);
      return result;
    }finally{if(task.current===abort){task.current=null;setWorking(false);}}
  }
  async function applyPaste(rows){
    if(!editable||!paste||task.current||rows.some(row=>row.baseline!==stage.current.operations||row.catalog!==catalog))
      throw Error('待保存配置已变化，请重新预览。');
    const pending=stage.current, operations=rows.map(row=>row.operation);
    // Each server insert uses the same saved anchor, so reverse the staged operations.
    if(paste.afterTargetId)operations.reverse();
    pending.catalog=pending.catalog??catalog;
    pending.operations=[...pending.operations,...operations];
    pending.onChange();
    setFeedback('');
  }
  const available=!!(channelId&&catalog?.available&&eligible);
  const localLocked=working||!!editor||!!remove||!!paste||!!modeEdit;
  const tableRows=available?visible.map((row,index)=>{
    const showEdit=!!stage&&row.editable,saved=catalog.targets.some(t=>t.targetId===row.targetId);
    const name=row.pointName||row.pointId,address=`${row.ca} / ${row.ioa}`;
    const staged=!saved||!!stage?.current.operations.some(op=>op.key===row.targetId||
      op.action==='channelMode'&&op.channelMode.channelId===channelId);
    return {id:row.targetId,sequence:(currentPage-1)*pageSize+index+1,selected:editor?.targetId===row.targetId,
      name,device:channel?.name||'',identity:`点位 ID：${row.pointId}`,action:labels[row.action],
      address,addressTitle:`公共地址 / IOA：${address}`,mode:downstreamModes[modeForPoint(row)],
      range:analog?`${row.minimum} ～ ${row.maximum} ${row.unit}`:undefined,
      feedback:row.feedbackPointName||row.feedbackPointId,feedbackId:row.feedbackPointId,
      status:staged?'待保存':'已保存',actionNote:row.editable?undefined:'仅查看',
      editDisabled:!editable||localLocked,insertDisabled:!editable||localLocked,
      onEdit:showEdit?()=>edit(row):undefined,onRemove:showEdit?()=>setRemove(row):undefined,
      onInsert:showEdit&&saved?()=>edit(null,row.targetId):undefined,
      onPasteInsert:showEdit&&saved?()=>setPaste({afterTargetId:row.targetId}):undefined};
  }):[];
  const emptyState=!channelId?{title:'请先选择采集通道'}:catalog?.stale
    ?{title:'目录与当前采集配置不一致',detail:'当前控制点不会自动重新绑定。请根据当前采集版本复核已有控制点，不能直接操作旧绑定。'}
    :catalog&&!eligible&&channel?{title:'当前通道不支持控制点维护',detail:'请选择已启用的 IEC 104 采集通道。'}
    :working&&!catalog?{title:'正在读取点表'}:!available
    ?{title:'点表尚未读取',onRetry:blocked&&!localLocked?refresh:undefined}
    :{title:filter?'未找到匹配点':'暂无'+label+'点',detail:filter?'调整搜索条件后重试。':editable?'可以添加点。':undefined};
  return <AcquisitionControlPointList tabs={tabs} typePanel={typePanel} kind={kind}
    modeStatus={eligible&&catalog?.available?{label:'设备执行',value:currentMode,
      pending:modePending?.channelMode.channelId===channelId,disabled:!canEditMode,
      onEdit:stage?()=>setModeEdit({catalog,mode:explicitMode||'selectBeforeExecute',confirmed:false}):undefined}:undefined}
    search={query} onSearchChange={setQuery} onSearch={()=>{setFilter(query.trim());setPage(1);}}
    locked={localLocked} rows={tableRows} showActions={!!stage}
    onAdd={stage?()=>edit():undefined} onPaste={stage?()=>setPaste({}):undefined}
    addDisabled={!editable} pasteDisabled={!editable}
    empty={emptyState}
    pagination={available?{pageNumber:currentPage,pageSize,totalCount:filtered.length,totalPages,loading:working,
      disabled:localLocked,onPage:value=>setPage(value==='last'?totalPages:value),onPageSize:value=>{setPageSize(value);setPage(1);}}:undefined}
    footnote={(feedback&&!editor||conflicted||catalog?.stale)&&<>
      {feedback&&!editor&&<p role="alert" className="eg-inline-alert">{feedback}</p>}
      {conflicted&&<p role="alert">已保存目录发生变化。请先放弃本次未保存的修改，再重新读取。</p>}
      {catalog?.stale&&Array.isArray(catalog.reviewReferences)&&<ul>{catalog.reviewReferences.filter(row=>row.channelId===channelId&&(row.action==='setpoint')===analog)
        .map((row,index)=><li key={index}>{labels[row.action]||'控制点'} · 设备命令点号 {row.ioa}</li>)}</ul>}
    </>}>
    {modeEdit&&<Iec104ModeDialog title="设置设备执行方式" label="设备执行方式" mode={modeEdit.mode}
      onChange={mode=>setModeEdit({...modeEdit,mode,confirmed:false})} onClose={()=>setModeEdit(null)} onApply={saveMode}
      disabled={!editable||!modeEdit.confirmed||modeEdit.mode===explicitMode||modeAffected.some(row=>!row.editable)}
      rows={modeAffected.map(row=>({key:row.targetId,name:row.pointName||row.pointId,action:labels[row.action],address:row.ioa,readOnly:!row.editable}))}
      warning="已被转发配置引用的点不能原地切换。保存不下发命令；已运行的控制实例需经授权重新加载。"
      confirmed={modeEdit.confirmed} onConfirm={confirmed=>setModeEdit({...modeEdit,confirmed})}/>}
    {paste&&<PointPasteDialog title={paste.afterTargetId?'粘贴插入'+label+'点':'粘贴新增'+label+'点'}
      prompt={controlPastePrompt(analog)} busy={working} onClose={()=>setPaste(null)} review={reviewPaste} onApply={applyPaste}/>}
    {editor&&<PointEditorContainer drawer title={`${editor.targetId?'编辑':editor.afterTargetId?'插入':'添加'}${label}点`} busy={working}
      onClose={()=>{if(!working)setEditor(null);}} footer={<>
        <button type="button" className="eg-button" disabled={working} onClick={()=>setEditor(null)}>取消</button>
        <button type="submit" form={formId} className="eg-button primary" disabled={!editable||working}>确认</button>
      </>}>
      <form id={formId} className="ps-compact-point-editor" onSubmit={submit} aria-label={label+'点配置'}>
      {editor.afterTargetId&&<p>插在所选点之后，列表序号顺延，已有设备命令点号不变。</p>}
      <div className="lac-search"><label htmlFor={searchId}>查找关联采集点</label>
        <input id={searchId} type="search" maxLength={128} value={search} disabled={working} onChange={e=>setSearch(e.target.value)}
          onKeyDown={e=>{if(e.key==='Enter'){e.preventDefault();setAppliedSearch(search.trim());}}}/>
        <button type="button" className="eg-button" disabled={working} onClick={()=>setAppliedSearch(search.trim())}>搜索</button></div>
      <div className="lac-fields">
        <CommandPointAddressField value={editor.ioa} disabled={working} onChange={ioa=>patch({ioa})}/>
        {!analog&&<Field standard label="遥控动作"><select value={editor.action} disabled={working||!!editor.targetId}
          onChange={e=>patch({action:e.target.value})}><option value="close">合闸</option><option value="open">分闸</option></select></Field>}
        <Field standard label={analog?'关联的遥测点':'关联的单点遥信'}><select value={editor.pointId} required disabled={working||!!editor.targetId}
          onChange={e=>patch({pointId:e.target.value,equipmentId:e.target.value,pointName:choices.find(p=>p.id===e.target.value)?.name,unit:choices.find(p=>p.id===e.target.value)?.unit,feedbackPointId:''})}><option value="">请选择采集点</option>
          {selectedOptions(choices,editor.pointId,editor.pointName).map(p=><option key={p.id} value={p.id}>{numberedOption(choiceNumbers.get(p.id),p.name)}</option>)}</select></Field>
        {analog&&<>
          <Field standard label="独立反馈遥测点"><select required value={editor.feedbackPointId} disabled={working}
            onChange={e=>patch({feedbackPointId:e.target.value,feedbackPointName:choices.find(p=>p.id===e.target.value)?.name})}><option value="">请选择另一个同单位遥测点</option>
            {selectedOptions(choices,editor.feedbackPointId,editor.feedbackPointName).filter(p=>p.id!==editor.pointId&&
              (p.id===editor.feedbackPointId||p.unit===(choices.find(point=>point.id===editor.pointId)?.unit||editor.unit))).map(p=><option key={p.id} value={p.id}>{numberedOption(choiceNumbers.get(p.id),p.name)}</option>)}</select></Field>
          {[['minimum','最小值',true],['maximum','最大值',true],['step','步长（可选）',false],['tolerance','反馈允许偏差',true]].map(([key,text,required])=>
            <Field key={key} standard label={text}><input required={required} inputMode="decimal" maxLength={64} value={editor[key]} disabled={working}
              onChange={e=>patch({[key]:e.target.value})}/></Field>)}
        </>}
      </div>
      {feedback&&<p role="alert" className="lac-error">{feedback}</p>}
      {blocked&&<button type="button" className="eg-button" disabled={working} onClick={()=>void refresh()}>重试</button>}
      </form>
    </PointEditorContainer>}
    {remove&&<Dialog title={'删除'+label+'点'} onClose={()=>{if(!working)setRemove(null);}} busy={working}
      footer={<><button type="button" disabled={working} onClick={()=>setRemove(null)}>取消</button>
      <button type="button" className="eg-button danger" disabled={!editable||working}
        onClick={()=>{if(queue(remove.targetId,{action:'remove',key:remove.targetId,targetId:remove.targetId}))setRemove(null);}}>确认删除</button></>}>
      <p>移除设备命令点号 {remove.ioa} 的{label}点？点击「保存并生效」后才会保存，原关联采集点保持不变。</p>
    </Dialog>}
  </AcquisitionControlPointList>;
}
