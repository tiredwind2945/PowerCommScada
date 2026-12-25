import React,{useEffect,useLayoutEffect,useMemo,useRef,useState} from 'react';
import {StandardPointsDialog} from './StandardPointsDialog.jsx';
import {refreshPointReview} from './standard-point-review.mjs';
import {EditorDialog} from './ComponentPanels.jsx';
import {SceneSvg} from './SceneSvg.jsx';
import {StationDialog} from './StationDialog.jsx';
import {assertPrimaryVersion} from './primary-draft.mjs';
import {semanticEqual} from './common-selection-value.mjs';
import {suggestStandard} from './standard-schemes.mjs';
import {sectionLabel,allFeeders,newSection,numberedPlan,numberNewFeeders,resizeFeeders,initialScheme,
  rolesForStation,roleStatus,previewStandard} from './standard-editor.mjs';
import './standard-scheme.css';

const stages=['方案参数','核对设备','接线预览'];
const modes={append:'仅补缺与扩建',local:'局部重排',reflow:'方案整体重排'};
const busName=(s,i,roles)=>roles.buses.find(n=>n.nodeId===s.nodeId)?.name || s.name || sectionLabel(i)+'母线';
const patchSection=(plan,index,patch)=>({...plan,sections:plan.sections.map((s,i)=>i===index?{...s,...patch}:s)});

// This diagram shows the selected roles only. It never creates catalogue
// devices, point bindings, or a scene that could be submitted.
function SchemeSketch({plan,roles}) {
  const split=plan.sections.length===2;
  const gap=128,pitch=76;
  let right=40;
  const bars=plan.sections.map((s,i)=>{
    const count=Math.max(1,s.feeders.length+s.spares);
    const x=right,end=x+Math.max(210,count*pitch);
    right=end+gap;
    return {x,end,center:(x+end)/2,step:(end-x)/count,count,s,i};
  });
  const width=bars.at(-1).end+40;
  const marker=(x,y)=><rect x={x-10} y={y-10} width={20} height={20} fill="white" stroke="#28527b" strokeWidth="2"/>;
  return <div className="sc-scheme-sketch">
    <svg role="img" aria-label="间隔排列示意" viewBox={'0 0 '+width+' 372'} style={{minWidth:Math.max(420,width*.62)}}>
      {split && <g>
        <path d={'M'+bars[0].end+' 136h'+gap} stroke="#28527b" strokeWidth="2"/>
        {marker(bars[0].end+gap/2,136)}
        <text x={bars[0].end+gap/2} y="174">分段</text>
      </g>}
      {bars.map(({x,end,center,step,count,s,i})=>{
        const left=split && !i?s.spares:0;
        const caption=busName(s,i,roles);
        return <g key={i}>
          {s.incoming && <>
            <path d={'M'+center+' 47V136'} stroke="#28527b" strokeWidth="2"/>
            <circle cx={center} cy="47" r="4" fill="#28527b"/>
            {marker(center,89)}
            <text x={center} y="31">{i+1} 号进线</text>
          </>}
          <text x={x} y="121" textAnchor="start">{caption.length>5?caption.slice(0,5)+'…':caption}</text>
          <path d={'M'+x+' 136H'+end} stroke="#175dba" strokeWidth="6"/>
          {Array.from({length:count},(_,j)=>{
            const a=x+step*(j+.5),f=s.feeders[j-left];
            if (!f) return s.spares?<g key={j}>
              <rect x={a-24} y="162" width="48" height="142" rx="5" fill="#f5f8fb" stroke="#91a8c0" strokeDasharray="5 4"/>
              <text x={a} y="332">预留</text></g>:null;
            const assigned=f.isolatorId && f.breakerId;
            return <g key={j}>
              <path d={'M'+a+' 136V302'} stroke="#28527b" strokeWidth="2"/>
              <circle cx={a} cy="136" r="5" fill="#175dba"/>
              <circle cx={a} cy="188" r="9" fill="white" stroke="#28527b" strokeWidth="2"/>
              <circle cx={a} cy="220" r="4" fill="#28527b"/>
              {marker(a,257)}
              <circle cx={a} cy="302" r="4" fill="#28527b"/>
              <text x={a} y="332">{String(f.number).length>6?'…'+String(f.number).slice(-5):f.number}</text>
              {!assigned && <text className="sc-scheme-pending" x={a} y="356">待选</text>}
            </g>;
          })}
        </g>;
      })}
    </svg>
  </div>;
}

