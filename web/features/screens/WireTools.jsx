import React, {useEffect, useMemo, useState} from 'react';
import {ArrowsLeftRight, Circuitry, GitBranch, Path} from '@phosphor-icons/react';
import {EditorDialog} from './ComponentPanels.jsx';
import {SceneSvg} from './SceneSvg.jsx';
import {elementBounds} from './geometry.mjs';
import {drawiconTerminalPositions} from './drawicon-geometry.mjs';
import {insertKinds, replacementKinds, splitWire, replaceDevice} from './wire-operations.mjs';
import {checkWireEdit, lineSegments, routeSelection} from './wire-editing.mjs';
import {wirePath} from './wiring.mjs';
import {routeWire} from './wire-routing.mjs';
import {kinds} from './model.mjs';
import './wire-tools.css';

const titles = {branch:'添加分支节点', insert:'断线插入设备', swap:'兼容换型', route:'线路避障'};
const labels = new Map(kinds.map(item => [item.kind, item.label]));
const point = p => Math.round(p.x) + '，' + Math.round(p.y);
const tied = (e, id) => e.startAnchor?.elementId === id || e.endAnchor?.elementId === id;

// Avoid searching on every mouse event. Never reuse a preview for another destination.
export function useWirePreview(scene, start, end, avoid) {
  const [preview, setPreview] = useState(null);
  useEffect(() => {
    if (!start || !end || !avoid) {
      setPreview(null);
      return;
    }
    const timer = setTimeout(() => {
      try {
        const wire = routeWire(scene, {kind:'wire',rotation:0,...wirePath(start,end)});
        const points = wire.points.map(p => ({x:p.x + wire.x, y:p.y + wire.y}));
        setPreview({scene,start,end,points});
      } catch {
        setPreview({scene,start,end,blocked:true});
      }
    }, 60);
    return () => clearTimeout(timer);
  }, [scene,start,end,avoid]);
  if (!start || !end) return null;
  return avoid && preview?.scene === scene && preview.start === start && preview.end === end
    ? preview : {start,end};
}

export function WireTools({layers, members, wiring, open, startBranch}) {
  const selected = members.length === 1 ? members[0] : null;
  const all = !members.length && wiring;
  const wires = all ? layers.selectable.elements.filter(e => e.kind === 'wire' && (e.startAnchor || e.endAnchor))
    : members.filter(e => e.kind === 'wire');
  const swappable = replacementKinds(selected).length > 0;
  const junction = selected?.kind === 'junction';
  const split = selected?.kind === 'wire';
  if (!wires.length && !swappable && !junction) return null;
  const openSingle = mode => open({mode,id:selected.id});
  return <section className="sc-line-tools" aria-label="线路编辑">
    {split && <>
      <button type="button" onClick={() => openSingle('branch')}><GitBranch size={16}/>添加分支节点</button>
      <button type="button" onClick={() => openSingle('insert')}><Circuitry size={16}/>断线插入设备</button>
    </>}
    {junction && <button type="button" onClick={() => startBranch(selected)}><GitBranch size={16}/>从此节点接线</button>}
    {swappable && <button type="button" onClick={() => openSingle('swap')}><ArrowsLeftRight size={16}/>兼容换型</button>}
    {!!wires.length && <button type="button" onClick={() => open({mode:'route', ids:wires.map(e => e.id)})}>
      <Path size={16}/>{all ? '整理全图已关联连线' : '线路避障'}{!split && '（' + wires.length + '）'}
    </button>}
    {!split && !all && wires.length > 0 && <p>按住 Alt 单击组内导线或设备，可单独编辑。</p>}
  </section>;
}

function previewExtent(scene, ids) {
  const selected = new Set(ids);
  const boxes = scene.elements.filter(e => selected.has(e.id)).map(elementBounds);
  if (!boxes.length) return [0,0,scene.width,scene.height];
  const left = Math.min(...boxes.map(b => b.left)), right = Math.max(...boxes.map(b => b.right));
  const top = Math.min(...boxes.map(b => b.top)), bottom = Math.max(...boxes.map(b => b.bottom));
  const h = Math.max(220, (bottom-top)*1.4, (right-left)*.79), w = h * 1.6;
  return [(left+right-w)/2, (top+bottom-h)/2, w, h];
}

