import React,{useEffect,useMemo,useRef,useState} from 'react';
import {subscribeAuthorityInvalidation} from '../../shared/lifecycle/authority-events.mjs';
import {EditorDialog} from './ComponentPanels.jsx';
import {SceneSvg} from './SceneSvg.jsx';
import {StandardPointsDialog} from './StandardPointsDialog.jsx';
import {pointTargets} from './standard-points.mjs';
import {atStation,schemeTitles} from './scheme-versions.mjs';
import {rolesForStation} from './standard-editor.mjs';
import {stationTemplate,parseStationTemplate,matchStationTemplate} from './station-template.mjs';
import {planStationBook,measureStationBook,stationBookReview} from './station-book.mjs';
import {loadStationSnapshot,commitStation} from './station-data.mjs';
import {readScreenBatch} from './batch-save.mjs';
import {ports,voltageLabel} from './electrical-model.mjs';
import './station-book.css';

const modes={split:'本站方案拆图',reuse:'跨站复用方案',file:'导入站型模板'};
const matching={auto:'唯一匹配',manual:'已指定',missing:'待选',conflict:'冲突'};
const steps=['站型与范围','目标设备','拆图预览'];
const values=items=>items.map(s=><option key={s.stationId} value={s.stationId}>{s.name} · {s.code || s.stationId}</option>);
const attempt=fn=>{try {return fn();} catch(e) {return {error:e.message};}};

function Recipe({template,selected,selectable,toggle,voltages}) {
  return <section className="sc-primary-column">
    <header><strong>接线方案</strong><span>按母线电压、分段、设备分区和出线回数分页</span></header>
    <div className="sc-primary-scroll sc-book-recipes">
      {(selectable || template?.schemes || []).map((scheme,i)=>{
        const id=scheme.instanceId || i,checked=!selectable || selected.has(id);
        const bays=scheme.bays,feeders=bays.filter(b=>b.kind==='feeder');
        const count=bays.flatMap(b=>b.devices).length;
        const volts=[...new Set(bays.flatMap(b=>b.nodes).map(n=>n.voltageV || voltages.get(n.nodeId)))].sort((a,b)=>b-a);
        const names=[['transformer','主变'],['pt','PT'],['earth','接地支路']].flatMap(([kind,label])=>{
          const n=bays.filter(b=>b.kind===kind).length;
          return n?[label+' × '+n]:[];
        });
        return <article key={id}>
          <label>{selectable && <input type="checkbox" checked={checked} onChange={()=>toggle(id)}/>}
            <strong>{scheme.name || schemeTitles[scheme.templateId]+'方案 '+(i+1)}</strong>
            <span>{schemeTitles[scheme.templateId]}　v{scheme.version}</span></label>
          <p>{volts.map(voltageLabel).join(' / ')}　·　{count} 台设备　·　{feeders.length} 回出线</p>
          {!!names.length && <p>{names.join('　　')}</p>}
        </article>;
      })}
      {!selectable?.length && !template && <p>请选择已有标准方案，或导入站型模板。</p>}
    </div>
    <span>拆图只覆盖勾选方案。共享接点按真实节点标识串联，画面跳转不会建立电气连接。</span>
  </section>;
}

function Choice({row,roles,choose}) {
  const [open,show]=useState(false);
  const ids=open || row.options.length<100?row.options:row.equipmentId?[row.equipmentId]:[];
  return <select aria-label={row.schemeName+' '+row.bayName+' '+row.label} value={row.equipmentId}
    aria-invalid={row.status==='conflict'} data-missing={!row.equipmentId}
    onChange={e=>choose(row.key,e.target.value)} onFocus={()=>show(true)} onBlur={()=>show(false)}>
    <option value="">选择目标设备</option>
    {ids.map(id=><option key={id} value={id}>{roles.label.get(id)}</option>)}
  </select>;
}

