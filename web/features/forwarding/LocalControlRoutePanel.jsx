import {ForwardControlTable,ForwardControlToolbar} from './ForwardControlMaintenance.jsx';
import {CommandPointAddressField} from '../points/CommandPointAddressField.jsx';
import {numberedOption,optionNumbers} from '../points/numbered-options.mjs';
import React,{useEffect,useId,useMemo,useRef,useState} from 'react';
import {PointPasteDialog} from '../points/PointPasteDialog.jsx';
import {readPointPaste} from '../points/point-paste.mjs';
import {PointEditorContainer} from '../points/PointMaintenanceLayout.jsx';
import {createPortal} from 'react-dom';
import {Dialog,EmptyState,Field} from '../../shared/ui/engineering-ui.jsx';
import {checkedControlRoutePackage,controlRouteDraftIssue,createLocalControlRouteClient,makeControlRoute,
  maxControlRoutePackageBytes,maxControlRoutes,routeLabels,sameControlRoutes,sameChannelModes,inheritChannelMode,applyChannelMode} from './local-control-routes-client.mjs';
import {Iec104ModeDialog,Iec104ModeImpact,iec104ModeLabels} from '../points/Iec104ChannelMode.jsx';
import {LocalControlJournalPanel} from './LocalControlJournalPanel.jsx';
import {downloadLocalControlJson} from './local-control-journal-client.mjs';
import './local-control-routes.css';