function EditPreview({scene, result, request, marker}) {
  const [original, setOriginal] = useState(false);
  const [overview, setOverview] = useState(false);
  const next = result?.scene ?? scene;
  const shown = original ? scene : next;
  const extent = overview ? [0,0,scene.width,scene.height] : previewExtent(next, result?.deviceId
    ? [result.deviceId] : request.ids ?? [request.id]);
  const wireIds = new Set(result?.wireIds ?? request.ids ?? []);
  const focus = result?.deviceId && shown.elements.find(e => e.id === result.deviceId);
  const halo = focus && elementBounds(focus);
  const scale = extent[2]/600;
  return <section className="sc-route-preview" aria-label="线路预览">
    <div><strong>{original ? '原图' : result ? '修改后' : '原图定位'}</strong>
      {request.mode === 'route' && result && !original && <small>虚线为原路线</small>}
      <button type="button" disabled={!result} aria-pressed={original} onClick={() => setOriginal(!original)}>
        {original ? '查看修改' : '对比原图'}</button>
      <button type="button" aria-pressed={overview} onClick={() => setOverview(!overview)}>{overview ? '查看局部' : '查看全图'}</button>
    </div>
    <svg viewBox={extent.join(' ')} role="img" aria-label={titles[request.mode] + '预览'}>
      <SceneSvg scene={shown} />
      {request.mode === 'route' && result && !original && scene.elements.filter(e => wireIds.has(e.id)).map(e =>
        <polyline key={e.id} fill="none" stroke="#8b5218" strokeDasharray="6 5" strokeWidth="1.5"
          vectorEffect="non-scaling-stroke" points={e.points.map(p => [p.x+e.x,p.y+e.y].join(',')).join(' ')} />)}
      {shown.elements.filter(e => wireIds.has(e.id) && e.rotation === 0).map(e =>
        <polyline key={e.id} fill="none" stroke="#1768e8" strokeWidth="3" opacity=".8"
          vectorEffect="non-scaling-stroke" points={e.points.map(p => [p.x+e.x,p.y+e.y].join(',')).join(' ')} />)}
      {halo && <rect x={halo.left-5*scale} y={halo.top-5*scale} width={halo.width+10*scale} height={halo.height+10*scale}
        rx={3*scale} stroke="#1768e8" fill="none" strokeDasharray="5 4" strokeWidth="1.5" vectorEffect="non-scaling-stroke"/>}
      {(!halo || original) && marker && <circle cx={marker.x} cy={marker.y} r={6*scale} fill="white" stroke="#1768e8"
        strokeWidth="2" vectorEffect="non-scaling-stroke"/>}
    </svg>
  </section>;
}

function useRouting(scene, request, layers, clearance, keepBends) {
  const [state, setState] = useState({});
  const job = useMemo(() => ({clearance, keepBends}), [clearance,keepBends,scene,request,layers]);
  useEffect(() => {
    if (request.mode !== 'route') return;
    const controller = new AbortController();
    const {signal} = controller;
    const update = data => {if (!signal.aborted) setState({...data,job});};
    const timer = setTimeout(() => {
      routeSelection(scene, request.ids, layers, job, signal, n => update({progress:n}))
        .then(result => update({result})).catch(error => update({error:error.message}));
    }, 100);
    return () => {clearTimeout(timer); controller.abort();};
  }, [scene,request,layers,job]);
  return state.job === job ? state : {};
}

function pinLabels(device) {
  return drawiconTerminalPositions(device).map(p => 'T' + p.number + '（' + point(p) + '）').join('、');
}