function Equipment({match,roles,choose}) {
  const [filter,narrow]=useState(false),[query,search]=useState('');
  const pending=r=>!r.equipmentId || r.status==='conflict';
  const rows=match.rows.filter(r=>(!filter || pending(r)) && [r.schemeName,r.bayName,r.label,r.code,
    roles.label.get(r.equipmentId),r.equipmentId].join(' ').toLowerCase().includes(query.trim().toLowerCase()));
  return <section className="sc-primary-column">
    <div className="sc-primary-actions">
      <strong>目标设备 {match.rows.length} 台</strong>
      <label><input type="checkbox" checked={filter} onChange={e=>narrow(e.target.checked)}/>只看待处理 {match.rows.filter(pending).length}</label>
      <input type="search" value={query} placeholder="搜索方案、间隔、编码或设备" aria-label="搜索目标设备" onChange={e=>search(e.target.value)}/>
    </div>
    <div className="sc-primary-scroll sc-scheme-devices">
      <table className="sc-book-devices">
        <thead><tr><th>方案与间隔</th><th>角色 / 建议编码</th><th>目标站设备</th><th>匹配结果</th></tr></thead>
        <tbody>{rows.map(row=><tr key={row.key}>
          <td>{row.bayName}<small>{row.schemeName}</small></td><td>{row.label}<small>{row.code}</small></td>
          <td><Choice {...{row,roles,choose}}/></td>
          <td data-pending={pending(row)}>{matching[row.status]}<small>{row.reason}</small></td>
        </tr>)}</tbody>
      </table>
      {!rows.length && <p>没有符合筛选条件的设备。</p>}
    </div>
    <span>按目标站的设备类型与唯一编码建议匹配，允许逐项改选。跨站、设备重复、间隔归属或端子冲突会阻止成图。</span>
  </section>;
}

function BookPreview({result,plan,match,clear,confirmed,approve,copy}) {
  const [id,select]=useState(''),[zoom,scale]=useState(1),[tab,show]=useState('sheets');
  const sheets=result.sheets,active=sheets.find(s=>s.scene.screenId===id) || sheets[0];
  const labels=new Map(sheets.map(s=>[s.scene.screenId,s.number+' '+s.label]));
  const names=new Map(result.candidate.primaryWiring.nodes.map(n=>[n.nodeId,n.name]));
  const issues=[...result.issues.map(message=>({message})),...plan.report.issues];
  const readings=result.measurements?.readings || [];
  const applied=result.measurements?.config.choices;
  const unplaced=result.requests.filter(({equipmentId,role})=>!applied?.has(equipmentId+'/'+role)).length;
  function visit(screenId) {select(screenId);scale(1);}
  return <div className="sc-scheme-layout">
    <section className="sc-primary-column">
      <div className="sc-primary-actions sc-book-tabs">
        {pointTargets(result).length>0 && <button type="button" className="sc-sp-open" onClick={match}>
          {copy?'跨站测点匹配':'智能测点匹配'}</button>}
        <span>{result.measurements?'已配 '+result.pointReview.size+' 个点':'模板需求 '+result.requests.length+' 项'}</span>
        {result.measurements && <button type="button" onClick={clear}>取消本次配点</button>}
      </div>
      <div className="sc-primary-actions sc-book-tabs">
        {[['sheets','画面',sheets.length],['links','端口对',result.links.length],['points','量测',readings.length],
          ['issues','校验',issues.length]].map(([key,title,count])=><button key={key} type="button"
            aria-pressed={tab===key} onClick={()=>show(key)}>{title} {count}</button>)}
      </div>
      <div className="sc-primary-scroll">
        {tab==='sheets' && sheets.map(s=><button type="button" key={s.number} className="sc-primary-change"
          aria-pressed={s===active} onClick={()=>visit(s.scene.screenId)}>
          <strong>{s.number}</strong><span>{s.title}<small>{s.deviceCount} 台设备　{ports(s.scene).length} 个端口　{s.scene.elements.filter(e=>e.binding).length} 项显示</small></span>
        </button>)}
        {tab==='links' && (result.links.length?result.links.map((link,i)=><div className="sc-book-link" key={i}>
          <strong>{names.get(link.nodeId)} · {voltageLabel(link.voltageV)}</strong>
          <div className="sc-primary-actions">{[link.from,link.to].map((key,j)=><React.Fragment key={key}>
            {j===1 && <span>↔</span>}<button type="button" aria-pressed={active.scene.screenId===key}
              onClick={()=>visit(key)}>{labels.get(key)}</button>
          </React.Fragment>)}</div>
        </div>):<p>本组画面未跨页共用接点。</p>)}
        {tab==='points' && (readings.length?readings.map((r,i)=><button key={i} type="button" className="sc-primary-change"
          onClick={()=>visit(sheets.find(s=>s.scene.elements.some(e=>e.id===r.elementId))?.scene.screenId)}>
          <strong data-warn={r.warning}>{r.action}</strong><span>{r.detail}<small>{r.source}</small></span>
        </button>):<p>尚未选择显示项。可以先生成结构，之后再配点。</p>)}
        {tab==='issues' && (issues.length?issues.map((r,i)=><button key={i} type="button" className="sc-primary-change"
          disabled={!labels.has(r.screenId)} onClick={()=>visit(r.screenId)}>
          <strong data-warn={r.severity==='error'}>{r.severity==='error'?'错误':'提示'}</strong>
          <span>{labels.get(r.screenId)} {r.message}</span></button>):<p>未发现全站图模差异。</p>)}
      </div>
      {unplaced>0 && <span className="sc-primary-warning">模板中有 {unplaced} 项显示未选用，对应位置不会生成读数或状态绑定。</span>}
      {plan.ready?<label className="sc-scheme-confirm"><input type="checkbox" aria-label="确认整站新建" checked={confirmed}
        onChange={e=>approve(e.target.checked)}/>已核对接线和测点，确认联合保存目录并新建 {sheets.length} 张画面草稿</label>:
        <div role="alert">全站还有 {plan.blockers.length} 项错误，请查看校验结果。</div>}
    </section>
    <section className="sc-primary-canvas">
      <div className="sc-primary-actions"><strong>{active.scene.name}</strong>
        <select aria-label="拆图缩放" value={zoom} onChange={e=>scale(Number(e.target.value))}>
          <option value="1">适应窗口</option><option value="1.5">150%</option><option value="2">200%</option><option value="3">300%</option>
        </select>
      </div>
      <div className="sc-primary-paper" key={active.number}><div style={{width:zoom*100+'%',height:zoom*100+'%'}}>
        <SceneSvg scene={active.scene} onElementActivate={(e,el)=>{if (el.linkScreenId) visit(el.linkScreenId);}}/>
      </div></div>
      <div className="sc-primary-actions"><span>点击图中端口或导航可切换画面</span>
        <span>{active.scene.elements.length} 个图元　{active.scene.width} × {active.scene.height}</span></div>
    </section>
  </div>;
}