// Do not discard established assignments while a count is being retyped.
function ColumnCount({label,value,disabled,onChange}) {
  const [text,edit]=useState(null);
  return <input type="number" min="0" max="51" aria-label={label} value={text??value} disabled={disabled}
    onChange={e=>edit(e.target.value)} onBlur={e=>{
      const count=e.target.valueAsNumber;
      edit(null);
      if (Number.isInteger(count) && count>=0 && count<=51 && count!==value) onChange(count);
    }}/>;
}

function Parameters({plan,roles,build,change}) {
  const split=plan.sections.length===2;
  function choose(count) {
    if ((count===2)===split) return;
    const first=plan.sections[0];
    const sections=[{...first,name:first.nodeId?first.name:count===2?'Ⅰ段母线':'母线'}];
    if (count===2) sections.push(newSection(1,true));
    change(numberNewFeeders({...plan,sections,tieId:''}));
  }
  function renumber(first) {
    if (!/^\d{1,10}$/.test(first)) return;
    change(numberedPlan({...plan,sections:plan.sections.map(s=>({...s,
      feeders:s.feeders.map(f=>({...f,number:undefined}))}))},first));
  }
  return <>
    <div className="sc-primary-actions sc-scheme-type">
      <label>接线方式<select aria-label="接线方式" disabled={!build} value={plan.sections.length} onChange={e=>choose(Number(e.target.value))}>
        <option value="1">单母线</option><option value="2">单母线分段</option>
      </select></label>
      {build && <label>起始编号<input aria-label="出线起始编号" inputMode="numeric" maxLength="10"
        disabled={allFeeders(plan).some(f=>f.breakerId || f.isolatorId)}
        defaultValue={plan.first} onBlur={e=>{if (/^\d{1,10}$/.test(e.target.value)) renumber(e.target.value);else e.target.value=plan.first;}}/></label>}
    </div>
    <div className="sc-primary-scroll sc-scheme-sections">
      {plan.sections.map((s,i)=>{
        const name=sectionLabel(i);
        const update=patch=>change(patchSection(plan,i,patch));
        return <section key={i}>
          <header><strong>{name}</strong>
            <label><input type="checkbox" aria-label={name+'设置进线'} disabled={!build} checked={!!s.incoming}
              onChange={e=>update({incoming:e.target.checked?{equipmentId:'',sourceId:''}:null})}/>设置进线</label>
          </header>
          {build && !!roles.buses.length && <label>接入母线
            <select aria-label={name+'接入母线'} value={s.nodeId} onChange={e=>update({nodeId:e.target.value})}>
              <option value="">自动识别或新增</option>
              {roles.buses.map(n=><option key={n.nodeId} value={n.nodeId}>{n.name} · {n.nodeId}</option>)}
            </select>
          </label>}
          <label>母线名称<input aria-label={name+'母线名称'} maxLength="128" disabled={!build || !!s.nodeId}
            value={s.nodeId?busName(s,i,roles):s.name || ''} onChange={e=>update({name:e.target.value})}/></label>
          <div className="sc-scheme-counts">
            <label>出线回数<ColumnCount label={name+'出线回数'} value={s.feeders.length}
              disabled={!build} onChange={count=>change(resizeFeeders(plan,i,count))}/></label>
            <label>预留列数<ColumnCount label={name+'预留列数'} value={s.spares} onChange={spares=>update({spares})}/></label>
          </div>
        </section>;
      })}
    </div>
    <span>预留列只留出图面空间。减少回数不会删除已建模的设备或接线。</span>
  </>;
}

