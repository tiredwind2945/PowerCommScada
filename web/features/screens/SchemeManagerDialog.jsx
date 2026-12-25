import React,{useMemo,useState} from 'react';
import {primaryKinds} from '../equipment/primary-wiring.mjs';
import {EditorDialog} from './ComponentPanels.jsx';
import {StationDialog} from './StationDialog.jsx';
import {StandardPointsDialog} from './StandardPointsDialog.jsx';
import {Diagram,Changes,useSchemeApply} from './StandardSchemeDialog.jsx';
import {rolesForStation} from './standard-editor.mjs';
import {schemeTitles,atStation,schemeDevices,bayTitle,adoptStandard,editScheme,schemeDrift} from './scheme-versions.mjs';
import {buildScheme,suggestScheme} from './scheme-compiler.mjs';
import {previewScheme,reviewMeasured} from './scheme-review.mjs';
import './scheme-manager.css';

const defaults={templateId:'double',version:1,voltageV:110000,lowV:10000,mediumV:35000,
  feeders:[2,2],first:'101',spares:[0,0],transformer:'none',pt:false,earth:false,incoming:true};
const keyOf=(bay,d)=>[bay.section,bay.kind,bay.name,d.role,d.kind].join('/');
const fixed=d=>d.terminals.some(t=>t.terminalId);

function Parameters({spec,set}) {
  const bridge=spec.templateId.endsWith('Bridge');
  const two=bridge || spec.templateId==='sectioned';
  const change=patch=>set({...spec,...patch});
  const numeric=(title,field,i)=> <label>{title}
    <input type="number" aria-label={title} min={i==null?1:0} max={i==null?2000000:51}
      value={i==null?spec[field]:spec[field][i]} onChange={e=>{
        const value=e.target.value===''?'':Number(e.target.value);
        change({[field]:i==null?value:spec[field].map((n,j)=>j===i?value:n)});
      }}/></label>;
  const check=(title,field)=> <label><input type="checkbox" aria-label={title} checked={spec[field]}
    onChange={e=>change({[field]:e.target.checked})}/>{title}</label>;
  return <div className="sc-primary-scroll sc-scheme-sections">
    <section>
      <header><strong>接线结构</strong></header>
      <label>接线方式<select aria-label="标准接线方式" value={spec.templateId} onChange={e=>{
        const templateId=e.target.value;
        change({templateId,...(templateId.endsWith('Bridge') && spec.transformer==='none' && {transformer:'transformer'})});
      }}>{Object.entries(schemeTitles).map(([k,v])=><option value={k} key={k}>{v}</option>)}</select></label>
      <label>主变类型<select aria-label="主变类型" value={spec.transformer}
        onChange={e=>change({transformer:e.target.value})}>
        {!bridge && <option value="none">不设置主变</option>}
        <option value="transformer">双绕组主变</option>
        <option value="threeWindingTransformer">三绕组主变</option>
      </select></label>
      <div className="sc-scheme-counts">
        {numeric(spec.transformer==='none'?'母线电压 (V)':'高压侧 (V)','voltageV')}
        {spec.transformer==='threeWindingTransformer' && numeric('中压侧 (V)','mediumV')}
        {spec.transformer!=='none' && numeric('低压侧 (V)','lowV')}
      </div>
      {bridge?<span>{spec.templateId==='innerBridge'?'桥断路器接在两路进线的主变侧。':'桥断路器接在两路进线的电源侧。'}出线、PT 和接地支路布置在低压侧。</span>:
        spec.templateId==='double' && <span>两条母线经母联相接，每回出线设置两把母线隔离开关。</span>}
      <div className="sc-primary-actions">
        {!bridge && check('设置进线','incoming')}{check('设置 PT 支路','pt')}{check('设置接地支路','earth')}
      </div>
    </section>
    <section>
      <header><strong>出线间隔</strong><span>预留列只占用图面空间</span></header>
      <label>间隔版本<select aria-label="出线间隔版本" value={spec.version}
        onChange={e=>change({version:Number(e.target.value)})}>
        <option value="1">v1　母线隔离开关 + 断路器</option>
        <option value="2">v2　追加线路侧隔离开关</option>
      </select></label>
      <label>起始编号<input aria-label="出线起始编号" value={spec.first} inputMode="numeric" maxLength="12"
        onChange={e=>change({first:e.target.value.replace(/\D/g,'')})}/></label>
      {(two?['Ⅰ段','Ⅱ段']:['']).map((name,i)=><div className="sc-scheme-counts" key={i}>
        {numeric(name+'出线回数','feeders',i)}{numeric(name+'预留列数','spares',i)}</div>)}
    </section>
  </div>;
}

