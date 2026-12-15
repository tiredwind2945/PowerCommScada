import React,{useEffect,useId,useMemo,useRef,useState} from 'react';
import {Badge,Dialog,EmptyState,Field} from '../../shared/ui/engineering-ui.jsx';
import {checkedControlRoutePackage,controlRouteDraftIssue,createLocalControlRouteClient,makeControlRoute,
  maxControlRoutePackageBytes,maxControlRoutes,routeLabels,sameControlRoutes} from './local-control-routes-client.mjs';
import {LocalControlJournalPanel} from './LocalControlJournalPanel.jsx';
import {downloadLocalControlJson} from './local-control-journal-client.mjs';
import './local-control-routes.css';

const emptyRoute={peer:'',point:'',ca:'',ioa:'',target:'',enabled:false};
const confirmations={
  publish:['发布遥控遥调草稿','发布后，符合条件的本机回环路由会在采集转发下次启动时启用。发布本身不下发命令。','确认发布'],
  rollback:['将上次发布版本转为草稿','当前草稿会被替换。已发布路由和现场状态不变。','生成回退草稿'],
  reload:['放弃未保存的修改','重新读取将覆盖当前页面中未保存的编辑。','放弃并读取'],
  import:['从备份创建草稿','导入只替换当前草稿，需要单独核对并发布；不会投运。','确认生成草稿']
};
const equal=(a,b)=>JSON.stringify(a)===JSON.stringify(b);
const routeKey=row=>JSON.stringify([row.peer,row.ca,row.ioa,row.action,row.point,row.target]);
function Button({primary,children,...props}){
  return <button type="button" className={`pc-control${primary?' pc-control--primary':''}`} {...props}>{children}</button>;
}
export function LocalControlRouteTable({rows,targets=[],kindLabel='控制',editable,onEdit,onRemove}){
  if(!rows.length)return <EmptyState title={'暂无'+kindLabel+'点'}/>;
  const pointByTarget=new Map(targets.map(item=>[item.targetId,item.pointId]));
  return <div className="fcr-table-wrap"><table className="fcr-table">
    <thead><tr><th scope="col">主站标识</th><th scope="col">上级点位</th><th scope="col">CA / IOA</th>
      <th scope="col">动作</th><th scope="col">下游控制点</th><th scope="col">单位</th><th scope="col">配置状态</th>
      {editable&&<th scope="col">操作</th>}</tr></thead>
    <tbody>{rows.map((route,index)=><tr key={`${routeKey(route)}:${index}`}>
      <td>{route.peer}</td><td>{route.point}</td><td className="fcr-numeric">{route.ca} / {route.ioa}</td>
      <td>{routeLabels[route.action]}</td><td title={route.target}>{pointByTarget.get(route.target)||route.target}</td><td>{route.unit||'—'}</td>
      <td><Badge tone={route.enabled?'review':'neutral'}>{route.enabled?'纳入候选':'不纳入候选'}</Badge></td>
      {editable&&<td className="fcr-row-actions">
        <Button aria-label={`编辑第 ${index+1} 个${kindLabel}点`} onClick={()=>onEdit(index)}>编辑</Button>
        <Button aria-label={`移除第 ${index+1} 个${kindLabel}点`} onClick={()=>onRemove(index)}>移除</Button>
      </td>}
    </tr>)}</tbody>
  </table></div>;
}
export function LocalControlRoutePanel({context,kind,commonAddress,scopeEditable=false,ambiguous=false,onPendingChange,
  makeClient=createLocalControlRouteClient}){
  const client=useMemo(()=>makeClient({csrfToken:context.csrfToken}),[context.csrfToken,makeClient]);
  const formId=useId(), importFile=useRef(null), task=useRef(null);
  const [snapshot,setSnapshot]=useState(null),[draftRows,setDraftRows]=useState([]),[edit,setEdit]=useState(null);
  const [section,setSection]=useState('published'),[confirm,setConfirm]=useState(null),[journalOpen,setJournalOpen]=useState(false);
  const [working,setWorking]=useState(false),[blocked,setBlocked]=useState(false);
  const [error,setError]=useState(''),[notice,setNotice]=useState('');
  const typed=kind==='setpoint';
  const kindLabel=typed?'遥调':'遥控';
  const matchesKind=row=>typed?row.action==='setpoint':row.action==='open'||row.action==='close';
  const matchesScope=row=>row.ca===commonAddress&&matchesKind(row);
  const matchingTargets=(snapshot?.targets??[]).filter(matchesKind);
  const visiblePublished=(snapshot?.published??[]).filter(matchesScope);
  const visibleDraftIndices=draftRows.flatMap((row,index)=>matchesScope(row)?[index]:[]);
  const dirty=!!snapshot&&!equal(draftRows,snapshot.draft??snapshot.published);
  const localPending=dirty||!!edit;
  const rights=snapshot?.permissions??{};
  const operable=!!snapshot?.available&&!working&&!blocked;
  const writable=operable&&rights.edit===true&&!!context.csrfToken;
  const canEditScope=scopeEditable&&!!context.localForward&&!!context.actorUserId;
  const activeEdit=writable&&canEditScope;
  const pending=localPending||working||!!confirm||journalOpen;
  useEffect(()=>{onPendingChange?.(pending);return()=>onPendingChange?.(false);},[pending,onPendingChange]);
  const install=value=>{setSnapshot(value);setDraftRows(value.draft??value.published);setEdit(null);setBlocked(false);};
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
    void read();
    return ()=>{task.current?.abort();task.current=null;};
  },[client,context.actorUserId,context.epoch]);
  const refresh=()=>{if(localPending&&!blocked)setConfirm({kind:'reload'});else void read();};
  const patch=patchValue=>setEdit(previous=>previous?{...previous,form:{...previous.form,...patchValue}}:null);
  const target=matchingTargets.find(item=>item.targetId===edit?.form.target);
  const actionError=message=>{setNotice('');setError(message);};
  function commitRow(event){
    event.preventDefault();
    if(!edit||!activeEdit)return;
    try{
      const route=makeControlRoute({...edit.form,ca:commonAddress},target,snapshot.project), next=edit.index===null?[...draftRows,route]:
        draftRows.map((row,index)=>index===edit.index?route:row);
      const issue=controlRouteDraftIssue(next,snapshot.targets);
      if(issue){actionError(issue);return;}
      setDraftRows(next);setEdit(null);setError('');setNotice('');
    }catch(failure){actionError(failure.message);}
  }
  const saveDraft=async()=>{
    if(!activeEdit||!dirty||edit)return;
    const issue=controlRouteDraftIssue(draftRows,snapshot.targets);
    if(issue){actionError(issue);return;}
    const value=await run(async signal=>{
      const next=await client.saveDraft(snapshot,draftRows,signal);
      if(next.generation!==snapshot.generation||!sameControlRoutes(next.published,snapshot.published)
        ||!sameControlRoutes(next.draft,draftRows))
        throw Object.assign(Error('保存结果无法核验。'),{unknown:true});
      return next;
    },{write:true});
    if(value){install(value);setNotice('草稿已保存，尚未发布。');}
  };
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
    if(!confirm||working)return;
    const {kind,content}=confirm;setConfirm(null);
    if(kind==='reload'){await read();return;}
    if(!operable||!rights[kind]||!canEditScope||!context.csrfToken||localPending)return;
    const value=await run(async signal=>{
      const result=kind==='publish'?await client.publish(snapshot,signal):
        kind==='rollback'?await client.rollback(snapshot,signal):await client.importDraft(snapshot,content,signal);
      const expected=kind==='publish'?String(BigInt(snapshot.generation)+1n):snapshot.generation;
      if(result.generation!==expected||
        (kind==='publish'?result.draft!==null||!sameControlRoutes(result.published,snapshot.draft):
          !result.draft||!sameControlRoutes(result.published,snapshot.published)||
          kind==='import'&&!sameControlRoutes(result.draft,content.routes)))
        throw Object.assign(Error('修改结果无法核验。'),{unknown:true});
      return result;
    },{write:true});
    if(value){
      install(value);setSection(kind==='publish'?'published':'draft');
      setNotice(kind==='publish'?'遥控遥调配置已发布；采集转发下次启动时核对。':kind==='rollback'?'回退草稿已生成，尚未发布。':'导入草稿已生成，尚未发布。');
    }
  };
  const exportPublished=async()=>{
    const content=await run(signal=>client.exportPublished(signal));
    if(content)downloadLocalControlJson(content,`control-routes-${content.generation}.json`);
  };
  return <>
    <section className="fcr-page" aria-label={'转发'+kindLabel+'点'}>
      <p className="fcr-safety"><strong>公共地址 CA {commonAddress}</strong> · 本页只配置点的转发关系，不下发命令。保存和发布作用于整份遥控遥调草稿。</p>
      {ambiguous?<p className="fcr-muted" role="status">多个转发目标使用相同的公共地址，这些点只能查看。请先区分公共地址。</p>:
        !scopeEditable&&<p className="fcr-muted">当前转发配置不可编辑。若有未保存的转发修改，请先保存。</p>}
      {error&&<p role="alert" className="fcr-error">{error}</p>}
      {notice&&<p role="status" className="fcr-status">{notice}</p>}
      {blocked&&snapshot&&<p className="fcr-muted">下面是上次读取的状态。请重新读取后再修改。</p>}
      {working&&!snapshot&&<p role="status">正在读取遥控遥调点…</p>}
      {!working&&!snapshot&&<Button onClick={refresh}>重新读取</Button>}
      {snapshot&&!snapshot.available&&<EmptyState title="尚未登记控制点">登记与当前采集配置一致的控制目标后，可在这里配置路由。</EmptyState>}
      {snapshot?.available&&<>
        <div className="fcr-tools">
          <div className="fcr-segments" aria-label="查看配置版本">
            <Button disabled={working||!!edit} aria-pressed={section==='published'} onClick={()=>setSection('published')}>已发布（{visiblePublished.length}）</Button>
            <Button disabled={working||!!edit} aria-pressed={section==='draft'} onClick={()=>setSection('draft')}>草稿（{visibleDraftIndices.length}）</Button>
          </div>
          <span className="fcr-generation">发布代次 <b>{snapshot.generation}</b>{dirty&&' · 有未保存修改'}</span>
          <Button disabled={working} onClick={refresh}>重新读取</Button>
          <Button disabled={!operable||!rights.export} onClick={()=>void exportPublished()}>导出已发布备份</Button>
          {(rights.journalExport===true||rights.journalRecover===true)&&<Button disabled={!operable||localPending}
            onClick={()=>setJournalOpen(true)}>控制日志备份与恢复</Button>}
          {canEditScope&&<Button disabled={!operable||!rights.import||!context.csrfToken||localPending} onClick={()=>importFile.current?.click()}>导入为草稿</Button>}
          <input ref={importFile} type="file" accept=".json,application/json" aria-label="选择控制路由备份包" hidden
            onChange={event=>{const file=event.target.files?.[0];event.target.value='';void importDraft(file);}}/>
        </div>
        {!rights.edit&&!rights.publish&&!rights.rollback&&!rights.import&&<p className="fcr-muted">当前账号只能查看遥控遥调点。</p>}
        {section==='published'?<LocalControlRouteTable rows={visiblePublished} targets={matchingTargets} kindLabel={kindLabel}/>:<>
          {snapshot.draft===null&&!dirty&&<p className="fcr-muted">尚无已保存草稿。新增或编辑后，请先保存草稿。</p>}
          {edit?<form id={formId} className="fcr-form" onSubmit={commitRow}>
            <div className="fcr-fields">
              <Field standard label="主站标识" hint="填写该组转发路由的上级标识，不填写 IP 地址。标识不是明文会话的身份凭据。"><input autoFocus value={edit.form.peer} maxLength={64} disabled={!activeEdit} onChange={event=>patch({peer:event.target.value})}/></Field>
              <Field standard label="上级点位 ID"><input value={edit.form.point} maxLength={64} disabled={!activeEdit} onChange={event=>patch({point:event.target.value})}/></Field>
              <Field standard label="公共地址（CA）"><input value={commonAddress} readOnly aria-label="公共地址（CA）"/></Field>
              <Field standard label="信息体地址（IOA）"><input type="number" min="1" max="16777215" step="1" value={edit.form.ioa} disabled={!activeEdit} onChange={event=>patch({ioa:event.target.value})}/></Field>
              <Field standard label="下游控制点"><select value={edit.form.target} disabled={!activeEdit} onChange={event=>patch({target:event.target.value})}><option value="">请选择</option>{matchingTargets.map(item=><option key={item.targetId} value={item.targetId}>{item.targetId} · {routeLabels[item.action]}{item.unit?` · ${item.unit}`:''}</option>)}</select></Field>
              <label className="fcr-check"><input type="checkbox" checked={edit.form.enabled} disabled={!activeEdit}
                onChange={event=>patch({enabled:event.target.checked})}/>纳入发布候选（须经运行时核对）</label>
            </div>
            {target&&<p className="fcr-muted">设备 {target.equipmentId} · 目标点 {target.pointId} · 修订 {target.revision} · 来源代次 {target.sourceGeneration}</p>}
            <div className="fcr-row-actions"><Button onClick={()=>setEdit(null)}>取消编辑</Button><button className="pc-control pc-control--primary" type="submit" form={formId} disabled={!activeEdit}>确认本条修改</button></div>
          </form>:<>
            <LocalControlRouteTable rows={visibleDraftIndices.map(index=>draftRows[index])} targets={matchingTargets} kindLabel={kindLabel}
              editable={activeEdit} onEdit={index=>{const rowIndex=visibleDraftIndices[index];setEdit({index:rowIndex,form:draftRows[rowIndex]});}}
              onRemove={index=>{const rowIndex=visibleDraftIndices[index];setDraftRows(previous=>previous.filter((_,i)=>i!==rowIndex));}}/>
            {canEditScope&&<div className="fcr-footer">
              <Button disabled={!activeEdit||draftRows.length>=maxControlRoutes||!matchingTargets.length} onClick={()=>setEdit({index:null,form:{...emptyRoute,ca:commonAddress}})}>添加{kindLabel}点</Button>
              <Button disabled={!activeEdit||!dirty} primary onClick={()=>void saveDraft()}>保存草稿</Button>
              <Button disabled={!operable||!rights.publish||!context.csrfToken||localPending||snapshot.draft===null} onClick={()=>setConfirm({kind:'publish'})}>发布草稿</Button>
              <Button disabled={!operable||!rights.rollback||!context.csrfToken||localPending||snapshot.generation==='0'} onClick={()=>setConfirm({kind:'rollback'})}>生成回退草稿</Button>
            </div>}
            {activeEdit&&!matchingTargets.length&&<p className="fcr-muted">没有可选的下游{kindLabel}点，请先登记。</p>}
          </>}
        </>}
      </>}
    </section>
    {journalOpen&&<LocalControlJournalPanel csrfToken={context.csrfToken} canExport={rights.journalExport===true}
      canRecover={canEditScope&&rights.journalRecover===true} onClose={()=>setJournalOpen(false)}/>}
    {confirm&&(()=>{const [title,description,action]=confirmations[confirm.kind];return <Dialog title={title} onClose={()=>setConfirm(null)}
      footer={<><Button onClick={()=>setConfirm(null)}>取消</Button><Button primary onClick={()=>void perform()}>{action}</Button></>}>
      <p>{description}</p>{confirm.content&&<p>备份来源代次 {confirm.content.generation} · {confirm.content.routes.length} 条路由</p>}
    </Dialog>;})()}
  </>;
}