function EquipmentSelect({label,kind,roles,value,choose,status,build}) {
  const [open,show]=useState(false);
  const options=roles[kind];
  const list=options.length>100 && !open ? value?[value]:[] : options;
  return <select aria-label={label} data-missing={!value} aria-invalid={status.duplicates.has(value)} disabled={!build}
    value={value} onChange={e=>choose(e.target.value)} title={roles.label.get(value) || label}
    onFocus={()=>show(true)} onBlur={()=>show(false)}>
    <option value="">选择{kind==='breaker'?'断路器':'隔离开关'}</option>
    {list.map(id=><option key={id} value={id}>{roles.label.get(id)}</option>)}
  </select>;
}

function NodeChoice({label,value,name,placeholder,nodes,choose}) {
  return <div className="sc-scheme-nodes">
    <label>{label}<select aria-label={label+'节点'} value={value || ''} onChange={e=>choose(e.target.value,'')}>
      <option value="">自动识别或新增</option>
      {nodes.map(n=><option key={n.nodeId} value={n.nodeId}>{n.name} · {n.nodeId}</option>)}
    </select></label>
    {!value && <input aria-label={label+'新节点名'} value={name || ''} placeholder={placeholder} maxLength="128"
      onChange={e=>choose('',e.target.value)}/>}
  </div>;
}