function Upgrade({source,drift,resolve,accept,upgradeIds,pick}) {
  const feeders=source.bays.filter(b=>b.kind==='feeder');
  const available=feeders.filter(b=>b.version===1);
  return <>
    <header><strong>{schemeTitles[source.templateId]}　v{source.version}</strong><span>{source.bays.length} 个间隔</span></header>
    {!!drift.changes.length && <div className="sc-primary-scroll sc-primary-warning">
      {drift.changes.map((row,i)=><p key={i}>{row.detail}</p>)}
      {drift.conflict?<p>{drift.conflict}</p>:<label className="sc-version-accept">
        <input type="checkbox" checked={resolve} onChange={e=>accept(e.target.checked)}/>按当前接线重新匹配方案节点</label>}
    </div>}
    <div className="sc-primary-actions"><strong>出线间隔升级</strong><span>已选 {upgradeIds.size} / {available.length}</span>
      {!!available.length && <button type="button" className="sc-scheme-right"
        onClick={()=>pick(new Set(upgradeIds.size===available.length?[]:available.map(b=>b.bayId)))}>
        {upgradeIds.size===available.length?'取消全选':'全选可升级间隔'}</button>}
    </div>
    <div className="sc-primary-scroll">
      {!feeders.length && <p>当前方案没有出线间隔。</p>}
      {feeders.map(b=><label key={b.bayId} className="sc-version-accept">
        <input type="checkbox" checked={upgradeIds.has(b.bayId)} aria-label={'升级 '+bayTitle(b)} disabled={b.version!==1}
          onChange={e=>{
            const next=new Set(upgradeIds);
            if (e.target.checked) next.add(b.bayId);else next.delete(b.bayId);
            pick(next);
          }}/>{bayTitle(b)}<span>v{b.version}{upgradeIds.has(b.bayId)?' → v2':b.version===2?'　已升级':'　保留'}</span>
      </label>)}
    </div>
    <span>v2 在断路器线路侧追加一把隔离开关和一个接点。已有设备和端子保持不变。方案版本取全部间隔中的最高版本。</span>
  </>;
}

function DeviceSelect({options,roles,choose,b,d,duplicate}) {
  const [open,show]=useState(false);
  const id=d.equipmentId;
  const list=fixed(d) || !open && options.length>100?id?[id]:[]:options;
  return <select value={id} aria-label={bayTitle(b)+' '+d.label} data-missing={!id} aria-invalid={duplicate}
    title={roles.label.get(id) || d.label} disabled={fixed(d)} onChange={e=>choose(keyOf(b,d),e.target.value)}
    onFocus={()=>show(true)} onBlur={()=>show(false)}>
    <option value="">选择{primaryKinds[d.kind]}</option>
    {list.map(key=><option key={key} value={key}>{roles.label.get(key)}</option>)}
  </select>;
}

function Devices({directory,stationId,roles,draft,choose,duplicates,missing}) {
  const options=useMemo(()=>{
    const taken=new Set(atStation(directory,stationId).flatMap(schemeDevices).map(d=>d.equipmentId));
    const types=new Map(directory.primaryWiring?.devices.map(d=>[d.equipmentId,d.kind]));
    const available=directory.equipment.filter(e=>e.stationId===stationId && !taken.has(e.equipmentId));
    return Object.fromEntries(Object.keys(primaryKinds).map(kind=>[kind,available.filter(e=>{
      const type=types.get(e.equipmentId) || e.category;
      return !Object.hasOwn(primaryKinds,type) || type===kind;
    }).map(e=>e.equipmentId)]));
  },[directory,stationId]);
  const count=schemeDevices(draft).length;
  return <section className="sc-primary-column">
    <header><strong>间隔设备</strong><span>已选 {count-missing} / {count} 台</span></header>
    <div className="sc-primary-scroll sc-scheme-devices">
      <table className="sc-version-devices">
        <thead><tr><th>间隔</th><th>设备角色</th><th>建议编码</th><th>本站设备</th></tr></thead>
        <tbody>{draft.bays.map(b=>b.devices.map((d,i)=><tr key={keyOf(b,d)}>
          {!i && <td rowSpan={b.devices.length}>{bayTitle(b)}<small>v{b.version}</small></td>}
          <td>{d.label}</td><td>{d.code || '—'}</td>
          <td><DeviceSelect {...{b,d,roles,choose}} options={options[d.kind]} duplicate={duplicates.has(d.equipmentId)}/></td>
        </tr>))}</tbody>
      </table>
    </div>
    <span>按本站同类型设备的唯一编码匹配空项。已接线的设备需手选并核对端子，已保存的间隔设备不可替换。</span>
  </section>;
}

