import React, {useEffect,useMemo,useRef,useState} from 'react';
import {createSetupClient,emptySetup,newSource,readSetupFile} from './setup-client.mjs';
import {createScreenClient} from '../../features/screens/client.mjs';
import {SceneSvg} from '../../features/screens/SceneSvg.jsx';
import {AuxiliaryPreview} from '../../features/auxiliary/AuxiliaryPreview.jsx';
import {CadEngineeringPanel} from './CadEngineeringPanel.jsx';
import {convertDwgFile} from '../../features/screens/cad-conversion-client.mjs';
import {AuxiliaryCreation} from './AuxiliaryCreation.jsx';
import {AuxiliaryRuntime} from './AuxiliaryRuntime.jsx';
import './project-setup.css';
const modes=[['forward','采集转发','采集装置数据，配置上送通道与转发映射。'],['auxiliary','辅控系统','汇集消防、安防、动环等设备，配置设备与点位后使用固定业务页面。'],['central','集控系统','按站点组织多个采集来源，共用设备与画面配置。']];
const columns={sourcePointId:'源点编码',name:'测点名称',type:'点类型',ioa:'信息体地址',typeId:'ASDU 类型',unit:'单位',equipmentCode:'设备编码',equipmentName:'设备名称',category:'设备类别',propertyCode:'属性编码',stationCode:'站点编码',stationName:'站点名称',remoteAddress:'装置 IP 地址',port:'端口',commonAddress:'公共地址',nodeId:'采集节点'};
const categories=[['general','通用设备'],['fire','消防'],['security','安防'],['monitoring','在线监测'],['environment','环境 / 动环'],['power','电源'],['water','给排水'],['lighting','照明']];
function editable(summary){if(!summary)return null;const {generatedTemplateVersion,...data}=summary;return data;}
export function ProjectSetup({context}) {
  const [loaded,setLoaded]=useState(null),[input,setInput]=useState(null),[scheme,setScheme]=useState(''),[name,setName]=useState('');
  const [busy,setBusy]=useState(false),[message,setMessage]=useState(''),[failure,setFailure]=useState(false),[dirty,setDirty]=useState(false),[uncertain,setUncertain]=useState(false);
  const [plan,setPlan]=useState(null),[details,setDetails]=useState(false),[preview,setPreview]=useState(false),[scenes,setScenes]=useState([]),[scene,setScene]=useState(null);
  const [cadOpen,setCadOpen]=useState(false),[cadPending,setCadPending]=useState(false),[runtimePending,setRuntimePending]=useState(false);
  const [placementReference,setPlacementReference]=useState(null);
  const callbacks=useRef(context),current=useRef(true),serial=useRef(0),revision=useRef(''),snapshot=useRef(null),inputRef=useRef(null),busyRef=useRef(false);
  callbacks.current=context;snapshot.current=loaded;inputRef.current=input;
  useEffect(()=>()=>{current.current=false;serial.current++;},[]);
  const client=useMemo(()=>context.project?createSetupClient({projectId:context.project.projectId,csrfToken:context.csrfToken,isCurrent:()=>current.current&&callbacks.current.project?.projectId===context.project.projectId&&callbacks.current.epoch===context.epoch}):null,[context.project?.projectId,context.csrfToken,context.epoch]);
  useEffect(()=>{callbacks.current.onPendingChange?.(busy||dirty||uncertain||cadPending||runtimePending);},[busy,dirty,uncertain,cadPending,runtimePending]);
  async function load(id=context.revisionId){
    if(!client||!id||busyRef.current)return;
    busyRef.current=true;setBusy(true);const token=++serial.current;
    try {const result=await client.read(id);if(!current.current||token!==serial.current)return;
      revision.current=id;setLoaded(result);setName(result.projectName);setScheme(result.setup?.scheme||'');setInput(editable(result.setup));setPlan(null);setDirty(false);setUncertain(false);setPreview(result.generationInputCurrent??result.generationCurrent);setFailure(false);setMessage('');if(result.generationInputCurrent??result.generationCurrent)await loadScenes(id);
    }catch(error){errorMessage(error);}finally{if(current.current){busyRef.current=false;setBusy(false);}}
  }
  useEffect(()=>{if(context.revisionId&&context.revisionId!==revision.current)void load(context.revisionId);},[context.revisionId,client]);
  useEffect(()=>{
    if(context.project?.activeRevisionId&&!context.revisionId&&!busyRef.current&&!dirty&&revision.current){
      revision.current='';setLoaded(null);setInput(null);setScheme('');setPreview(false);setPlan(null);setMessage('');
    }
  },[context.revisionId,context.project?.activeRevisionId,busy,dirty]);
  function errorMessage(error){if(!current.current)return;setFailure(true);setMessage(error.message||'工程操作未完成，请重新读取。');if(error.operationId)setUncertain(true);if(error.status===401)callbacks.current.onSessionExpired?.();}
  function edit(next){setInput(next);setDirty(true);setPreview(false);setFailure(false);setMessage('');}
  function sourceEdit(index,key,value){const data=structuredClone(inputRef.current||emptySetup(context.project.projectId,scheme));data.sources[index][key]=value;edit(data);}
  function fileEdit(index,fileIndex,key,value){const data=structuredClone(inputRef.current);data.sources[index].files[fileIndex][key]=value;edit(data);}
  const cadReadOptions=()=>({convertDwg:file=>convertDwgFile({projectId:context.project.projectId,csrfToken:context.csrfToken,isCurrent:()=>current.current&&callbacks.current.epoch===context.epoch},file)});
  async function addFiles(files,index,drawing=false){
    if(busyRef.current)return;busyRef.current=true;setBusy(true);
    try{let data=structuredClone(inputRef.current||emptySetup(context.project.projectId,scheme));
      const uploads=[];for(const file of files){if(drawing&&/\.dwg$/i.test(file.name))setMessage('正在转换并检查 DWG 原图…');uploads.push(await readSetupFile(file,drawing,cadReadOptions()));}
      if(!current.current)return;
      if(drawing){if(data.drawings.length+uploads.length>8)throw Error('最多上传 8 份 CAD 文件。');data.drawings.push(...uploads);}
      else if(index===undefined){for(const f of uploads){const source=newSource();source.name=f.name.replace(/\.[^.]*$/,'');source.files=[f];data.sources.push(source);}}
      else data.sources[index].files.push(...uploads);
      if(data.sources.length>16||data.sources.reduce((n,s)=>n+s.files.length,0)>32)throw Error('最多 16 个通道、32 份点表；同一通道可以添加多份点表。');
      const all=[...data.drawings,...data.sources.flatMap(s=>s.files)];const total=all.reduce((n,f)=>n+(f.contentBase64?Math.floor(f.contentBase64.length*3/4):f.size||0),0);if(total>8*1024*1024)throw Error('全部原始文件合计不得超过 8 MiB。');
      edit(data);
    }catch(error){errorMessage(error);}finally{busyRef.current=false;setBusy(false);}
  }
  async function replaceFile(file,index,j,drawing=false){
    if(!file||busyRef.current)return;busyRef.current=true;setBusy(true);
    try{if(drawing&&/\.dwg$/i.test(file.name))setMessage('正在转换并检查 DWG 原图…');const next=await readSetupFile(file,drawing,cadReadOptions());if(!current.current)return;const data=structuredClone(inputRef.current);const files=drawing?data.drawings:data.sources[index].files;const prior=files[j];files[j]={...next,fileId:prior.fileId,mapping:prior.mapping,defaults:prior.defaults,sheetName:prior.sheetName,headerRow:prior.headerRow};edit(data);}
    catch(error){errorMessage(error);}finally{busyRef.current=false;setBusy(false);}
  }
  function removeSource(index){const data=structuredClone(inputRef.current);data.sources.splice(index,1);edit(data);}
  function removeFile(index,j){const data=structuredClone(inputRef.current);data.sources[index].files.splice(j,1);edit(data);}
  async function initializeAndSave(){
    let info=snapshot.current;let id=revision.current||context.revisionId;
    const project=context.project;
    if(!id||(!info?.setup&&project.status==='pending_activation'&&!project.activeRevisionId)){
      id=id||'draft-'+crypto.randomUUID();
      const result=await client.initialize({revisionId:id,expectedProjectRowVersion:info?.projectRowVersion||project.rowVersion,name:name.trim()||project.name,scheme});
      revision.current=id;info=await client.read(id);setLoaded(info);
    }else if(!info){info=await client.read(id);setLoaded(info);}
    const data=structuredClone(inputRef.current||emptySetup(project.projectId,scheme));data.scheme=scheme;
    const saved=await client.save({revisionId:id,expectedRevisionRowVersion:info.revisionRowVersion,expectedSetupRowVersion:info.setupRowVersion,setup:data});
    const result=await client.read(id);setLoaded(result);setInput(editable(result.setup));setDirty(false);
    callbacks.current.onCommitted?.({revisionId:id,projectName:result.projectName,revisionRowVersion:saved.revisionRowVersion,generated:false});
    return {revisionId:id,expectedRevisionRowVersion:saved.revisionRowVersion,expectedSetupRowVersion:saved.setupRowVersion};
  }
  async function generate(fields,result,stage){
    setMessage('正在生成通道、逻辑点、设备和画面…');
    await client.generate({...fields,...(stage?{stage}:{}),planSha256:result.planSha256,planToken:result.planToken,planCreatedAtUtc:result.planCreatedAtUtc});
    const info=await client.read(fields.revisionId);setLoaded(info);setInput(editable(info.setup));setDirty(false);setPlan(null);setFailure(false);setPreview(true);setCadOpen(info.setup.drawings.length>0);setMessage('工程草稿已生成。发布后开始接收实时数据。');
    callbacks.current.onCommitted?.({revisionId:info.revisionId,projectName:info.projectName,revisionRowVersion:info.revisionRowVersion,generated:true});
    await loadScenes(info.revisionId);
  }
  async function check(event){event?.preventDefault();if(!client||!scheme||busyRef.current||uncertain)return;
    busyRef.current=true;setBusy(true);setFailure(false);setMessage('正在保存资料并检查点表…');
    try{const fields=await initializeAndSave();const result=await client.plan(fields);if(!current.current)return;setPlan(result);
      if(result.ready){await generate(fields,result);}else{setDetails(true);setFailure(true);setMessage(`有 ${result.issueCount} 项需要补充，已定位到相关来源。资料已保存，可稍后继续。`);}}
    catch(error){errorMessage(error);}finally{if(current.current){busyRef.current=false;setBusy(false);}}
  }
  async function loadScenes(id=revision.current){
    const sc=createScreenClient({projectId:context.project.projectId,revisionId:id});const result=await sc.list(false);if(!current.current)return;setScenes(result.screens);
    if(result.screens.length){const first=await sc.get(result.screens[0].screenId,false);if(current.current)setScene(first.scene);}
  }
  async function selectScene(id){if(busyRef.current)return;busyRef.current=true;setBusy(true);try{const result=await createScreenClient({projectId:context.project.projectId,revisionId:revision.current}).get(id,false);if(current.current)setScene(result.scene);}catch(error){errorMessage(error);}finally{busyRef.current=false;setBusy(false);}}
  async function generateLayout(){if(!client||busyRef.current||dirty||uncertain)return;busyRef.current=true;setBusy(true);setFailure(false);setMessage('正在从图纸提取建筑轮廓并生成临时设备位置…');try{
    const state=await client.read(revision.current),fields={revisionId:state.revisionId,expectedRevisionRowVersion:state.revisionRowVersion,expectedSetupRowVersion:state.setupRowVersion};
    const result=await client.plan({...fields,stage:'layout'});if(!result.ready)throw Error(result.issues.map(issue=>issue.message).slice(0,3).join('；'));
    await generate(fields,result,'layout');setPlacementReference(null);setCadOpen(true);setMessage('轮廓平面与临时布点已保存到草稿；待定位设备可直接拖动调整。');
  }catch(error){errorMessage(error);}finally{busyRef.current=false;if(current.current)setBusy(false);}}
  function resolve(key,value){const data=structuredClone(inputRef.current);data.resolutions[key]=value;edit(data);}
  const project=context.project,ready=!!project&&!context.loading;
  const initial=project?.status==='pending_activation'&&!project?.activeRevisionId&&!loaded?.setup;
  const data=input||emptySetup(project?.projectId||'',scheme);
  const disabled=busy||context.locked||uncertain||cadPending||runtimePending;
  const pdfStructure=!!loaded?.setup?.auxiliaryDraft&&loaded.setup.drawings.some(f=>f.format==='pdf');
  const needsDraft=project?.activeRevisionId&&!context.revisionId;
  const chooseDraft=!context.revisionId&&context.drafts?.length>0&&(context.drafts.length>1||context.draftMore);
  if(!context.visible)return null;
  if(ready&&!chooseDraft&&!needsDraft&&!preview&&scheme==='auxiliary'&&(!loaded?.setup||loaded.setup.auxiliaryDraft||(!loaded.setup.sources.length&&!loaded.setup.drawings.length&&!loaded.generationCurrent)))return <AuxiliaryCreation context={context} initialState={loaded} onBack={()=>{setScheme('');setInput(null);}} onPreview={async state=>{await load(state.revisionId);}}/>;
  return <div className="project-setup">
    <header className="ps-heading"><div><div className="ps-eyebrow">工程配置</div><h1>{preview?'工程预览':scheme?'配置工程资料':'开始配置当前工程'}</h1><p>{preview?'以下画面来自已保存的工程草稿，数值在发布并完成同步后显示。':'先提供点表，系统自动检查并生成基础配置。需要补充的信息会在检查后展开。'}</p></div>
      {project&&<span className="ps-tag">{project.activeRevisionId?'已有运行配置':'尚未发布'}</span>}</header>
    {!ready?<p role="status">{context.loading?'正在读取工程…':context.directoryMessage||'当前没有可配置的工程，请联系管理员分配工程权限。'}</p>:<>
      {context.projects?.length>1&&<label>当前工程<select value={project.projectId} disabled={disabled||dirty} onChange={e=>callbacks.current.onProjectChange?.(e.target.value)}>{context.projects.map(p=><option key={p.projectId} value={p.projectId}>{p.name}</option>)}</select></label>}
      <div className="ps-toolbar">{context.revisionId&&<button type="button" disabled={disabled} onClick={()=>void load()}>重新读取已保存资料</button>}<button type="button" disabled={disabled||dirty} onClick={()=>callbacks.current.onAdvanced?.('acquisition')}>详细配置</button>{project.activeRevisionId&&<button type="button" disabled={disabled||dirty} onClick={()=>callbacks.current.onRuntime?.()}>进入运行监控</button>}</div>
      {chooseDraft?<div className="ps-card"><h2>继续已保存的编辑版本</h2><p>选择要继续的草稿后，读取其点表与配置资料。</p>{context.drafts.map(draft=><div className="ps-drawing" key={draft.revisionId}><span>编辑版本 {draft.revisionNumber} · {draft.changeNote||draft.revisionId}</span><button type="button" disabled={disabled} onClick={()=>callbacks.current.onSelectDraft?.(draft)}>继续配置</button></div>)}{context.draftMore&&<button type="button" disabled={disabled} onClick={()=>callbacks.current.onMoreDrafts?.()}>加载更早的编辑版本</button>}</div>:needsDraft?<div className="ps-card"><h2>{project.name}</h2><p>当前工程已有已发布配置，先准备编辑版本，再导入点表。</p><button className="ps-primary" disabled={disabled} onClick={()=>callbacks.current.onStartEditing?.()}>开始编辑当前工程</button></div>:!scheme?<div className="ps-modes" aria-label="选择业务类型">{modes.map(([key,title,description])=><button key={key} type="button" disabled={disabled} onClick={()=>{setScheme(key);setInput(emptySetup(project.projectId,key));setName(project.name==='默认工程'?'':project.name);}}><span className="ps-mode-icon">{key==='forward'?'⇄':key==='auxiliary'?'▦':'▤'}</span><strong>{title}</strong><span>{description}</span><small>选择并开始配置 →</small></button>)}</div>:preview?<>
        <div className="ps-preview-bar"><div><strong>{loaded?.projectName}</strong><span className="ps-tag">草稿预览 · 待发布</span></div><div><button type="button" disabled={disabled} onClick={()=>setPreview(false)}>返回资料配置</button><button disabled={disabled} onClick={()=>callbacks.current.onAdvanced?.('screens')}>{scheme==='auxiliary'?'图元画面（备选）':'编辑监视画面'}</button><button className="ps-primary" disabled={disabled} onClick={()=>callbacks.current.onPublish?.()}>检查并发布</button></div></div>
        <div className="ps-stats">{[['采集通道',loaded?.channelCount],['逻辑点',loaded?.pointCount],[scheme==='auxiliary'?'备选图元画面':'监视画面',loaded?.screenCount]].map(([label,count])=><div key={label}><strong>{count||0}</strong><span>{label}</span></div>)}</div>
        {loaded?.setup?.auxiliaryDraft&&<AuxiliaryRuntime key={JSON.stringify([project.projectId,loaded.revisionId,context.epoch])} context={{projectId:project.projectId,revisionId:loaded.revisionId,csrfToken:context.csrfToken,locked:busy||context.locked||uncertain||cadPending,onSessionExpired:context.onSessionExpired}} state={loaded} onPendingChange={setRuntimePending} onSaved={async info=>{setLoaded(info);setInput(editable(info.setup));setPreview(true);callbacks.current.onCommitted?.({revisionId:info.revisionId,projectName:info.projectName,revisionRowVersion:info.revisionRowVersion,generated:info.generationCurrent});}}/>}
        {pdfStructure&&<div className="ps-toolbar"><button type="button" disabled={disabled||dirty} onClick={()=>void generateLayout()}>从图纸生成轮廓与临时布点</button><small>保留人工位置，生成结果只保存到草稿。</small></div>}{!!loaded?.setup?.drawings.length&&<div className="ps-toolbar"><button type="button" disabled={disabled} aria-pressed={!cadOpen} onClick={()=>setCadOpen(false)}>{pdfStructure?'固定业务页面':'监视画面预览'}</button><button type="button" disabled={disabled} aria-pressed={cadOpen} onClick={()=>setCadOpen(true)}>{pdfStructure?'平面图与点位布置':'CAD 底图与设备定位'}</button></div>}
        {cadOpen&&pdfStructure?<CadEngineeringPanel key={JSON.stringify([loaded.revisionId,placementReference?.screenId])} context={{projectId:project.projectId,revisionId:loaded.revisionId,csrfToken:context.csrfToken,locked:busy||context.locked||uncertain,placement:true,openReference:placementReference,onSessionExpired:context.onSessionExpired}} onPendingChange={setCadPending} onSaved={async()=>{const info=await client.read(revision.current);if(!current.current)return;setLoaded(info);setInput(editable(info.setup));await loadScenes(info.revisionId);callbacks.current.onCommitted?.({revisionId:info.revisionId,projectName:info.projectName,revisionRowVersion:info.revisionRowVersion,generated:true});}}/>:cadOpen&&loaded?.setup?.drawings.length?<CadEngineeringPanel context={{projectId:project.projectId,revisionId:revision.current,csrfToken:context.csrfToken,locked:busy||context.locked||uncertain,onSessionExpired:context.onSessionExpired}} drawings={loaded.setup.drawings} onPendingChange={setCadPending} onSaved={async()=>{const info=await client.read(revision.current);if(!current.current)return;setLoaded(info);setInput(editable(info.setup));await loadScenes(info.revisionId);callbacks.current.onCommitted?.({revisionId:info.revisionId,projectName:info.projectName,revisionRowVersion:info.revisionRowVersion,generated:true});}}/>:scheme==='auxiliary'?<AuxiliaryPreview context={{projectId:project.projectId,revisionId:loaded.revisionId,refreshVersion:loaded.revisionRowVersion,onSessionExpired:context.onSessionExpired}} projectName={loaded.projectName} onOpenPlacement={reference=>{setPlacementReference(reference);setCadOpen(true);}}/>:scenes.length>0?<div className="ps-preview"><nav aria-label="生成的监视画面">{scenes.map(s=><button key={s.screenId} aria-current={scene?.screenId===s.screenId?'page':undefined} disabled={busy} onClick={()=>void selectScene(s.screenId)}>{s.name}</button>)}</nav>{scene&&<div className="ps-canvas"><SceneSvg scene={scene}/></div>}</div>:<div className="ps-card"><h2>采集配置已生成</h2><p>可进入详细配置设置转发映射，检查完成后再发布。</p></div>}
      </>:<form onSubmit={check}>
        <div className="ps-card"><div className="ps-card-title"><h2>工程资料</h2><button type="button" disabled={disabled||!!loaded?.setup||dirty} onClick={()=>setScheme('')}>更换业务类型</button></div>
          <div className="ps-field"><label htmlFor="ps-name">工程名称</label><input id="ps-name" maxLength={128} value={name} required disabled={disabled||!initial} onChange={e=>{setName(e.target.value);setDirty(true);}} placeholder="例如：110kV 城南站辅控系统"/><small>{modes.find(m=>m[0]===scheme)?.[1]} · 一个当前工程，按来源添加采集通道。</small></div>
          <div className="ps-field"><label htmlFor="ps-files">点表文件 <span className="ps-required">必填</span></label><div className="ps-upload"><strong>选择一个或多个点表</strong><p>首次批量选择的每个文件各建一条采集通道；同一装置的分表可在通道内追加。</p><input id="ps-files" type="file" multiple accept=".csv,.tsv,.xlsx" disabled={disabled} onChange={e=>{void addFiles([...e.target.files]);e.target.value='';}}/><small>UTF-8 CSV / TSV、XLSX · 单文件 2 MiB · 本次最多 2000 行</small></div></div>
          {data.sources.map((source,index)=><section className="ps-source" key={source.channelId} aria-label={`采集来源 ${index+1}`}><div className="ps-source-title"><strong>通道 {index+1} · {source.name}</strong><span>{source.files.length} 份点表</span><button type="button" disabled={disabled} onClick={()=>removeSource(index)}>移除来源</button></div>
            <div className="ps-files">{source.files.map((f,j)=><div key={f.fileId}><span>{f.name}</span><label className="ps-file-action">替换点表<input aria-label={`替换 ${f.name}`} type="file" accept=".csv,.tsv,.xlsx" disabled={disabled} onChange={e=>{void replaceFile(e.target.files[0],index,j);e.target.value='';}}/></label><button type="button" disabled={disabled} onClick={()=>removeFile(index,j)}>移除</button></div>)}</div>
            <label className="ps-file-action">＋ 为此通道追加分表<input type="file" multiple accept=".csv,.tsv,.xlsx" disabled={disabled} onChange={e=>{void addFiles([...e.target.files],index);e.target.value='';}}/></label>
            <details open={details&&plan?.issues.some(issue=>issue.channelId===source.channelId)||undefined}><summary>通道参数与点表映射{details&&plan?.issues.some(issue=>issue.channelId===source.channelId)?' · 请补充检查提示中的项目':''}</summary><fieldset disabled={disabled}><p>此处明确填写的连接参数优先于点表；留空则从点表读取。</p><div className="ps-grid">
              <label>通道名称<input maxLength={128} value={source.name} onChange={e=>sourceEdit(index,'name',e.target.value)}/></label><label>厂家 / 来源<input maxLength={128} value={source.vendor} onChange={e=>sourceEdit(index,'vendor',e.target.value)}/></label>
              <label>采集协议<select value={source.protocolId} onChange={e=>sourceEdit(index,'protocolId',e.target.value)}><option value="iec104">IEC 60870-5-104</option><option value="iec61850">IEC 61850（自动生成待支持）</option><option value="modbus-tcp">Modbus TCP（自动生成待支持）</option><option value="other">其他（手工配置）</option></select></label>
              <label>采集节点<select value={source.nodeId} onChange={e=>sourceEdit(index,'nodeId',e.target.value)}><option value="">从点表读取 / 唯一节点自动匹配</option>{loaded?.nodeIds.map(n=><option key={n} value={n}>{n}</option>)}</select></label>
              <label>装置 IP 地址<input value={source.remoteAddress} maxLength={253} placeholder="从点表读取或在此填写" onChange={e=>sourceEdit(index,'remoteAddress',e.target.value)}/></label>
              <label>端口<input type="number" min="0" max="65535" value={source.port||''} placeholder="例如 2404" onChange={e=>sourceEdit(index,'port',Number(e.target.value))}/></label>
              <label>公共地址<input type="number" min="0" max="65535" value={source.commonAddress||''} placeholder="例如 1" onChange={e=>sourceEdit(index,'commonAddress',Number(e.target.value))}/></label>
              <label>装置时区<input value={source.stationTimeZone} maxLength={128} placeholder="例如 Asia/Shanghai" onChange={e=>sourceEdit(index,'stationTimeZone',e.target.value)}/></label>
              <label>默认设备编码<input value={source.equipmentCode} maxLength={128} placeholder="点表没有设备列时填写" onChange={e=>sourceEdit(index,'equipmentCode',e.target.value)}/></label><label>默认设备名称<input value={source.equipmentName} maxLength={128} onChange={e=>sourceEdit(index,'equipmentName',e.target.value)}/></label>
              <label>默认设备类别<select value={source.category} onChange={e=>sourceEdit(index,'category',e.target.value)}>{categories.map(([key,label])=><option key={key} value={key}>{label}</option>)}</select></label><label>站点编码<input maxLength={128} value={source.stationCode} onChange={e=>sourceEdit(index,'stationCode',e.target.value)}/></label><label>站点名称<input maxLength={128} value={source.stationName} onChange={e=>sourceEdit(index,'stationName',e.target.value)}/></label>
            </div>{source.files.map((f,j)=>{const evidence=plan?.files.find(e=>e.fileId===f.fileId);return <details key={f.fileId} className="ps-mapping"><summary>{f.name} · 字段映射与默认值</summary><div className="ps-grid"><label>表头行<input type="number" min="1" max="100" value={f.headerRow} onChange={e=>fileEdit(index,j,'headerRow',Number(e.target.value))}/></label>{f.format==='xlsx'&&<label>工作表名称<input value={f.sheetName} list={`sheets-${f.fileId}`} onChange={e=>fileEdit(index,j,'sheetName',e.target.value)}/><datalist id={`sheets-${f.fileId}`}>{evidence?.sheets?.map(s=><option key={s.name} value={s.name}/>)}</datalist></label>}</div><div className="ps-map-table"><table><thead><tr><th>字段</th><th>点表列（留空为自动识别）</th><th>缺省值（点表未提供时使用）</th></tr></thead><tbody>{Object.entries(columns).map(([key,label])=><tr key={key}><th scope="row">{label}</th><td><select aria-label={`${label}列`} value={f.mapping[key]??''} onChange={e=>{const mapping={...f.mapping};if(e.target.value==='')delete mapping[key];else mapping[key]=Number(e.target.value);fileEdit(index,j,'mapping',mapping);}}><option value="">自动识别</option><option value="-1">忽略点表列，使用默认值</option>{evidence?.headers?.map(h=><option key={h.index} value={h.index}>{h.index+1}. {h.name}</option>)}</select></td><td><input aria-label={`${label}默认值`} maxLength={256} value={f.defaults[key]||''} onChange={e=>fileEdit(index,j,'defaults',{...f.defaults,[key]:e.target.value})}/></td></tr>)}</tbody></table></div></details>;})}</fieldset></details>
          </section>)}
          <div className="ps-field"><label htmlFor="ps-cad">CAD 文件 <span>可选</span></label><input id="ps-cad" type="file" multiple accept=".dxf,.dwg" disabled={disabled} onChange={e=>{void addFiles([...e.target.files],undefined,true);e.target.value='';}}/><small>DXF / DWG · 单份 2 MiB，原始文件合计 8 MiB。DWG 由服务器转换，保留原件；生成后配置图层、底图与设备位置。</small>{data.drawings.map((f,j)=><div className="ps-drawing" key={f.fileId}><span>{f.name}{!f.contentBase64&&<a href={'/api/v1/engineering/file?'+new URLSearchParams({projectId:project.projectId,revisionId:revision.current,fileId:f.fileId})}> 下载原图</a>}</span><label className="ps-file-action">替换原图<input type="file" accept=".dxf,.dwg" disabled={disabled} aria-label={`替换原图 ${f.name}`} onChange={e=>{void replaceFile(e.target.files[0],undefined,j,true);e.target.value='';}}/></label><button type="button" disabled={disabled} onClick={()=>{const next=structuredClone(data);next.drawings.splice(j,1);edit(next);}}>移除</button></div>)}</div>
        </div>
        {plan?.issues.length>0&&<section className="ps-issues" aria-label="需要补充的配置"><h2>补充这些信息后继续</h2>{plan.issues.map((issue,n)=><div key={n}><p>{data.sources.find(s=>s.channelId===issue.channelId)?.name}{issue.row>0?` · 第 ${issue.row} 行`:''}：{issue.message}</p>{issue.resolutionKey&&<select aria-label={`处理差异 ${n+1}`} value={data.resolutions[issue.resolutionKey]||''} disabled={disabled} onChange={e=>resolve(issue.resolutionKey,e.target.value)}><option value="">请选择处理方式</option>{issue.code==='SOURCE_REMOVED'?<option value="retain">保留已有配置</option>:<><option value="keep_manual">保留人工配置</option><option value="use_source">采用此次来源配置</option></>}</select>}</div>)}{plan.issuesTruncated&&<p>其余问题将在本批修正后继续显示。</p>}</section>}
        <div className="ps-footer"><p>保存与生成只修改草稿。发布前可检查连接参数、点位和画面。</p><button className="ps-primary" type="submit" disabled={disabled||!data.sources.length||!name.trim()}>{busy?'处理中…':'检查并生成工程'}</button></div>
      </form>}
    </>}
    {message&&<p className={failure?'ps-message ps-error':'ps-message'} role={failure?'alert':'status'}>{message}</p>}
  </div>;
}