function Devices({plan,roles,build,status,change,suggest,mode,feederIds,pick}) {
  const [expanded,expand]=useState('');
  const more=key=>expand(old=>old===key?'':key);
  const props={roles,status,build};
  const local=mode==='local';
  return <>
    <div className="sc-primary-actions">
      <strong>{local?'选择要对齐的出线':'已选设备 '+(status.total-status.missing)+' / '+status.total}</strong>
      {build && <button className="sc-scheme-right" type="button" onClick={suggest}>按编码匹配空项</button>}
      {local && <span>已选 {feederIds.size} 回</span>}
    </div>
    <div className="sc-primary-scroll sc-scheme-devices">
      {plan.sections.length===2 && <div className="sc-scheme-input">
        <strong>分段开关</strong>
        <EquipmentSelect {...props} label="分段断路器" kind="breaker" value={plan.tieId} choose={tieId=>change({...plan,tieId})}/>
      </div>}
      {plan.sections.map((s,i)=>{
        const section=sectionLabel(i),input=s.incoming;
        const replace=patch=>change(patchSection(plan,i,patch));
        const setIn=patch=>replace({incoming:{...input,...patch}});
        return <section key={i}>
          <div className="sc-scheme-bar"><strong>{busName(s,i,roles)}</strong><span>{s.feeders.length} 回出线</span></div>
          {input && <div className="sc-scheme-input">
            <strong>{section}进线</strong>
            <EquipmentSelect {...props} label={section+'进线断路器'} kind="breaker" value={input.equipmentId}
              choose={equipmentId=>setIn({equipmentId,sourceId:'',sourceName:undefined})}/>
            {build && <button type="button" aria-label={section+'进线节点'} aria-expanded={expanded===section}
              onClick={()=>more(section)}>接点</button>}
          </div>}
          {build && expanded===section && <NodeChoice label={section+'电源侧'} nodes={roles.nodes} value={input.sourceId}
            name={input.sourceName} placeholder={i+1+' 号电源侧'}
            choose={(sourceId,name)=>setIn({sourceId,sourceName:name||undefined})}/>}
          {!!s.feeders.length && <div className="sc-scheme-row sc-scheme-head"><span>编号</span><span>隔离开关</span><span>断路器</span><span>{build?'接点':'顺序'}</span></div>}
          {s.feeders.map((f,j)=>{
            const key=section+'出线 '+(j+1);
            const patch=data=>replace({feeders:s.feeders.map((item,k)=>k===j?{...item,...data}:item)});
            function move(by) {
              const feeders=[...s.feeders];
              feeders.splice(j+by,0,...feeders.splice(j,1));
              replace({feeders});
              expand('');
            }
            return <React.Fragment key={key}>
              <div className="sc-scheme-row">
                {local?<label><input type="checkbox" aria-label={'重排 '+f.number+' 回'} checked={feederIds.has(f.breakerId)}
                  onChange={e=>{const next=new Set(feederIds);if(e.target.checked)next.add(f.breakerId);else next.delete(f.breakerId);pick(next);}}/>{f.number}</label>:
                  build?<input value={f.number} aria-label={key+'编号'} maxLength="12" inputMode="numeric" disabled={!!(f.isolatorId || f.breakerId)}
                    onChange={e=>patch({edited:true,number:e.target.value.replace(/\D/g,'')})}/>:<span>{f.number}</span>}
                <EquipmentSelect {...props} label={key+'隔离开关'} kind="disconnector" value={f.isolatorId}
                  choose={isolatorId=>patch({isolatorId,middleId:'',middleName:undefined})}/>
                <EquipmentSelect {...props} label={key+'断路器'} kind="breaker" value={f.breakerId}
                  choose={breakerId=>patch({breakerId,middleId:'',endId:'',middleName:undefined,endName:undefined})}/>
                {build?<button type="button" aria-label={key+'接点'} aria-expanded={expanded===key}
                  onClick={()=>more(key)}>接点</button>:!local && <div className="sc-scheme-sort">
                    <button type="button" aria-label={key+'前移'} disabled={!j} onClick={()=>move(-1)}>↑</button>
                    <button type="button" aria-label={key+'后移'} disabled={j+1===s.feeders.length} onClick={()=>move(1)}>↓</button>
                  </div>}
              </div>
              {build && expanded===key && <>
                <NodeChoice label="中间点" nodes={roles.nodes} value={f.middleId} name={f.middleName} placeholder={f.number+' 中间点'}
                  choose={(middleId,name)=>patch({middleId,middleName:name||undefined})}/>
                <NodeChoice label="线路侧" nodes={roles.nodes} value={f.endId} name={f.endName} placeholder={f.number+' 线路侧'}
                  choose={(endId,name)=>patch({endId,endName:name||undefined})}/>
                <div className="sc-primary-actions sc-scheme-move">
                  <button type="button" disabled={!j} onClick={()=>move(-1)}>向前移一列</button>
                  <button type="button" disabled={j+1===s.feeders.length} onClick={()=>move(1)}>向后移一列</button>
                </div>
              </>}
            </React.Fragment>;
          })}
        </section>;
      })}
    </div>
    {build && <span>按本站同类型设备的唯一编码匹配 IN1、IN2、SEC、QS101、QF101 等空项。已有接线保持原端子方向。</span>}
  </>;
}

export function Changes({result,roles,focus,selected}) {
  const readings=result.measurements?.readings;
  const [tab,show]=useState(readings?'points':result.versions?.length?'versions':result.joint?'wiring':'changes');
  return <>
    <div className="sc-primary-actions sc-sp-change-tabs">
      {!!result.versions?.length && <button type="button" aria-pressed={tab==='versions'} onClick={()=>show('versions')}>方案差异 {result.versions.length}</button>}
      <button type="button" aria-pressed={tab==='wiring'} onClick={()=>show('wiring')}>设备接线 {result.connections.length}</button>
      <button type="button" aria-pressed={tab==='changes'} onClick={()=>show('changes')}>图面变化 {result.changes.length}</button>
      {readings && <button type="button" aria-pressed={tab==='points'} onClick={()=>show('points')}>测点与量测 {readings.length}</button>}
    </div>
    <div className="sc-primary-scroll">
      {result.issues.map((message,i)=><p className="sc-primary-warning" key={i}>{message}</p>)}
      {tab==='points'?readings.map((c,i)=><button key={i} type="button" className="sc-primary-change"
        aria-pressed={selected===c.elementId} onClick={()=>focus(c.elementId)}>
        <strong data-warn={c.warning}>{c.action}</strong><span>{c.detail}<small>{c.source}</small></span>
      </button>):tab==='wiring'?result.connections.map(c=><button key={c.id} type="button" className="sc-primary-change"
        disabled={!c.elementId} aria-pressed={selected===c.elementId} onClick={()=>focus(c.elementId)}>
        <strong>{c.changed?'补建':'保留'}</strong>
        <span>{roles.label.get(c.id)}<small>{c.detail}</small></span>
      </button>):tab==='versions' || result.changes.length?(tab==='versions'?result.versions:result.changes).map((c,i)=>
        <button type="button" key={i} className="sc-primary-change" disabled={!c.elementId}
          aria-pressed={selected===c.elementId} onClick={()=>focus(c.elementId)}>
          <strong data-warn={!!c.confirm}>{c.action}</strong><span>{c.detail}</span>
        </button>):<p>当前更新方式没有产生图面变化。</p>}
    </div>
  </>;
}

