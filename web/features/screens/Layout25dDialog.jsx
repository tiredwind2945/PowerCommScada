import React, {useEffect, useMemo, useRef, useState} from 'react';
import {EditorDialog} from './ComponentPanels.jsx';
import {SceneSvg} from './SceneSvg.jsx';
import NumericField from './NumericField.jsx';
import {stationSymbols} from './station/catalog.mjs';
import {isometricSymbols} from './isometric/catalog.mjs';
import {createDefaultLayout25d, createLayout25dScene, normalizeLayout25d, validateLayout25d} from './layout-25d.mjs';
import './layout-25d.css';
import {convertDwgFile} from './cad-conversion-client.mjs';

const MAX_DXF_BYTES = 80 * 1024 * 1024, MAX_JSON_BYTES = 256 * 1024;
const presets = [{id: 'environment', label: '动环布局', detail: '环境监测与辅助设备'},
  {id: 'power', label: '电源布局', detail: '交直流电源与柜排'},
  {id: 'drainage', label: '排水布局', detail: '水泵、水位与排水设备'}];
const equipmentKinds = [{kind: 'cabinetRow', label: '柜排（静态示意）'},
  ...isometricSymbols.map(({kind, label}) => ({kind, label: `立体 · ${label}`})),
  ...stationSymbols.map(({kind, label}) => ({kind, label}))];
const roomRect = room => {
  const xs = room.polygon.map(point => point[0]), ys = room.polygon.map(point => point[1]);
  const x = Math.min(...xs), y = Math.min(...ys);
  return {x, y, width: Math.max(...xs) - x, depth: Math.max(...ys) - y};
};
const rectangle = (x, y, width, depth) => [[x,y],[x+width,y],[x+width,y+depth],[x,y+depth]];
const newId = (prefix, rows) => {
  const ids = new Set(rows.map(row => row.id));
  let number = 1;
  while (ids.has(`${prefix}-${number}`)) number++;
  return `${prefix}-${number}`;
};
const coordinates = value => Number.isFinite(value) ? Number(value.toPrecision(12)) : value;
function viewMapping(bounds) {
  const [xmin, ymin, xmax, ymax] = bounds, width = Math.max(1e-9, xmax-xmin), height = Math.max(1e-9, ymax-ymin);
  const scale = Math.min(960 / width, 580 / height), xoffset = (1000-width*scale)/2, yoffset = (620-height*scale)/2;
  return {
    toSvg: ([x,y]) => [xoffset+(x-xmin)*scale, yoffset+(ymax-y)*scale],
    fromSvg: ([x,y]) => [Math.max(xmin,Math.min(xmax,xmin+(x-xoffset)/scale)),
      Math.max(ymin,Math.min(ymax,ymax-(y-yoffset)/scale))], scale
  };
}
const sourceRange = (values, layers) => {
  if (!layers.length) throw new Error('请至少选择一个 CAD 图层。');
  if (values.every(value => value.trim() === '')) return {layers};
  if (values.some(value => value.trim() === '')) throw new Error('CAD 范围需填写完整的四个坐标，或全部留空。');
  const bounds = values.map(value => Number(value));
  if (bounds.some(value => !Number.isFinite(value)) || bounds[0] >= bounds[2] || bounds[1] >= bounds[3])
    throw new Error('CAD 范围需要有限坐标，且最小坐标小于最大坐标。');
  return {layers, bounds};
};