export function SchemeManagerDialog({base,stationId,stationTools,scene,client,context,page,layers,onApply,onClose}) {
  const {directory}=base;
  const roles=useMemo(()=>rolesForStation(directory,stationId),[directory,stationId]);
  const instances=useMemo(()=>atStation(directory,stationId),[directory,stationId]);
  const [source,select]=useState(()=>{
    const ids=new Set(scene.elements.filter(e=>e.primaryRef).map(e=>e.equipmentId));
    const visible=instances.find(s=>schemeDevices(s).some(d=>ids.has(d.equipmentId)));
    return instances.length?'instance/'+(visible || instances[0]).instanceId:'new';
  });
  const [spec,setSpec]=useState(defaults),[name,rename]=useState(null),[mode,arrange]=useState('append');
  const [resolve,accept]=useState(false),[detach,unlink]=useState(false);
  const [upgradeIds,pick]=useState(new Set()),[choices,assign]=useState(new Map());
  const [layout,preview]=useState(null),[measured,place]=useState(null),[matching,match]=useState(false);
  const [approved,approve]=useState(false),[selected,focus]=useState('');
  const result=measured || layout;
  const {busy,failure,fail,review,inspect,joint,cannotSave,unchanged,submit}=useSchemeApply({
    result,base,stationId,stationTools,client,page,context,onApply,approved,approve});
  const previous=instances.find(s=>'instance/'+s.instanceId===source);
  const adoption=useMemo(()=>{
    if (source!=='adopt') return {};
    try {return {scheme:adoptStandard(directory,stationId,scene)};}
    catch(e) {return {error:e.message};}
  },[source,directory,stationId,scene]);
  const current=previous || adoption.scheme;
  const drift=useMemo(()=>current && schemeDrift(directory,current),[directory,current]);
  const title=name??current?.name??schemeTitles[spec.templateId]+'方案';
  const {draft,error,missing,duplicates}=useMemo(()=>{
    if (detach) return {};
    if (adoption.error) return {error:adoption.error};
    if (drift?.changes.length && (!resolve || drift.conflict)) return {error:'升级前请先核对一次接线差异。'};
    try {
      const working=resolve?drift.updated:current;
      const raw=working?editScheme(directory,working,{upgradeIds,name:title}):
        buildScheme({...spec,stationId,name:title.trim(),...(['single','double'].includes(spec.templateId) &&
          {feeders:[spec.feeders[0],0],spares:[spec.spares[0],0]})});
      const draft=suggestScheme(directory,raw);
      let missing=0;
      const seen=new Set(),duplicates=new Set();
      for (const b of draft.bays) for (const d of b.devices) {
        const key=keyOf(b,d);
        if (!fixed(d) && choices.has(key)) d.equipmentId=choices.get(key);
        if (!d.equipmentId) missing++;
        else if (seen.has(d.equipmentId)) duplicates.add(d.equipmentId);
        else seen.add(d.equipmentId);
      }
      const error=!title.trim()?'请填写方案名称。':duplicates.size?'标出的设备被重复选择，请重新分配。':
        missing?'还有 '+missing+' 个设备角色待选择。':'';
      return {draft,error,missing,duplicates};
    } catch(e) {return {error:e.message};}
  },[directory,stationId,adoption,current,drift,resolve,title,spec,choices,upgradeIds,detach]);
  function reset() {preview(null);place(null);focus('');approve(false);fail('');}
  function change(value) {
    select(value);reset();rename(null);pick(new Set());assign(new Map());accept(false);unlink(false);arrange('append');
  }
  function generate() {
    try {
      reset();
      preview(previewScheme({directory,stationId,scene,draft,previous,mode,layers,resolve,detach}));
    } catch(e) {fail(e.message);}
  }
  if (review) return <StationDialog {...stationTools} request={review} onClose={()=>inspect(null)}/>;
  if (matching) return <StandardPointsDialog result={layout} prior={measured} {...{stationId,roles,layers,page,context}}
    screens={stationTools.screens} onClose={()=>match(false)} onAccept={next=>{
      place(reviewMeasured(directory,next));approve(false);focus('');match(false);fail('');
    }}/>;
  const problem=failure || error || (cannotSave?'请先保存设备目录和当前画面草稿，再重新生成并联合保存。':'');
  const action=busy?'正在核对…':!result?'预览接线与版本':joint?'进入全站联合预览':'应用到编辑区';
  const canMatch=result?.plan?.sections.some(s=>s.incoming || s.feeders.length) || result?.plan?.tieId;
  const station=directory.stations.find(s=>s.stationId===stationId);
  return <EditorDialog title="方案版本与复杂接线" description={station.name+'　/　'+scene.name+'　·　目录版本 '+base.rowVersion}
    onClose={()=>{if (!busy) onClose();}} onSubmit={result?submit:generate} action={action}
    disabled={!!(busy || error || result && (!approved || cannotSave || unchanged))}>
    <div className="sc-primary-wiring sc-standard sc-versions">
      <fieldset className="sc-primary-content" disabled={busy} onChangeCapture={()=>fail('')}>
        <div className="sc-primary-actions sc-scheme-nav">
          {result?<><button type="button" onClick={reset}>修改方案</button>
            <strong>{detach?previous.name:title}　{detach?'解除关联':'v'+result.scheme.version}</strong>
            <span>{result.versions.length} 项方案差异　{result.changes.length} 项图面变化</span></>:<>
            <label>方案来源<select aria-label="方案来源" value={source} onChange={e=>change(e.target.value)}>
              <option value="new">新建标准方案</option>
              <option value="adopt">识别旧版 10 kV 接线</option>
              {instances.map(s=><option key={s.instanceId} value={'instance/'+s.instanceId}>{s.name} · v{s.version}</option>)}
            </select></label>
            <label>方案名称<input aria-label="方案名称" maxLength="128" value={title} disabled={detach}
              onChange={e=>rename(e.target.value)}/></label>
            <label>更新方式<select aria-label="方案更新方式" value={mode} disabled={detach} onChange={e=>arrange(e.target.value)}>
              <option value="append">仅补缺与升级</option><option value="reflow">方案整体重排</option>
            </select></label>
            {previous && <label className="sc-scheme-right"><input type="checkbox" checked={detach}
              onChange={e=>unlink(e.target.checked)}/>解除方案关联</label>}
          </>}
        </div>
        <div className="sc-scheme-layout">
          <section className="sc-primary-column">
            {result?<>{canMatch && stationTools?.screens && <div className="sc-sp-summary">
              <button type="button" className="sc-sp-open" onClick={()=>{approve(false);match(true);}}>智能测点匹配</button>
              {measured?<><span>位置 +{measured.measurements.positions}　量测 +{measured.measurements.values}</span>
                <button type="button" onClick={()=>{place(null);approve(false);focus('');}}>取消本次配点</button></>:
                <span>可选配开关位置和量测</span>}
            </div>}
              <Changes key={!!measured} {...{result,roles,focus,selected}}/>
            </>:source==='new'?<Parameters spec={spec} set={next=>{
              if (next.templateId!==spec.templateId) assign(new Map());
              setSpec(next);
            }}/>:current && !detach?<Upgrade source={current} {...{drift,resolve,accept,upgradeIds,pick}}/>:null}
            {problem && <div role="alert">{problem}</div>}
            {unchanged && <div role="status">本次未产生变化，无需再次应用。</div>}
            {result && !cannotSave && !unchanged && <label className="sc-scheme-confirm">
              <input type="checkbox" aria-label="确认方案变更" checked={approved} onChange={e=>approve(e.target.checked)}/>
              {detach?'确认仅解除版本关联':measured?'已核对方案版本、接线、测点来源和显示含义':'已核对方案版本、间隔设备和接线变化'}
            </label>}
          </section>
          {result?<Diagram {...{scene,result,roles,selected,focus}}/>:draft?
            <Devices {...{directory,stationId,roles,draft,missing,duplicates}} choose={(k,v)=>assign(new Map(choices).set(k,v))}/>:
            <div className="sc-primary-paper"><p>{detach?'保留原有设备、一次接线和画面，解除方案后将不再跟踪间隔版本。':'请先核对左侧参数和接线状态。'}</p></div>}
        </div>
      </fieldset>
    </div>
  </EditorDialog>;
}