export function Diagram({scene,result,focus,selected,plan,roles}) {
  const [before,compare]=useState(false),[zoom,setZoom]=useState(1);
  const paper=useRef();
  useLayoutEffect(()=>{
    if (!selected) return;
    compare(false);
    if (result.scene.width>1600) setZoom(old=>old===1?3:old);
  },[selected,result]);
  useLayoutEffect(()=>{
    const box=paper.current;
    if (!result || !box) return;
    const target=selected && box.querySelector('[data-element-id="'+CSS.escape(selected)+'"]');
    if (target) {
      const a=box.getBoundingClientRect(),b=target.getBoundingClientRect();
      box.scrollBy(b.left-a.left+(b.width-a.width)/2,b.top-a.top+(b.height-a.height)/2);
    } else {
      box.scrollTo((box.scrollWidth-box.clientWidth)/2,(box.scrollHeight-box.clientHeight)/2);
    }
  },[zoom,selected,before,result]);
  const view=before?scene:result?.scene;
  return <section className="sc-primary-canvas">
    <div className="sc-primary-actions">
      {!result?<><strong>间隔排列示意</strong><span>未生成实际接线</span></>:
        <>
          <div className="sc-primary-actions">
            <button type="button" aria-pressed={before} onClick={()=>{focus('');compare(true);}}>原图</button>
            <button type="button" aria-pressed={!before} onClick={()=>compare(false)}>标准图</button>
          </div>
          {result.previous && !result.scheme?<span>原图内容保持不变</span>:
            <span>{result.deviceCount} 台设备 · {result.nodeCount} 个节点 · {result.connected} 条引线</span>}
          <select value={zoom} aria-label="标准图缩放" onChange={e=>setZoom(Number(e.target.value))}>
            <option value="1">适应窗口</option><option value="1.5">150%</option><option value="2">200%</option><option value="3">300%</option>
          </select>
        </>}
    </div>
    <div className="sc-primary-paper" ref={paper}>
      {!result?<SchemeSketch {...{plan,roles}}/>:!view.elements.length?<p>原图为空白画面。</p>:
        <div style={{width:zoom*100+'%',height:zoom*100+'%'}}>
          <SceneSvg scene={view} selection={selected?[selected]:[]} hideNavigation/>
        </div>}
    </div>
    <div className="sc-primary-actions">
      {!result?<><span>□ 断路器　○ 隔离开关　● 接点</span>
        <span>{plan.sections.length} 段 · {plan.sections.filter(s=>s.incoming).length} 路进线 · {allFeeders(plan).length} 回出线</span></>:
        <><span>{before?'原图':result.joint?'模型与画面将联合保存到草稿':'仅更新编辑区，接线模型保持不变'}</span>
          <span>{view.elements.length} 个图元　{view.width} × {view.height}</span></>}
    </div>
  </section>;
}