/** Generates a new, unsaved SCADA scene. CAD is only a local layout reference. */
export function Layout25dDialog({projectId, csrfToken, onGenerate, onClose, allowCad = true}) {
  const [layout, setLayout] = useState(() => createDefaultLayout25d('environment'));
  const [preset, setPreset] = useState('environment'), [source, setSource] = useState('preset');
  const [screenId, setScreenId] = useState(() => `layout-25d-${Date.now().toString(36)}`);
  const [name, setName] = useState('动环区域监控图'), [view, setView] = useState('left'), [wallHeight, setWallHeight] = useState(28);
  const [busy, setBusy] = useState(false), [readError, setReadError] = useState(''), [fileName, setFileName] = useState('');
  const [cadInfo, setCadInfo] = useState(null), [plan, setPlan] = useState(null), [layers, setLayers] = useState([]);
  const [range, setRange] = useState(['','','','']), [appliedSignature, setAppliedSignature] = useState('');
  const [origin, setOrigin] = useState([0,0]), [selectedRoom, setSelectedRoom] = useState(''), [drag, setDrag] = useState(null);
  const worker = useRef(null), pending = useRef(new Map()), requestId = useRef(0), generation = useRef(0), mounted = useRef(true);
  const dragStart = useRef(null), downloadUrls = useRef(new Set());
  const conversion=useRef(null);
  const signature = JSON.stringify([layers,range]);
  const planReady = Boolean(plan && signature === appliedSignature);
  const coordinateLimit = layout.units === 'mm' ? 10000000 : 10000;
  const dimensionMinimum = layout.units === 'mm' ? .1 : .0001;
  const dimensionMaximum = layout.units === 'mm' ? 1000000 : 1000;
  const mapping = useMemo(() => plan ? viewMapping(plan.bounds) : null, [plan]);
  const selected = layout.rooms.find(room => room.id === selectedRoom);
  const layoutErrors = useMemo(() => validateLayout25d(layout), [layout]);
  const preview = useMemo(() => {
    if (layoutErrors.length) return {scene: null, error: layoutErrors[0]};
    try {return {scene: createLayout25dScene(projectId, screenId, name, layout, {wallHeight,view}), error: ''};}
    catch (error) {return {scene: null, error: error.message};}
  }, [projectId,screenId,name,layout,wallHeight,view,layoutErrors]);
  const candidateNames = useMemo(() => {
    if (!selected || !plan) return [];
    const box = roomRect(selected), cx = box.x+box.width/2+origin[0], cy = box.y+box.depth/2+origin[1];
    const nearby = plan.texts.filter(text => text.x >= box.x+origin[0]-box.width*.1
      && text.x <= box.x+origin[0]+box.width*1.1 && text.y >= box.y+origin[1]-box.depth*.1
      && text.y <= box.y+origin[1]+box.depth*1.1)
      .sort((a,b) => Math.hypot(a.x-cx,a.y-cy)-Math.hypot(b.x-cx,b.y-cy));
    return [...new Set(nearby.map(text => text.text.trim()).filter(Boolean))].slice(0,8);
  }, [selected,plan,origin]);

  function stopWorker() {
    conversion.current?.abort();conversion.current=null;
    worker.current?.terminate();worker.current = null;
    const error = Object.assign(new Error('CAD 读取已取消。'), {name: 'AbortError'});
    for (const request of pending.current.values()) request.reject(error);
    pending.current.clear();
  }
  useEffect(() => {
    mounted.current = true;
    return () => {
      mounted.current = false;generation.current++;stopWorker();
      for (const url of downloadUrls.current) URL.revokeObjectURL(url);
    };
  }, []);
  function close() {generation.current++;stopWorker();setBusy(false);onClose();}
  function readInWorker(command, payload = {}) {
    if (!worker.current) {
      const instance = new Worker(new URL('./cad-layout-worker.mjs', import.meta.url), {type: 'module'});
      instance.onmessage = event => {
        if (worker.current !== instance) return;
        const message = event.data || {}, request = pending.current.get(message.requestId);
        if (!request) return;
        pending.current.delete(message.requestId);
        if (message.ok) request.resolve(message.result);
        else request.reject(Object.assign(new Error(message.error?.message || 'CAD 读取失败。'), {code: message.error?.code}));
      };
      instance.onerror = () => {
        if (worker.current !== instance) return;
        const error = new Error('CAD 读取线程失败，请重新选择文件。');
        for (const request of pending.current.values()) request.reject(error);
        pending.current.clear();instance.terminate();if (worker.current === instance) worker.current = null;
      };
      worker.current = instance;
    }
    const id = ++requestId.current;
    return new Promise((resolve,reject) => {
      pending.current.set(id,{resolve,reject});
      try {worker.current.postMessage({requestId:id,command,...payload});}
      catch (error) {pending.current.delete(id);reject(error);}
    });
  }
  function choosePreset(id) {
    generation.current++;stopWorker();setBusy(false);setReadError('');setPreset(id);setSource('preset');
    setLayout(createDefaultLayout25d(id));setCadInfo(null);setPlan(null);setOrigin([0,0]);setSelectedRoom('');setDrag(null);setFileName('');
    setName(id === 'power' ? '交直流电源监控图' : id === 'drainage' ? '排水区域监控图' : '动环区域监控图');
  }
  async function importFile(event) {
    const file = event.target.files?.[0];event.target.value = '';
    if (!file) return;
    const type = file.name.toLowerCase();
    const dwg=type.endsWith('.dwg');
    const json = type.endsWith('.json');
    if (!allowCad && !json) {setReadError('请选择布局 JSON 文件。');return;}
    if (!json && !dwg && !type.endsWith('.dxf')) {setReadError('请选择 ASCII DXF、DWG 或布局 JSON 文件。');return;}
    if(dwg&&file.size>2*1024*1024){setReadError('DWG 原件不能超过 2 MiB，请先裁剪图纸。');return;}
    if (file.size > (json ? MAX_JSON_BYTES : MAX_DXF_BYTES)) {
      setReadError(json ? '布局 JSON 文件不能超过 256 KiB。' : 'DXF 文件不能超过 80 MiB。');return;
    }
    const token = ++generation.current;stopWorker();setBusy(true);setReadError('');setDrag(null);dragStart.current = null;
    try {
      if (json) {
        const value = normalizeLayout25d(JSON.parse(await file.text()));
        if (!mounted.current || token !== generation.current) return;
        setLayout(value);setSource('json');setPlan(null);setCadInfo(null);setOrigin([0,0]);setSelectedRoom('');setFileName(file.name);
      } else {
        conversion.current?.abort();const abort=new AbortController();conversion.current=abort;
        const converted=dwg?await convertDwgFile({projectId,csrfToken,signal:abort.signal,isCurrent:()=>mounted.current&&token===generation.current},file):file;
        if(!mounted.current||token!==generation.current)return;
        const info = await readInWorker('load',{file:converted});
        if (!mounted.current || token !== generation.current) return;
        const selectedLayers = info.layers.map(layer => layer.name);
        setCadInfo(info);setLayers(selectedLayers);setRange(['','','','']);setSource('cad');setFileName(file.name);
        setLayout({schemaVersion:1,units:info.units,rooms:[],equipment:[]});setPlan(null);setSelectedRoom('');setOrigin([0,0]);
        setAppliedSignature('');
      }
    } catch (error) {
      if (mounted.current && token === generation.current) setReadError(error.message || '文件读取失败。');
    } finally {if (mounted.current && token === generation.current) setBusy(false);}
  }
  async function applyCadSelection() {
    let options;
    try {options = sourceRange(range,layers);} catch (error) {setReadError(error.message);return;}
    const token = ++generation.current;setBusy(true);setReadError('');setDrag(null);dragStart.current = null;
    try {
      const parsed = await readInWorker('parse',{options});
      if (!mounted.current || token !== generation.current) return;
      setPlan(parsed);setAppliedSignature(signature);
      if (!layout.rooms.length) setOrigin([parsed.bounds[0],parsed.bounds[1]]);
    } catch (error) {if (mounted.current && token === generation.current) setReadError(error.message || 'CAD 范围读取失败。');}
    finally {if (mounted.current && token === generation.current) setBusy(false);}
  }
  function updateRoom(id, key, value) {
    setReadError('');
    setLayout(current => ({...current,rooms:current.rooms.map(room => {
      if (room.id !== id) return room;
      if (key === 'name') return {...room,name:value};
      const old = roomRect(room), next = {...old,[key]:value};
      return {...room,polygon:room.polygon.map(([x,y]) => [coordinates(next.x+(x-old.x)/old.width*next.width),
        coordinates(next.y+(y-old.y)/old.depth*next.depth)])};
    })}));
  }
  function appendRoom(box) {
    setReadError('');
    const id = newId('room',layout.rooms);
    setLayout(current => ({...current,rooms:[...current.rooms,{id,name:`房间 ${current.rooms.length+1}`,
      polygon:rectangle(...[box.x,box.y,box.width,box.depth].map(coordinates))}]}));
    setSelectedRoom(id);
  }
  function addRoom() {
    if (layout.rooms.length >= 24) return;
    if (source === 'cad' && planReady) {
      const [xmin,ymin,xmax,ymax] = plan.bounds;
      const span = Math.max(xmax-xmin,ymax-ymin,dimensionMinimum*10);
      appendRoom({x:xmin+(xmax-xmin)*.3-origin[0],y:ymin+(ymax-ymin)*.3-origin[1],
        width:xmax > xmin ? (xmax-xmin)*.35 : span*.2,
        depth:ymax > ymin ? (ymax-ymin)*.35 : span*.2});
    } else {
      const last = layout.rooms.at(-1), box = last ? roomRect(last) : null;
      appendRoom({x:box ? box.x+box.width+1 : 0,y:box?.y ?? 0,width:8,depth:6});
    }
  }
  function addEquipment() {
    if (!layout.rooms.length || layout.equipment.length >= 28) return;
    const room = selected || layout.rooms[0], box = roomRect(room), id = newId('equipment',layout.equipment);
    const center = room.polygon.reduce(([x,y],[px,py]) => [x+px/room.polygon.length,y+py/room.polygon.length],[0,0]);
    setReadError('');setLayout(current => ({...current,equipment:[...current.equipment,{id,name:`设备 ${current.equipment.length+1}`,
      kind:'isoSwitchgear',x:coordinates(center[0]),y:coordinates(center[1]),
      width:coordinates(Math.min(dimensionMaximum,Math.max(dimensionMinimum,box.width*.1))),
      depth:coordinates(Math.min(dimensionMaximum,Math.max(dimensionMinimum,box.depth*.15)))}]}));
  }
  function updateEquipment(id, key, value) {
    setReadError('');setLayout(current => ({...current,equipment:current.equipment.map(item => item.id === id ? {...item,[key]:value} : item)}));
  }
  function pointerPosition(event) {
    const svg = event.currentTarget, matrix = svg.getScreenCTM();
    if (!matrix || !mapping) return null;
    const point = new DOMPoint(event.clientX,event.clientY).matrixTransform(matrix.inverse());
    return mapping.fromSvg([point.x,point.y]);
  }
  function startRoom(event) {
    if (event.button !== 0 || busy || !planReady || layout.rooms.length >= 24) return;
    const point = pointerPosition(event);if (!point) return;
    event.preventDefault();event.currentTarget.setPointerCapture(event.pointerId);
    dragStart.current = point;setDrag({start:point,end:point});
  }
  function moveRoom(event) {
    if (!dragStart.current) return;
    const point = pointerPosition(event);if (point) setDrag({start:dragStart.current,end:point});
  }
  function finishRoom(event) {
    const start = dragStart.current, end = pointerPosition(event);dragStart.current = null;setDrag(null);
    if (event.currentTarget.hasPointerCapture(event.pointerId)) event.currentTarget.releasePointerCapture(event.pointerId);
    if (!start || !end || !mapping || Math.abs(start[0]-end[0])*mapping.scale < 5 || Math.abs(start[1]-end[1])*mapping.scale < 5) return;
    appendRoom({x:Math.min(start[0],end[0])-origin[0],y:Math.min(start[1],end[1])-origin[1],
      width:Math.abs(start[0]-end[0]),depth:Math.abs(start[1]-end[1])});
  }
  function exportLayout() {
    try {
      const value = normalizeLayout25d(layout), text = JSON.stringify(value,null,2);
      if (new Blob([text]).size > MAX_JSON_BYTES) throw new Error('布局 JSON 导出超出 256 KiB 上限。');
      const url = URL.createObjectURL(new Blob([text],{type:'application/json'}));downloadUrls.current.add(url);
      const anchor = document.createElement('a');anchor.href = url;anchor.download = `${screenId || 'layout-25d'}.layout.json`;
      anchor.click();setTimeout(() => {URL.revokeObjectURL(url);downloadUrls.current.delete(url);},1000);setReadError('');
    } catch (error) {setReadError(error.message || '布局导出失败。');}
  }
  function generate() {
    if (busy || !preview.scene || source === 'cad' && !planReady) return;
    try {onGenerate(createLayout25dScene(projectId,screenId,name,normalizeLayout25d(layout),{wallHeight,view}));}
    catch (error) {setReadError(error.message || '画面生成失败。');}
  }
  const cadLines = plan && mapping ? plan.segments.map(segment => {
    const a = mapping.toSvg(segment.a), b = mapping.toSvg(segment.b);
    return `M${a[0]} ${a[1]}L${b[0]} ${b[1]}`;
  }).join(' ') : '';
  const dragPoints = drag && mapping ? rectangle(Math.min(drag.start[0],drag.end[0]),Math.min(drag.start[1],drag.end[1]),
    Math.abs(drag.start[0]-drag.end[0]),Math.abs(drag.start[1]-drag.end[1])).map(mapping.toSvg).map(point => point.join(',')).join(' ') : '';

  return <div className="sc-layout25d-modal"><EditorDialog title="生成 2.5D 区域监控图"
    description={allowCad?'选择内置布局，或用 CAD 平面标注房间；生成后继续编辑和绑定逻辑点。':'选择内置布局或导入布局文件；生成后继续编辑和绑定逻辑点。'}
    onClose={close} onSubmit={generate} action="生成可编辑画面" disabled={busy || !preview.scene || source === 'cad' && !planReady}>
    <div className="sc-layout25d-identity">
      <label>新画面 ID<input aria-label="2.5D 新画面 ID" required maxLength={64} value={screenId} onChange={event => setScreenId(event.target.value)} /></label>
      <label>画面名称<input aria-label="2.5D 画面名称" required maxLength={128} value={name} onChange={event => setName(event.target.value)} /></label>
      <label>视图方向<select aria-label="2.5D 视图方向" value={view} onChange={event => setView(event.target.value)}><option value="left">左侧视角</option><option value="right">右侧视角</option></select></label>
      <label>墙体示意高度<NumericField aria-label="2.5D 墙体示意高度" value={wallHeight} min={0} max={80} integer onCommit={setWallHeight} /></label>
    </div>
    <div className="sc-layout25d-sources">{presets.map(item => <button type="button" key={item.id} aria-pressed={source === 'preset' && preset === item.id}
      onClick={() => choosePreset(item.id)}><strong>{item.label}</strong><span>{item.detail}</span></button>)}
      <label className="sc-layout25d-file">{allowCad?'导入 CAD / 布局':'导入布局'}<input aria-label={allowCad?'导入 ASCII DXF、DWG 或布局 JSON':'导入布局 JSON'} type="file" accept={allowCad?'.dxf,.dwg,.json':'.json'} onChange={importFile} />
        <span>{allowCad?'DXF ≤ 80 MiB · DWG ≤ 2 MiB · JSON ≤ 256 KiB':'JSON ≤ 256 KiB'}</span></label>
    </div>
    <p className="sc-layout25d-note">{allowCad?'支持 DXF 文本、DWG 和布局 JSON。DWG 会发送至当前 SCADA 服务器转换，需要工程导入权限和已启用的转换器；DXF / JSON 在本机处理。CAD 线条与文字供布局参考；房间、设备和名称需核对，墙高为示意。':'布局 JSON 在本机处理；房间、设备和名称需核对，墙高为示意。'}</p>
    {busy && <div className="sc-layout25d-reading" role="status"><span>正在本机读取布局文件…</span><button type="button" onClick={() => {generation.current++;stopWorker();setBusy(false);setReadError('读取已取消，可重新选择文件。');}}>停止读取</button></div>}
    {readError && <p className="sc-error" role="alert">{readError}</p>}
    <div className="sc-layout25d-workbench">
      <div className="sc-layout25d-config">
        <div className="sc-layout25d-section-title"><h3>布局设置</h3><button type="button" disabled={busy || layoutErrors.length > 0} onClick={exportLayout}>导出布局 JSON</button></div>
        <p className="sc-layout25d-source-status">{fileName || presets.find(item => item.id === preset)?.label} · 单位 {layout.units === 'm' ? '米' : layout.units === 'mm' ? '毫米' : '相对坐标'}{source === 'cad' && ' · 房间和设备使用局部坐标'}</p>
        {cadInfo && <details className="sc-layout25d-cad-options" open><summary>CAD 图层与源坐标范围</summary>
          <p className="sc-field-hint">{cadInfo.entityCount} 个源实体。复杂图纸可先缩小图层与范围，再读取底图。</p>
          <div className="sc-layout25d-layer-actions"><button type="button" disabled={busy} onClick={() => setLayers(cadInfo.layers.map(layer => layer.name))}>全选图层</button><button type="button" disabled={busy} onClick={() => setLayers([])}>清空图层</button></div>
          <div className="sc-layout25d-layers">{cadInfo.layers.map(layer => <label key={layer.name}><input type="checkbox" disabled={busy}
            aria-label={`CAD 图层 ${layer.name}`} checked={layers.includes(layer.name)} onChange={event => setLayers(current => event.target.checked ? [...current,layer.name] : current.filter(value => value !== layer.name))} />
            <span>{layer.name}</span><small>{layer.count}</small></label>)}</div>
          <div className="sc-layout25d-range">{['最小 X','最小 Y','最大 X','最大 Y'].map((label,index) => <label key={label}>{label}<input type="number" step="any" disabled={busy}
            aria-label={`CAD 源范围 ${label}`} value={range[index]} placeholder="自动范围" onChange={event => setRange(current => current.map((value,i) => i === index ? event.target.value : value))} /></label>)}</div>
          <p className="sc-field-hint">范围坐标使用读取后的{cadInfo.units === 'm' ? '米' : cadInfo.units === 'mm' ? '毫米' : '相对单位'}；其他原图单位换算情况见读取提示。</p>
          <button type="button" disabled={busy || !layers.length} onClick={applyCadSelection}>应用图层与范围</button>
          {plan && <p className="sc-field-hint">布局原点：源 X {coordinates(origin[0])} / Y {coordinates(origin[1])}。面板坐标已减去该原点。</p>}
          {plan && !planReady && <p className="sc-layout25d-warning" role="status">图层或范围已改变，请应用后继续标注。</p>}
          {(plan?.warnings || cadInfo.warnings || []).length > 0 && <details className="sc-layout25d-cad-notes"><summary>CAD 读取提示 · {(plan?.warnings || cadInfo.warnings).length} 项，请核对原图</summary><ul className="sc-layout25d-warnings">{(plan?.warnings || cadInfo.warnings).map((warning,index) => <li key={index}>{warning}</li>)}</ul></details>}
        </details>}
        <div className="sc-layout25d-section-title"><h3>房间 <span>{layout.rooms.length} / 24</span></h3>
          <button type="button" disabled={busy || layout.rooms.length >= 24 || source === 'cad' && !planReady} onClick={addRoom}>添加房间</button></div>
        <p className="sc-field-hint">填写平面左下角 X / Y、宽度和深度。选中房间后新增设备会放在该房间内。</p>
        {!layout.rooms.length && <p className="sc-layout25d-empty">{allowCad?'在 CAD 底图上拖出房间矩形，或点击“添加房间”后填写坐标，至少标注一个房间。':'点击“添加房间”后填写坐标，至少标注一个房间。'}</p>}
        <div className="sc-layout25d-room-list">{layout.rooms.map(room => {
          const box = roomRect(room);
          return <section key={room.id} className={`sc-layout25d-room ${selectedRoom === room.id ? 'is-selected' : ''}`}>
            <div className="sc-layout25d-row-heading"><button type="button" aria-pressed={selectedRoom === room.id} onClick={() => setSelectedRoom(room.id)}>选择房间</button>
              <button type="button" aria-label={`删除房间 ${room.name}`} disabled={busy} onClick={() => {setLayout(current => ({...current,rooms:current.rooms.filter(value => value.id !== room.id)}));if (selectedRoom === room.id) setSelectedRoom('');}}>删除</button></div>
            <label>名称<input aria-label={`房间名称 ${room.id}`} disabled={busy} maxLength={128} value={room.name} onChange={event => updateRoom(room.id,'name',event.target.value)} /></label>
            <div className="sc-layout25d-coordinate-fields">{[['x','X'],['y','Y'],['width','宽度'],['depth','深度']].map(([key,label]) => <label key={key}>{label}<NumericField
              aria-label={`房间 ${room.id} ${label}`} value={box[key]} min={['width','depth'].includes(key) ? dimensionMinimum : -coordinateLimit}
              max={['width','depth'].includes(key) ? coordinateLimit*2 : coordinateLimit} disabled={busy} onCommit={value => updateRoom(room.id,key,value)} /></label>)}</div>
          </section>;
        })}</div>
        {candidateNames.length > 0 && <div className="sc-layout25d-candidates"><strong>附近 CAD 文字候选</strong><p>点击可填写当前房间名称，请核对含义。</p>
          <div>{candidateNames.map(value => <button type="button" key={value} disabled={busy} onClick={() => updateRoom(selectedRoom,'name',value.slice(0,128))}>{value}</button>)}</div></div>}
        <div className="sc-layout25d-section-title"><h3>设备 <span>{layout.equipment.length} / 28</span></h3>
          <button type="button" disabled={busy || !layout.rooms.length || layout.equipment.length >= 28} onClick={addEquipment}>添加设备</button></div>
        <p className="sc-field-hint">X / Y 是设备中心位置，需落在房间内。柜排仅作静态造型，其余设备生成待绑定槽。</p>
        <div className="sc-layout25d-equipment-list">{layout.equipment.map(item => <section key={item.id} className="sc-layout25d-equipment">
          <div className="sc-layout25d-row-heading"><strong>{item.name || item.id}</strong><button type="button" aria-label={`删除设备 ${item.name}`} disabled={busy}
            onClick={() => setLayout(current => ({...current,equipment:current.equipment.filter(value => value.id !== item.id)}))}>删除</button></div>
          <div className="sc-layout25d-equipment-identity"><label>名称<input aria-label={`设备名称 ${item.id}`} disabled={busy} maxLength={128} value={item.name} onChange={event => updateEquipment(item.id,'name',event.target.value)} /></label>
            <label>类型<select aria-label={`设备类型 ${item.id}`} disabled={busy} value={item.kind} onChange={event => updateEquipment(item.id,'kind',event.target.value)}>
              {equipmentKinds.map(kind => <option key={kind.kind} value={kind.kind}>{kind.label}</option>)}</select></label></div>
          <div className="sc-layout25d-coordinate-fields">{[['x','中心 X'],['y','中心 Y'],['width','宽度'],['depth','深度']].map(([key,label]) => <label key={key}>{label}<NumericField
            aria-label={`设备 ${item.id} ${label}`} disabled={busy} value={item[key]} min={['width','depth'].includes(key) ? dimensionMinimum : -coordinateLimit}
            max={['width','depth'].includes(key) ? dimensionMaximum : coordinateLimit} onCommit={value => updateEquipment(item.id,key,value)} /></label>)}</div>
        </section>)}</div>
      </div>
      <div className="sc-layout25d-visuals">
        {source === 'cad' && <section className="sc-layout25d-plan"><div className="sc-layout25d-section-title"><h3>CAD 平面底图</h3><span>拖矩形标注房间</span></div>
          {plan && mapping ? <svg viewBox="0 0 1000 620" role="img" aria-label="CAD 平面参考，拖出矩形标注房间；也可使用添加房间及数值输入"
            className={planReady && !busy ? 'is-drawing' : ''} onPointerDown={startRoom} onPointerMove={moveRoom} onPointerUp={finishRoom}
            onPointerCancel={() => {dragStart.current=null;setDrag(null);}}>
            <rect width={1000} height={620} fill="#fbfcfe" /><path d={cadLines} fill="none" stroke="#9caec3" strokeWidth={1} />
            {plan.polygons.map((polygon,index) => <polygon key={index} points={polygon.points.map(mapping.toSvg).map(point => point.join(',')).join(' ')} fill="none" stroke="#9caec3" strokeWidth={1} />)}
            {plan.texts.slice(0,500).map((text,index) => {const [x,y]=mapping.toSvg([text.x,text.y]);return <text key={index} x={x} y={y} fontSize={10} fill="#8192a8" pointerEvents="none">{text.text}</text>;})}
            {layout.rooms.map(room => {
              const box=roomRect(room), [tx,ty]=mapping.toSvg([box.x+origin[0],box.y+box.depth+origin[1]]);
              return <g key={room.id}><polygon points={room.polygon.map(([x,y]) => mapping.toSvg([x+origin[0],y+origin[1]])).map(point => point.join(',')).join(' ')}
                fill={selectedRoom === room.id ? '#1768e826' : '#39a39b18'} stroke={selectedRoom === room.id ? '#1768e8' : '#3c9291'} strokeWidth={2}
                onPointerDown={event => {event.stopPropagation();setSelectedRoom(room.id);}} />
                <text x={tx+5} y={ty+16} fontSize={13} fill="#315b7b" pointerEvents="none">{room.name}</text></g>;
            })}
            {layout.equipment.map(item => {const [x,y]=mapping.toSvg([item.x+origin[0],item.y+origin[1]]);return <g key={item.id} pointerEvents="none"><circle cx={x} cy={y} r={4} fill="#6b7db9" /><text x={x+7} y={y+4} fontSize={11} fill="#53678e">{item.name}</text></g>;})}
            {drag && <polygon points={dragPoints} fill="#1768e824" stroke="#1768e8" strokeWidth={2} strokeDasharray="5 4" pointerEvents="none" />}
          </svg> : <div className="sc-layout25d-plan-empty">选择图层并应用范围后显示 CAD 底图。</div>}
        </section>}
        <section className="sc-layout25d-preview"><div className="sc-layout25d-section-title"><h3>2.5D 画面预览</h3><span>未绑定 · 未保存</span></div>
          {preview.scene ? <SceneSvg scene={preview.scene} zoom={.6} /> : <div className="sc-layout25d-plan-empty">{preview.error || '标注房间后显示预览。'}</div>}
          <p>生成普通 SCADA 图元，可继续调整房间、设备和文字。保存草稿后，随工程发布生效。</p>
        </section>
        {preview.error && <p className="sc-layout25d-warning" role="status">{preview.error}</p>}
      </div>
    </div>
  </EditorDialog></div>;
}