const emptyRoute={peer:'',point:'',ca:'',ioa:'',target:'',enabled:false};
const confirmations={
  publish:['确认保存并生效','保存本次所有遥控、遥调映射修改，不下发命令。','保存并生效'],
  rollback:['将上次发布版本转为草稿','当前草稿会被替换。已发布路由和现场状态不变。','生成回退草稿'],
  import:['从备份创建草稿','导入只替换当前草稿，需要单独核对并发布；不会投运。','确认生成草稿']
};
const applyReasons={
  unavailable:'未连接到转发服务。',
  notRunning:'转发服务未运行。',
  unsupported:'当前转发服务版本不支持热加载。',
  configurationChanged:'运行中的采集转发配置与保存版本不一致。',
  rejected:'转发服务未接受新配置，请检查运行状态。',
  unconfirmed:'未收到转发服务的确认。'
};
const equal=(a,b)=>JSON.stringify(a)===JSON.stringify(b);
const routeKey=row=>JSON.stringify([row.peer,row.ca,row.ioa,row.action,row.point,row.target]);
function Button({primary,children,...props}){
  return <button type="button" className={`pc-control${primary?' pc-control--primary':''}`} {...props}>{children}</button>;
}
export function LocalControlRouteTable({rows,targets=[],pointNames,kindLabel='控制',editable,onEdit,onInsert,onPasteInsert,onRemove}){
  const pointByTarget=new Map(targets.map(item=>[item.targetId,item.pointId]));
  return <ForwardControlTable rows={rows.map((route,index)=>{
    const point=pointByTarget.get(route.target);
    return {key:`${routeKey(route)}:${index}`,name:pointNames?.get(point)||point||route.target,identifier:route.target,
      unit:route.unit,action:routeLabels[route.action],address:`${route.ca} / ${route.ioa}`,
      status:route.enabled?'纳入候选':'不纳入候选',tone:route.enabled?'review':'neutral',
      mode:route.upstreamMode==='direct'?'直接执行':'预置后执行',detail:`主站 ${route.peer} · 上级点位 ${route.point}`};
  })} empty={'暂无'+kindLabel+'点'} editable={editable} onEdit={onEdit} onInsert={onInsert} onBatchInsert={onPasteInsert} onRemove={onRemove}/>;
}
export function LocalControlRoutePanel({context,kind,commonAddress,scopeEditable=false,ambiguous=false,onPendingChange,saveSlot,pointNames,
  makeClient=createLocalControlRouteClient}){
  const client=useMemo(()=>makeClient({csrfToken:context.csrfToken}),[context.csrfToken,makeClient]);
  const formId=useId(), importFile=useRef(null), task=useRef(null);
  const [snapshot,setSnapshot]=useState(null),[draftRows,setDraftRows]=useState([]),[edit,setEdit]=useState(null);
  const [draftModes,setDraftModes]=useState({});
  const [section,setSection]=useState('published'),[confirm,setConfirm]=useState(null),[journalOpen,setJournalOpen]=useState(false);
  const [working,setWorking]=useState(false),[blocked,setBlocked]=useState(false);
  const [error,setError]=useState(''),[notice,setNotice]=useState('');
  const [search,setSearch]=useState(''),[query,setQuery]=useState(''),[modeEdit,setModeEdit]=useState(null),[targetQuery,setTargetQuery]=useState('');
  const [applyIssue,setApplyIssue]=useState(null);
  const [pasting,setPasting]=useState(null),[pastePeer,setPastePeer]=useState('');
  const typed=kind==='setpoint';
  const kindLabel=typed?'遥调':'遥控';
  const matchesKind=row=>typed?row.action==='setpoint':row.action==='open'||row.action==='close';
  const matchesScope=row=>row.ca===commonAddress&&matchesKind(row);
  const matchingTargets=(snapshot?.targets??[]).filter(matchesKind);
  const peers=[...new Set(draftRows.filter(row=>row.ca===commonAddress).map(row=>row.peer))];
  const targetNumbers=optionNumbers(matchingTargets,t=>t.targetId);
  const targetName=t=>pointNames?.get(t.pointId)||t.pointName;
  const targetsForEditor=matchingTargets.filter(t=>t.targetId===edit?.form.target||
    String(targetNumbers.get(t.targetId))===targetQuery.trim()||
    String(targetName(t)??'').toLowerCase().includes(targetQuery.trim().toLowerCase()));
  useEffect(()=>{setTargetQuery('');},[edit?.index,edit?.after,kind]);
  const matchesSearch=row=>[row.point,row.ioa,row.peer,matchingTargets.find(t=>t.targetId===row.target)?.pointId,pointNames?.get(matchingTargets.find(t=>t.targetId===row.target)?.pointId)].some(v=>String(v??'').toLowerCase().includes(query.trim().toLowerCase()));
  const visiblePublished=(snapshot?.published??[]).filter(row=>matchesScope(row)&&matchesSearch(row));
  const visibleDraftIndices=draftRows.flatMap((row,index)=>matchesScope(row)&&matchesSearch(row)?[index]:[]);
  const modeBaseline=snapshot?.draft==null?snapshot?.publishedModes:snapshot?.draftModes;
  const dirty=!!snapshot&&(!equal(draftRows,snapshot.draft??snapshot.published)||!sameChannelModes(draftModes,modeBaseline));
  const viewedRows=section==='published'?(snapshot?.published??[]):draftRows;
  const modeForView=(section==='published'?snapshot?.publishedModes:draftModes)?.[commonAddress];
  const rowModes=new Set(viewedRows.filter(row=>row.ca===commonAddress).map(row=>row.upstreamMode??'selectBeforeExecute'));
  const displayedMode=modeForView??(rowModes.size>1?'mixed':rowModes.values().next().value??'selectBeforeExecute');
  const namedChanges=()=>{
    const before=new Map((snapshot?.published??[]).map(row=>[routeKey(row),row]));
    return draftRows.filter(row=>{const old=before.get(routeKey(row));return old&&old.upstreamMode!==row.upstreamMode;})
      .map(row=>{const item=snapshot.targets.find(t=>t.targetId===row.target);
        return {key:routeKey(row),name:item&&targetName(item)||row.point,ca:row.ca,ioa:row.ioa,
          action:routeLabels[row.action],mode:row.upstreamMode==='direct'?'直接执行':'预置后执行'};});
  };
  const localPending=dirty||!!edit||!!pasting||!!modeEdit;
  const rights=snapshot?.permissions??{};
  const operable=!!snapshot?.available&&!working&&!blocked;
  const writable=operable&&rights.edit===true&&!!context.csrfToken;
  const canEditScope=scopeEditable&&!!context.localForward&&!!context.actorUserId;
  const activeEdit=writable&&canEditScope;
  const pending=localPending||working||!!confirm||journalOpen;
  useEffect(()=>{onPendingChange?.(pending);return()=>onPendingChange?.(false);},[pending,onPendingChange]);
  const install=value=>{setSnapshot(value);setDraftRows(value.draft??value.published);setDraftModes((value.draft==null?value.publishedModes:value.draftModes)??{});setEdit(null);setModeEdit(null);setBlocked(false);};
  async function run(fn,{write=false}={}){
    if(task.current)return;
    const controller=new AbortController();
    task.current=controller;setWorking(true);setError('');setNotice('');
    try{
      const result=await fn(controller.signal);
      if(controller.signal.aborted)return;
      return result;
    }catch(failure){
      if(controller.signal.aborted)return;
      if(failure.status===401||failure.status===403){
        setSnapshot(null);setDraftRows([]);setEdit(null);setBlocked(true);
      }else if(write&&(failure.unknown||failure.status===409)){
        setBlocked(true);
      }
      setError(failure.unknown?(failure.status===401||failure.status===403?
        '修改结果未知。请恢复访问权限后重新读取已发布版本和草稿，不要重复提交。':
        '修改结果未知。请重新读取已发布版本和草稿，核对后再继续。'):failure.message);
    }finally{
      if(task.current===controller){task.current=null;setWorking(false);}
    }
  }
  async function read(){
    setConfirm(null);
    const value=await run(signal=>client.read(signal));
    if(value)install(value);
    else setBlocked(true);
  }
  useEffect(()=>{
    setSnapshot(null);setDraftRows([]);setEdit(null);setSection('published');setBlocked(false);setJournalOpen(false);
    setApplyIssue(null);setPasting(null);setModeEdit(null);void read();
    return ()=>{task.current?.abort();task.current=null;};
  },[client,context.actorUserId,context.epoch]);
  useEffect(()=>{setSection(canEditScope?'draft':'published');},[canEditScope]);
  const patch=patchValue=>setEdit(previous=>previous?{...previous,form:{...previous.form,...patchValue}}:null);
  const target=matchingTargets.find(item=>item.targetId===edit?.form.target);
  const actionError=message=>{setNotice('');setError(message);};
  function commitRow(event){
    event.preventDefault();
    if(!edit||!activeEdit)return;
    try{
      const route=inheritChannelMode(makeControlRoute({...edit.form,ca:commonAddress},target,snapshot.project),draftModes), next=edit.index===null?edit.after===undefined?[...draftRows,route]:[...draftRows.slice(0,edit.after+1),route,...draftRows.slice(edit.after+1)]:
        draftRows.map((row,index)=>index===edit.index?route:row);
      const issue=controlRouteDraftIssue(next,snapshot.targets);
      if(issue){actionError(issue);return;}
      setDraftRows(next);setEdit(null);setError('');setNotice('');
    }catch(failure){actionError(failure.message);}
  }
  function openPaste(after){
    setPastePeer(Number.isInteger(after)?draftRows[after].peer:(peers.length===1?peers[0]:''));
    setPasting({after});
  }
  function preparePaste(text){
    if(!activeEdit||!pasting)throw Error('当前转发点不能编辑。');
    const named=readPointPaste(text,{columns:4});
    const aliases=new Map([['分闸','open'],['合闸','close'],['遥调','setpoint']]);
    const rows=named.map(({line,name,fields})=>{
      const [,upstreamId,ioa,action]=fields;
      const targetMatches=matchingTargets.filter(item=>targetName(item)?.trim()===name&&item.action===aliases.get(action));
      if(targetMatches.length!==1)throw Error(`第 ${line} 行「${name}」及动作找不到唯一匹配，请核对采集点名称。`);
      return {name,route:inheritChannelMode(makeControlRoute({...emptyRoute,peer:pastePeer,point:upstreamId,ioa,ca:commonAddress},targetMatches[0],snapshot.project),draftModes),
        detail:`${action} · 上级命令点号 ${ioa} · 未启用`,baseline:draftRows};
    });
    const issue=controlRouteDraftIssue([...draftRows,...rows.map(row=>row.route)],snapshot.targets);
    if(issue)throw Error(issue);
    return rows;
  }
  async function applyPaste(rows){
    if(!activeEdit||!pasting||rows[0]?.baseline!==draftRows)throw Error('点表已变化，请重新预览。');
    const added=rows.map(row=>row.route),at=Number.isInteger(pasting.after)?pasting.after+1:draftRows.length;
    setDraftRows([...draftRows.slice(0,at),...added,...draftRows.slice(at)]);
    setNotice(`已加入 ${added.length} 条待保存映射，未启用、未下发命令。`);
  }
  const importDraft=async file=>{
    if(!file||!operable||!rights.import||!canEditScope||!context.csrfToken||localPending)return;
    if(file.size>maxControlRoutePackageBytes){actionError('备份包超过可导入大小。');return;}
    const content=await run(async()=>{
      let data;try{data=JSON.parse(await file.text());}catch{throw Error('无法读取备份包中的 JSON。');}
      return checkedControlRoutePackage(data);
    });
    if(content)setConfirm({kind:'import',content});
  };
  const perform=async()=>{
    if(!confirm||working||pasting)return;
    const {kind,content}=confirm;setConfirm(null);
    if(!operable||!rights[kind]||!canEditScope||!context.csrfToken||edit||(kind!=='publish'&&localPending)||(kind==='publish'&&dirty&&!activeEdit))return;
    const value=await run(async signal=>{
      let prepared=snapshot;
      if(kind==='publish'&&dirty){
        const issue=controlRouteDraftIssue(draftRows,snapshot.targets);
        if(issue)throw Error(issue);
        prepared=await client.saveDraft(snapshot,draftRows,signal,draftModes);
        if(prepared.generation!==snapshot.generation||!sameControlRoutes(prepared.published,snapshot.published)
          ||!sameControlRoutes(prepared.draft,draftRows)||!sameChannelModes(prepared.draftModes,draftModes))
          throw Object.assign(Error('草稿保存结果无法核验。'),{unknown:true});
        install(prepared);
      }
      const result=kind==='publish'?await client.publish(prepared,signal):
        kind==='rollback'?await client.rollback(snapshot,signal):await client.importDraft(snapshot,content,signal);
      const expected=kind==='publish'?String(BigInt(snapshot.generation)+1n):snapshot.generation;
      if(result.generation!==expected||
        (kind==='publish'?result.draft!==null||!sameControlRoutes(result.published,prepared.draft)||!sameChannelModes(result.publishedModes,prepared.draftModes):
          !result.draft||!sameControlRoutes(result.published,snapshot.published)||
          kind==='import'&&(!sameControlRoutes(result.draft,content.routes)||!sameChannelModes(result.draftModes,content.channelModes))))
        throw Object.assign(Error('修改结果无法核验。'),{unknown:true});
      return result;
    },{write:true});
    if(value){
      install(value);setSection(kind==='publish'?'published':'draft');
      if(kind==='publish')showApplyResult(value);
      else setNotice(kind==='rollback'?'回退草稿已生成，尚未发布。':'导入草稿已生成，尚未发布。');
    }
  };
  function showApplyResult(value){
    const state=value.runtimeApplyState;
    if(state==='active'||state==='disabled'){
      setApplyIssue(null);setNotice('已生效');
    }else{
      setApplyIssue({generation:value.generation,state,reason:value.runtimeApplyReason});
    }
  }
  const currentApplyIssue=snapshot&&applyIssue?.generation===snapshot.generation?applyIssue:null;
  const retryAllowed=operable&&rights.publish&&context.csrfToken&&canEditScope&&!localPending;
  async function retryApply(){
    if(!retryAllowed||!currentApplyIssue)return;
    const value=await run(async signal=>{
      const result=await client.retryApply(snapshot,signal);
      if(result.generation!==snapshot.generation||!sameControlRoutes(result.published,snapshot.published))
        throw Error('已保存的配置已变化，请重新读取后核对。');
      return result;
    });
    if(value){install(value);setSection('published');showApplyResult(value);}
  }
  const saveButton=<button type="button" className={saveSlot?'sf-primary':'pc-control pc-control--primary'}
    disabled={section!=='draft'||!operable||!rights.publish||!context.csrfToken||!!edit||!!pasting
      ||(dirty?!activeEdit:snapshot?.draft==null)} onClick={()=>setConfirm({kind:'publish'})}>保存并生效</button>;
  const exportPublished=async()=>{
    const content=await run(signal=>client.exportPublished(signal));
    if(content)downloadLocalControlJson(content,`control-routes-${content.generation}.json`);
  };
  return <>
    <section className="fcr-page" aria-label={'转发'+kindLabel+'点'}>
      {ambiguous?<p className="fcr-muted" role="status">多个转发目标使用相同的公共地址，这些点只能查看。请先区分公共地址。</p>:
        !context.browseForwarding&&!scopeEditable&&<p className="fcr-muted">当前转发配置不可编辑。若有未保存的转发修改，请先保存。</p>}
      {error&&<div className="fcr-tools fcr-error"><p role="alert">{error}</p>
        {blocked&&<Button disabled={working} onClick={()=>void read()}>重试</Button>}</div>}
      {notice&&<p role="status" className="fcr-status">{notice}</p>}
      {currentApplyIssue&&<div className="fcr-tools fcr-error">
        <p role="alert">{currentApplyIssue.state==='notApplied'?'配置已保存，运行中尚未生效。':'配置已保存，尚未确认生效。'}{applyReasons[currentApplyIssue.reason]||applyReasons.unconfirmed}</p>
        {canEditScope&&rights.publish&&<Button disabled={!retryAllowed} onClick={()=>void retryApply()}>重试生效</Button>}
      </div>}
      {saveSlot&&createPortal(saveButton,saveSlot)}
      {blocked&&snapshot&&<p className="fcr-muted">下面是上次读取的状态。请重新读取后再修改。</p>}
      {working&&!snapshot&&<p role="status">正在读取遥控遥调点…</p>}
      {snapshot&&!snapshot.available&&<EmptyState title="尚未登记控制点">登记与当前采集配置一致的控制目标后，可在这里配置路由。</EmptyState>}
      {snapshot?.available&&<>
        <ForwardControlToolbar search={search} onSearchChange={setSearch} onSearch={()=>setQuery(search)}
          locked={working||!!edit||!!pasting}
          leading={<>
            {!context.browseForwarding&&<div className="fcr-segments" aria-label="查看配置版本">
              <Button disabled={working||!!edit} aria-pressed={section==='published'} onClick={()=>setSection('published')}>已发布</Button>
              <Button disabled={working||!!edit} aria-pressed={section==='draft'} onClick={()=>setSection('draft')}>编辑</Button>
            </div>}
          </>}
          modeStatus={{label:'主站下令',value:iec104ModeLabels[displayedMode]||'沿用原点位设置',
            pending:dirty&&draftModes[commonAddress]!==modeBaseline?.[commonAddress],
            onEdit:section==='draft'&&activeEdit&&!ambiguous?()=>setModeEdit({value:displayedMode==='mixed'?'selectBeforeExecute':displayedMode,ca:commonAddress}):undefined,
            disabled:!!edit||!!pasting}}>
            {(rights.export||rights.journalExport||rights.journalRecover||canEditScope&&(rights.import||rights.rollback))&&
            <details className="icm-more"><summary className="eg-button">更多</summary>
              <div className="icm-more-actions" onClick={e=>{if(e.target.closest('button:enabled'))e.currentTarget.closest('details').open=false;}}>
                {rights.export&&<Button disabled={!operable} onClick={()=>void exportPublished()}>导出已发布备份</Button>}
                {(rights.journalExport===true||rights.journalRecover===true)&&<Button disabled={!operable||localPending}
                  onClick={()=>setJournalOpen(true)}>控制日志备份与恢复</Button>}
                {canEditScope&&rights.import&&<Button disabled={!operable||!context.csrfToken||localPending} onClick={()=>importFile.current?.click()}>导入为草稿</Button>}
                {canEditScope&&rights.rollback&&<Button disabled={!operable||!context.csrfToken||localPending||snapshot.generation==='0'} onClick={()=>setConfirm({kind:'rollback'})}>生成回退草稿</Button>}
              </div>
            </details>}
            {section==='draft'&&canEditScope&&<>
              <Button disabled={!activeEdit||!!edit||!!pasting||draftRows.length>=maxControlRoutes||!matchingTargets.length} onClick={()=>openPaste()}>批量添加</Button>
              <Button primary disabled={!activeEdit||!!edit||!!pasting||draftRows.length>=maxControlRoutes||!matchingTargets.length} onClick={()=>setEdit({index:null,form:{...emptyRoute,ca:commonAddress,peer:peers.length===1?peers[0]:''}})}>添加点</Button>
            </>}
          <input ref={importFile} type="file" accept=".json,application/json" aria-label="选择控制路由备份包" hidden
            onChange={event=>{const file=event.target.files?.[0];event.target.value='';void importDraft(file);}}/>
        </ForwardControlToolbar>
        {!rights.edit&&!rights.publish&&!rights.rollback&&!rights.import&&<p className="fcr-muted">当前账号只能查看遥控遥调点。</p>}
        {(context.browseForwarding||section==='published')?<LocalControlRouteTable rows={visiblePublished} targets={matchingTargets} pointNames={pointNames} kindLabel={kindLabel}/>:<>
          {snapshot.draft===null&&!dirty&&<p className="fcr-muted">暂无待生效的修改。</p>}
          {edit&&<PointEditorContainer drawer title={edit.after!==undefined?"插入"+kindLabel+"点":edit.index===null?"添加"+kindLabel+"点":"编辑"+kindLabel+"点"} busy={working} onClose={()=>setEdit(null)} footer={<><Button onClick={()=>setEdit(null)}>取消</Button><button className="eg-button primary" type="submit" form={formId} disabled={!activeEdit}>确认本条修改</button></>}><form id={formId} className="fcr-form" onSubmit={commitRow}>
            <div className="fcr-fields">
              <Field standard label="主站标识" hint="填写该组转发路由的上级标识，不填写 IP 地址。标识不是明文会话的身份凭据。"><input autoFocus value={edit.form.peer} maxLength={64} disabled={!activeEdit} onChange={event=>patch({peer:event.target.value})}/></Field>
              <Field standard label="上级点位 ID"><input value={edit.form.point} maxLength={64} disabled={!activeEdit} onChange={event=>patch({point:event.target.value})}/></Field>
              <Field standard label="公共地址（CA）"><input value={commonAddress} readOnly aria-label="公共地址（CA）"/></Field>
              <CommandPointAddressField label="上级命令点号" source="上级点表" value={edit.form.ioa} disabled={!activeEdit} onChange={ioa=>patch({ioa})}/>
              <label>查找下游控制点<input type="search" value={targetQuery} disabled={!activeEdit} onChange={e=>setTargetQuery(e.target.value)}/></label>
              <Field standard label="下游控制点"><select value={edit.form.target} disabled={!activeEdit} onChange={event=>patch({target:event.target.value})}><option value="">请选择</option>{targetsForEditor.map(item=><option key={item.targetId} value={item.targetId}>{numberedOption(targetNumbers.get(item.targetId),targetName(item))}</option>)}</select></Field>
              <label className="fcr-check"><input type="checkbox" checked={edit.form.enabled} disabled={!activeEdit}
                onChange={event=>patch({enabled:event.target.checked})}/>纳入发布候选（须经运行时核对）</label>
            </div>
            {target&&<p className="fcr-muted">设备 {target.equipmentId} · 目标点 {target.pointId} · 修订 {target.revision} · 来源代次 {target.sourceGeneration}</p>}
            {edit.after!==undefined&&<p>插在选中点后，只调整列表顺序，不改动已有命令点号。</p>}
          </form></PointEditorContainer>}
          <>
            <LocalControlRouteTable rows={visibleDraftIndices.map(index=>draftRows[index])} targets={matchingTargets} pointNames={pointNames} kindLabel={kindLabel}
              editable={activeEdit&&!edit&&!pasting} onPasteInsert={draftRows.length<maxControlRoutes&&matchingTargets.length?index=>openPaste(visibleDraftIndices[index]):undefined} onInsert={draftRows.length<maxControlRoutes&&matchingTargets.length?index=>{const after=visibleDraftIndices[index];setEdit({index:null,after,form:{...emptyRoute,ca:commonAddress,peer:draftRows[after].peer}});}:undefined} onEdit={index=>{const rowIndex=visibleDraftIndices[index];setEdit({index:rowIndex,form:draftRows[rowIndex]});}}
              onRemove={index=>{const rowIndex=visibleDraftIndices[index];setDraftRows(previous=>previous.filter((_,i)=>i!==rowIndex));}}/>
            {canEditScope&&!saveSlot&&<div className="fcr-footer">{saveButton}</div>}
            {activeEdit&&!matchingTargets.length&&<p className="fcr-muted">没有可选的下游{kindLabel}点，请先登记。</p>}
          </>
        </>}
      </>}
    </section>
    {modeEdit&&<Iec104ModeDialog title="设置主站下令方式" label="主站下令方式" mode={modeEdit.value}
      onChange={value=>setModeEdit({...modeEdit,value})} onClose={()=>setModeEdit(null)}
      disabled={!activeEdit||ambiguous||commonAddress!==modeEdit.ca||displayedMode===modeEdit.value}
      onApply={()=>{
        if(!activeEdit||ambiguous||commonAddress!==modeEdit.ca||displayedMode===modeEdit.value)return;
        setDraftModes(previous=>({...previous,[commonAddress]:modeEdit.value}));
        setDraftRows(previous=>applyChannelMode(previous,commonAddress,modeEdit.value));setModeEdit(null);
      }}
      rows={draftRows.filter(row=>row.ca===commonAddress&&(row.upstreamMode||'selectBeforeExecute')!==modeEdit.value).map(row=>{
        const item=snapshot.targets.find(t=>t.targetId===row.target);
        return {key:routeKey(row),name:item&&targetName(item)||row.point,action:routeLabels[row.action],address:row.ioa};
      })}
      warning="遥控、遥调共用所选方式。应用只修改当前编辑内容，保存时才发布。"/>}
    {pasting&&<PointPasteDialog title={Number.isInteger(pasting.after)?'批量插入转发控制点':'批量添加转发控制点'}
      prompt="从 Excel 粘贴四列：下游点名称、上级点位标识、已核对的上级命令点号、动作（分闸、合闸或遥调）。不会改动已有命令点号；新增映射默认不启用。"
      options={(locked,reset)=><label>主站标识<input value={pastePeer} disabled={locked} maxLength={64}
        onChange={event=>{setPastePeer(event.target.value);reset();}}/></label>}
      busy={working} onClose={()=>setPasting(null)} review={preparePaste} onApply={applyPaste}/>}
    {journalOpen&&<LocalControlJournalPanel csrfToken={context.csrfToken} canExport={rights.journalExport===true}
      canRecover={canEditScope&&rights.journalRecover===true} onClose={()=>setJournalOpen(false)}/>}
    {confirm&&(()=>{const [title,description,action]=confirmations[confirm.kind];return <Dialog title={title} className="icm-dialog" onClose={()=>setConfirm(null)}
      footer={<><Button onClick={()=>setConfirm(null)}>取消</Button><Button primary onClick={()=>void perform()}>{action}</Button></>}>
      <div className="icm-dialog-content">
        <p>{description}</p>
        {confirm.kind==='publish'&&namedChanges().length>0&&
          <Iec104ModeImpact showMode rows={namedChanges().map(row=>({...row,address:row.ioa}))}/>}
        {confirm.content&&<p>备份来源代次 {confirm.content.generation} · {confirm.content.routes.length} 条路由</p>}
      </div>
    </Dialog>;})()}
  </>;
}