export function StandardSchemeDialog({base,stationId,scene,client,page,layers,context,stationTools,onClose,onApply}) {
  const {directory}=base;
  const roles=useMemo(()=>rolesForStation(directory,stationId),[directory,stationId]);
  const [initial]=useState(()=>initialScheme(directory,stationId));
  const [plan,setPlan]=useState(initial.plan),[build,setBuild]=useState(!initial.existing);
  const [stage,go]=useState(0),[mode,updateMode]=useState('append'),[feederIds,setIds]=useState(new Set());
  const [layout,preview]=useState(null),[approved,approve]=useState(false),[selected,focus]=useState('');
  const [matching,match]=useState(false),[measured,place]=useState(null);
  const result=measured || layout;
  const readings=measured?.measurements;
  const automatic=useRef(null);
  const {busy,failure,fail,review,inspect,joint,cannotSave,unchanged,submit}=useSchemeApply({
    result,base,stationId,stationTools,client,page,context,onApply,approved,approve});
  const status=roleStatus(plan);
  const station=directory.stations.find(s=>s.stationId===stationId);
  const hasPrimary=scene.elements.some(e=>e.primaryRef);
  function clear() {preview(null);place(null);approve(false);focus('');fail('');}
  function change(next) {clear();setPlan(next);}
  function suggest() {
    try {
      const matched=suggestStandard(directory,stationId,plan);
      automatic.current={original:automatic.current?.matched===plan?automatic.current.original:plan,matched};
      change(matched);
    }
    catch(e) {fail(e.message);}
  }
  function configure(value) {
    if (build===value) return;
    setBuild(value);change(initial.plan);updateMode('append');setIds(new Set());go(0);
  }
  function visit(next) {
    if (busy) return;
    fail('');focus('');approve(false);
    if (next===2 && !result) {
      try {preview(previewStandard({directory,stationId,scene,layers,plan,mode,feederIds,build}));}
      catch(e) {fail(e.message);return;}
    } else if (next===1 && !stage && build && !result) suggest();
    else if (next===0 && automatic.current?.matched===plan) {
      // Re-evaluate auto matches after changes to section sizes or numbering.
      change(automatic.current.original);
      automatic.current=null;
    }
    go(next);
  }
  if (matching) return <StandardPointsDialog result={layout} prior={measured} {...{stationId,roles,layers,page,context}}
    screens={stationTools.screens} onClose={()=>match(false)}
    onAccept={next=>{place(next);approve(false);focus('');match(false);fail('');}}/>;
  if (review) return <StationDialog {...stationTools} request={review} onClose={()=>inspect(null)}/>;
  const problem=failure || (stage===1 && (status.error || (mode==='local' && !feederIds.size?'请勾选需要对齐的出线间隔。':''))) ||
    (cannotSave?'请先保存设备目录和当前画面草稿，再重新生成并联合保存。':'');
  const visible=stage===2?result:null;
  const disabled=busy || (stage===2 && (!approved || cannotSave || unchanged)) ||
    (stage===1 && (status.error || (mode==='local' && !feederIds.size)));
  const action=busy?'正在核对…':!stage?'核对间隔设备':stage===1?'生成接线预览':joint?'进入全站联合预览':'应用到编辑区';
  return <EditorDialog title="按标准方案成图"
    description={station.name+'　/　10 kV　/　'+scene.name+'　·　目录版本 '+base.rowVersion}
    onClose={()=>{if (!busy)onClose();}} onSubmit={stage<2?()=>visit(stage+1):submit} action={action} disabled={!!disabled}>
    <div className="sc-primary-wiring sc-standard">
      <fieldset className="sc-primary-content" disabled={busy}>
        <div className="sc-primary-actions sc-scheme-nav">
          {stages.map((name,i)=><button type="button" key={i} aria-pressed={stage===i} disabled={i>stage && !result}
            onClick={()=>visit(i)}>{i+1}　{name}</button>)}
          <label className="sc-scheme-right">接线来源<select aria-label="接线来源" value={build?'build':'existing'}
            onChange={e=>configure(e.target.value==='build')}>
            <option value="existing" disabled={!initial.existing}>按现有接线排图</option>
            <option value="build">按方案补建接线</option>
          </select></label>
          <label>更新方式<select aria-label="标准图更新方式" value={mode} onChange={e=>{
            updateMode(e.target.value);clear();setIds(new Set());if (stage===2) go(1);
          }}>
            {Object.entries(modes).map(([id,name])=><option value={id} key={id}
              disabled={id==='local' && (build || !hasPrimary) || id==='reflow' && !hasPrimary}>{name}</option>)}
          </select></label>
        </div>
        <div className="sc-scheme-layout">
          <section className="sc-primary-column">
            {!!initial.notice && !stage && <div className="sc-primary-warning">{initial.notice}</div>}
            {visible && stationTools?.screens && <div className="sc-sp-summary">
              <button type="button" className="sc-sp-open" onClick={()=>{approve(false);match(true);}}>智能测点匹配</button>
              {readings?<><span>位置 +{readings.positions}　量测 +{readings.values}　保留 {readings.kept}</span>
                <button type="button" onClick={()=>{place(null);approve(false);fail('');focus('');}}>取消本次配点</button></>:
                <span>可选配开关位置、电流、功率和电压</span>}
            </div>}
            {stage===0?<Parameters {...{plan,roles,build,change}}/>:stage===1?
              <Devices {...{plan,roles,build,status,change,suggest,mode,feederIds}} pick={ids=>{clear();setIds(ids);}}/>:
              <Changes key={!!readings} {...{result,roles,focus,selected}}/>}
            {problem && <div role="alert">{problem}</div>}
            {visible && unchanged && <div role="status">本次未产生变化，无需再次应用。</div>}
            {visible && !unchanged && !cannotSave && <label className="sc-scheme-confirm">
              <input aria-label="确认标准成图" type="checkbox" checked={approved} onChange={e=>approve(e.target.checked)}/>
              {readings && result.pointReview.size?'已核对接线、测点来源、分合含义和量测位置':joint?'已核对设备、端子和补建接线范围':mode==='reflow'?'已核对方案内图元重排和引线变化':'已核对间隔及画面变化'}
            </label>}
          </section>
          <Diagram key={stage} {...{plan,scene,roles,selected,focus}} result={visible}/>
        </div>
      </fieldset>
    </div>
  </EditorDialog>;
}