export function WireEditDialog({scene, layers, request, onClose, onApply}) {
  const {mode,id} = request;
  const item = scene.elements.find(e => e.id === id);
  const cutting = mode === 'branch' || mode === 'insert';
  const segments = cutting ? lineSegments(item) : [];
  const longest = segments.reduce((a,b) => a && a.length >= b.length ? a : b, null);
  const [segment,setSegment] = useState(request.segment ?? longest?.index ?? 0);
  const [percent,setPercent] = useState(request.ratio == null ? 50 : Math.round(request.ratio * 1000)/10);
  const [kind,setKind] = useState(request.kind || (mode === 'swap' ? replacementKinds(item)[0] : 'breaker'));
  const [deviceId,setDeviceId] = useState('');
  const [clearance,setClearance] = useState(8), [keepBends,setKeepBends] = useState(false);
  const [failure,setFailure] = useState('');
  const freeDevices = useMemo(() => {
    if (mode !== 'insert') return [];
    const connected = new Set(scene.elements.flatMap(e => [e.startAnchor?.elementId, e.endAnchor?.elementId]));
    return layers.selectable.elements.filter(e => insertKinds.includes(e.kind) && !connected.has(e.id));
  }, [scene,layers,mode]);
  const line = segments.find(s => s.index === segment);
  const marker = line && Number.isFinite(percent) && percent >= 0 && percent <= 100
    ? {x:line.x + line.dx*percent/100, y:line.y + line.dy*percent/100} : null;
  const routing = useRouting(scene, request, layers, clearance, keepBends);
  const proposal = useMemo(() => {
    if (mode === 'route') return null;
    try {
      const result = mode === 'swap'
        ? {scene:replaceDevice(scene,id,kind), deviceId:id, wireIds:scene.elements.filter(e => tied(e,id)).map(e => e.id)}
        : splitWire(scene,id,{segment,ratio:percent/100,deviceId,
            kind:mode === 'branch' ? 'junction' : deviceId ? undefined : kind});
      checkWireEdit(scene, result.scene, layers);
      return {result};
    } catch (error) {return {error:error.message};}
  }, [scene,layers,mode,id,kind,deviceId,segment,percent]);
  const {result,error,progress} = proposal || routing;
  const device = result?.scene.elements.find(e => e.id === result.deviceId);
  const issue = failure || error;
  const disabled = !result || result.changed === 0;
  function apply() {
    if (disabled) return;
    try {onApply(result, titles[mode]);}
    catch (error) {setFailure(error.message);}
  }
  return <div className="sc-routing">
    <EditorDialog title={titles[mode]} onClose={onClose} onSubmit={apply} action={mode === 'route' ? '应用路线' : '应用修改'}
      disabled={disabled}>
      <div className="sc-route-body" onChange={() => setFailure('')}>
        <section className="sc-route-settings">
          {mode === 'route' ? <>
            <h3>正交布线 · {request.ids.length} 条</h3>
            <label>避障净距（画布单位）<input type="number" min={0} max={10000} step="any" required
              value={Number.isFinite(clearance) ? clearance : ''} onChange={e => setClearance(e.target.valueAsNumber)} /></label>
            <label className="sc-keep-bends"><input type="checkbox" checked={keepBends}
              onChange={e => setKeepBends(e.target.checked)}/>保留原有折点</label>
            <p>保持两端接点，绕开设备和标注。导线可以交叉，交叉处不会自动相连。</p>
            <p>整批成功才会应用。可减小净距或调整被遮挡的折点后重试。</p>
          </> : mode === 'swap' ? <>
            <h3>当前图元 · {labels.get(item.kind)}</h3>
            <p>{pinLabels(item)}</p>
            <label>换为<select value={kind} onChange={e => setKind(e.target.value)}>
              {replacementKinds(item).map(k => <option key={k} value={k}>{labels.get(k)}</option>)}
            </select></label>
            <p>保留原图元 ID、位置、尺寸和点位绑定。根据端子位置核对编号，换型后请复核设备含义。</p>
          </> : <>
            <h3>沿原线定位</h3>
            <label>目标线段<select value={segment} onChange={e => {setSegment(Number(e.target.value)); setPercent(50);}}>
              {segments.map(s => <option key={s.index} value={s.index}>第 {s.index+1} 段 · {Math.round(s.length*10)/10} 单位</option>)}
            </select></label>
            <label>距段首（%）<input type="number" min={0} max={100} required step="any"
              value={Number.isFinite(percent) ? percent : ''} onChange={e => setPercent(e.target.valueAsNumber)}/></label>
            <input aria-label="沿线移动插入点" type="range" min={0} max={100} step={.1}
              value={marker ? percent : 50} onChange={e => setPercent(e.target.valueAsNumber)}/>
            {marker && <p>插入点（{point(marker)}）</p>}
            {mode === 'insert' ? <>
              <label>设备来源<select value={deviceId} onChange={e => setDeviceId(e.target.value)}>
                <option value="">新建设备</option>
                {freeDevices.map(e => <option key={e.id} value={e.id}>{labels.get(e.kind)} · {e.bindingSlot?.label || e.text || point(e)} · {e.id}</option>)}
              </select></label>
              {!deviceId && <label>设备类型<select value={kind} onChange={e => setKind(e.target.value)}>
                {insertKinds.map(k => <option key={k} value={k}>{labels.get(k)}</option>)}
              </select></label>}
              <p>{deviceId ? '移动已有未接线设备，保留尺寸、分组和绑定。' : '新设备沿线放置并按空间缩放，保留两侧引线。'}</p>
            </> : <p>在选中线段或中间折点建立共享接点。应用后可从新节点继续接线。</p>}
          </>}
        </section>
        <EditPreview scene={scene} request={request} result={result} marker={marker}/>
        <div className="sc-route-feedback" role={issue ? 'alert' : 'status'}>
          {issue || (mode === 'route' ? !result ? '正在规划路线 · ' + (progress || 0) + ' / ' + request.ids.length
            : result.changed ? '将调整 ' + result.changed + ' 条连线，可整体撤销。' : '当前路线无需调整。'
            : device && <>{labels.get(device.kind)} · {pinLabels(device)} · {mode === 'swap'
              ? '保留 ' + result.wireIds.length + ' 条接线' : '原线分为两段，外侧端点不变'}</>)}
        </div>
      </div>
    </EditorDialog>
  </div>;
}