function BookEditor({source,context,screens,save,busy,onClose,download}) {
  const {directory}=source.base;
  const stations=directory.stations;
  const available=stations.filter(s=>atStation(directory,s.stationId).length);
  const [mode,setMode]=useState(available.length?'split':'file');
  const [origin,from]=useState(available[0]?.stationId || ''),[target,to]=useState(stations[0]?.stationId || '');
  const [selected,select]=useState(()=>new Set(atStation(directory,origin).map(s=>s.instanceId)));
  const [external,imported]=useState(null),[loading,load]=useState(false);
  const [prefix,rename]=useState(null),[maxFeeders,resize]=useState(6);
  const [choices,assign]=useState(new Map()),[stage,go]=useState(0),[problem,fail]=useState('');
  const [preview,display]=useState(null),[measured,place]=useState(null),[matching,match]=useState(false);
  const [approved,approve]=useState(false);
  const copy=mode!=='split',stationId=copy?target:origin;
  const selectable=mode==='file'?null:atStation(directory,origin);
  const schemes=useMemo(()=>atStation(directory,origin).filter(s=>selected.has(s.instanceId)),[directory,origin,selected]);
  const recipe=useMemo(()=>attempt(()=>({template:mode==='file'?external:stationTemplate(directory,origin,schemes)})),
    [directory,mode,origin,schemes,external]);
  const {template}=recipe;
  const roles=useMemo(()=>rolesForStation(directory,stationId),[directory,stationId]);
  const mapping=useMemo(()=>copy && template && stationId?attempt(()=>matchStationTemplate(directory,stationId,template,choices)):null,
    [directory,stationId,copy,template,choices]);
  const station=stations.find(s=>s.stationId===stationId);
  const name=prefix??station?.name.slice(0,28)??'';
  const valid=station && template && name.trim() && Number.isInteger(maxFeeders) && maxFeeders>=1 && maxFeeders<=51;
  const {result,review}=measured || preview || {};
  const error=problem || recipe.error || (!station?'请选择目标站。':!name.trim()?'请填写画面前缀。':
    !valid && template?'每图出线回数须为 1～51 的整数。':'') || stage===1 && mapping?.error;
  function back(next) {go(next);display(null);place(null);fail('');approve(false);}
  function change(mode,sourceId=origin) {
    setMode(mode);from(sourceId);rename(null);assign(new Map());fail('');imported(null);
    to(stations.find(s=>mode!=='reuse' || s.stationId!==sourceId)?.stationId || '');
    select(new Set(atStation(directory,sourceId).map(s=>s.instanceId)));
  }
  async function readFile(e) {
    const file=e.target.files[0];e.target.value='';
    if (!file) return;
    load(true);fail('');imported(null);assign(new Map());
    try {
      if (file.size>1048576) throw Error('请选择不超过 1 MiB 的站型模板。');
      imported(parseStationTemplate(await file.text()));
    } catch(e) {fail(e.message);}
    finally {load(false);}
  }
  function submit() {
    if (busy || loading || !valid) return;
    if (!stage && copy) {go(1);return;}
    if (stage===2) {
      if (approved && review?.ready) {approve(false);save(review);}
      return;
    }
    try {
      fail('');
      const next=planStationBook(directory,stationId,{template:copy?template:null,schemes,choices,maxFeeders,prefix:name});
      display({result:next,review:stationBookReview(source,next)});go(2);
    } catch(e) {fail(e.message);}
  }
  if (matching) return <StandardPointsDialog result={preview.result} prior={measured?.result} {...{stationId,roles,context,screens}}
    page={source.page} onClose={()=>match(false)} onAccept={next=>{
      const final=measureStationBook(next);
      place({result:final,review:stationBookReview(source,final)});match(false);fail('');approve(false);
    }}/>;
  const action=busy?'正在联合保存…':!stage && copy?'核对目标设备':stage===2?'联合新建图模':'生成拆图预览';
  return <EditorDialog title="整站拆图与复用" description="按已确认的接线方案生成一组新画面。原有画面保持不变，保存后仍需单独发布。"
    onSubmit={submit} onClose={onClose} action={action}
    disabled={!!(busy || loading || !valid || stage===1 && mapping?.error || stage===2 && (!approved || !review?.ready))}>
    <div className="sc-primary-wiring sc-standard sc-book">
      <fieldset disabled={!!busy || loading} className="sc-primary-content" onChangeCapture={()=>fail('')}>
        <div className="sc-primary-actions sc-scheme-nav">
          {steps.map((name,i)=>!copy && i===1?null:<button key={i} type="button" aria-pressed={stage===i} disabled={i>=stage}
            onClick={()=>back(i)}>{name}</button>)}
          <span>{result?result.sheets.length+' 张新图　'+result.links.length+' 对跨图接线　'+result.deviceCount+' 台设备　'+result.connected+' 条引线':
            stage?station.name+'　·　'+name+'　·　每图最多 '+maxFeeders+' 回':'目录版本 '+source.base.rowVersion+'　·　已有 '+source.records.length+' 张画面'}</span>
        </div>
        {!stage?<div className="sc-scheme-layout">
          <section className="sc-primary-column">
            <header><strong>生成设置</strong></header>
            <div className="sc-primary-scroll sc-scheme-sections"><section>
              <label>成图方式<select aria-label="成图方式" value={mode} onChange={e=>change(e.target.value)}>
                {Object.entries(modes).map(([id,label])=><option key={id} value={id}
                  disabled={id!=='file' && !available.length || id==='reuse' && stations.length<2}>{label}</option>)}
              </select></label>
              {selectable?<label>{copy?'来源站':'成图站'}<select value={origin} aria-label="方案来源站"
                onChange={e=>change(mode,e.target.value)}>{values(available)}</select></label>:
                <label>模板文件<input type="file" aria-label="导入站型模板" accept=".json,application/json" onChange={readFile}/></label>}
              {copy && <label>目标站<select aria-label="目标站" value={target} onChange={e=>{
                to(e.target.value);rename(null);assign(new Map());
              }}>{values(stations.filter(s=>mode!=='reuse' || s.stationId!==origin))}</select></label>}
              <label>画面前缀<input aria-label="画面前缀" maxLength={28} value={name} onChange={e=>rename(e.target.value)}/></label>
              <label>每图最多出线回数<input aria-label="每图出线回数" type="number" value={maxFeeders} min={1} max={51}
                onChange={e=>resize(e.target.value===''?'':Number(e.target.value))}/></label>
              <span>每批最多 16 张。通过端口相连的每组最多 9 张、256 个订阅点。跨图接线和页间导航自动生成。</span>
            </section><section>
              <header><strong>站型模板</strong>
                <button type="button" disabled={!template} onClick={()=>download(template,'station-template.v1.json')}>导出站型模板</button>
              </header>
              <span>仅保存结构、版本、电压、回路编号和显示需求。复用时重新选择目标设备、槽和授权点，分合含义需重新确认。</span>
            </section></div>
          </section>
          <Recipe {...{template,selected,selectable}} voltages={new Map(directory.primaryWiring?.nodes.map(n=>[n.nodeId,n.voltageV]))}
            toggle={id=>{const next=new Set(selected);if (!next.delete(id)) next.add(id);select(next);assign(new Map());}}/>
        </div>:stage===1 && mapping?.rows?<Equipment match={mapping} roles={roles}
          choose={(id,value)=>assign(new Map(choices).set(id,value))}/>:review?.report?
          <BookPreview key={!!measured} result={result} plan={review} copy={copy} confirmed={approved} approve={approve}
            match={()=>{approve(false);match(true);}} clear={()=>{approve(false);place(null);}}/>:null}
        {!!error && <div role="alert">{error}</div>}
      </fieldset>
    </div>
  </EditorDialog>;
}