export function useSchemeApply({result,base,stationId,stationTools,client,page,context,onApply,approved,approve}) {
  const [failure,fail]=useState(''),[busy,wait]=useState(false),[review,inspect]=useState(null);
  const active=useRef(null);
  useEffect(()=>()=>active.current?.abort(),[]);
  const joint=result?.joint;
  const cannotSave=joint && (!stationTools || stationTools.rowVersion==='0' || base.rowVersion==='0' || stationTools.dirty);
  const unchanged=result && !joint && !result.changed;
  async function submit() {
    if (active.current) return;
    if (!approved || !result || unchanged || cannotSave) return;
    if (joint) {
      inspect({kind:'standard',stationId,base,candidate:result.candidate,merged:result.scene,
        standardChanges:[...result.versions || [],...result.changes],pointReview:result.pointReview});
      return;
    }
    const controller=active.current=new AbortController(),{signal}=controller;
    const timeout=setTimeout(()=>controller.abort(),15000);
    wait(true);fail('');
    try {
      const current=assertPrimaryVersion(await client.draft(signal),page);
      signal.throwIfAborted();
      if (base.rowVersion!==current.rowVersion || !semanticEqual(base.directory,current.directory))
        throw Error('目录或一次接线已变化，请重新读取草稿。');
      await refreshPointReview(result.pointReview,stationTools?.screens,page,signal);
      signal.throwIfAborted();
      onApply(result.scene);
    } catch(e) {
      approve(false);fail(signal.aborted?'读取超时或授权已变化，请重新打开方案。':e.message);
      if (e.status===401) context.onSessionExpired?.();
    } finally {clearTimeout(timeout);active.current=null;wait(false);}
  }
  return {busy,failure,fail,review,inspect,joint,cannotSave,unchanged,submit};
}