export function StationBookDialog({screens,client,local,rowVersion,context,onPending,onDone,onFailure,onClose,download}) {
  const [source,ready]=useState(null),[busy,wait]=useState(false),[error,fail]=useState('');
  const active=useRef(null),writing=useRef(false),session=useRef(context);
  session.current=context;
  useEffect(()=>{
    const controller=active.current=new AbortController(),{signal}=controller;
    const timeout=setTimeout(()=>controller.abort(),60000);
    const off=subscribeAuthorityInvalidation(()=>{
      active.current?.abort();ready(null);fail('授权已经变化，请关闭后重新读取。');
    });
    loadStationSnapshot({screens,client,signal,screenId:local?.screenId,rowVersion}).then(source=>{
      signal.throwIfAborted();
      if (source.base.rowVersion==='0' || !source.base.directory?.stations.length)
        throw Error('请先在设备目录建立站点和设备并保存草稿。');
      ready(source);
    }).catch(e=>{
      if (e.status===401) session.current.onSessionExpired?.();
      fail(signal.aborted?'读取已中止，请重新打开。':e.message);
    }).finally(()=>{clearTimeout(timeout);if (active.current===controller) active.current=null;});
    return ()=>{off();clearTimeout(timeout);active.current?.abort();};
  },[screens,client,local,rowVersion]);
  async function save(plan) {
    if (writing.current || !source || !plan.ready) return;
    const controller=active.current=new AbortController(),{signal}=controller;
    const timer=setTimeout(()=>controller.abort(),60000);
    writing.current=true;wait(true);
    try {
      const result=await commitStation({screens,client,context,source,plan,onPending,signal});
      signal.throwIfAborted();onDone(result);
    } catch(e) {
      const pending=readScreenBatch(context);
      if (pending || e.committed) {onFailure(e,pending);return;}
      if (e.status===401) session.current.onSessionExpired?.();
      ready(null);fail(signal.aborted?'保存中止，请重新读取。':e.message);
    } finally {clearTimeout(timer);writing.current=false;wait(false);active.current=null;}
  }
  const close=()=>{if (!writing.current) onClose();};
  return source?<BookEditor {...{source,screens,context,busy,save,download}} onClose={close}/>:
    <EditorDialog title="整站拆图与复用" action="关闭" onSubmit={close} onClose={close} disabled={busy}>
      {error?<p role="alert">{error}</p>:<p role="status">正在读取画面、设备及点位目录…</p>}
    </EditorDialog>;
}
