import React, { useEffect, useId, useMemo, useRef, useState } from 'react';
import { kinds, createScene, createElement, createHistory, commit, undo, redo, moveElements, historySteps, jumpHistory, groupElements, ungroupElements, duplicateElements, deleteElements, validateScene } from './model.mjs';
import { createScreenClient } from './client.mjs';
import { ElementGraphic, SceneSvg } from './SceneSvg.jsx';
import { elementBounds, fitZoom, marqueeSelection, resizeElement, moveWireEndpoint, selectionBounds, reorderElements } from './geometry.mjs';
import { Icon } from './ScreenUI.jsx';
import { drawiconCatalog } from './assets/drawicon-catalog.mjs';
import {isometricSymbols, isometricGroups, isometricSymbolMap} from './isometric/catalog.mjs';
import {monitoringSymbols, monitoringGroups, monitoringSymbolMap, monitoringRangeKinds, monitoringZoneKinds} from './monitoring-catalog.mjs';
import {updateMonitoringProperty, defaultElementBinding} from './monitoring-editor.mjs';
import { nearestDrawiconTerminal, monitoringTerminalPositions } from './drawicon-geometry.mjs';
import {arrangeElements, serializeSelection, normalizeSelectionSnippet, pasteSelection} from './editing.mjs';
import {builtInComponents, captureComponent, instantiateComponent, componentBindingSlots, applyComponentBindings, validateComponent} from './components.mjs';
import {ComponentLibrary, SaveComponentDialog, BatchBindingDialog, EditorDialog} from './ComponentPanels.jsx';
import './screens.css';
import './editor-monitoring.css';
let localClipboard = null;
let clipboardInMemory = false;
const arrangementLabels = {left: '左对齐', right: '右对齐', top: '顶对齐', bottom: '底对齐', center: '水平居中', middle: '垂直居中', width: '等宽', height: '等高', size: '等尺寸', distributeX: '水平等间距', distributeY: '垂直等间距'};
const formalTemplate = template => {const {builtin, ...data} = template;return data;};
const clone = object => structuredClone(object);
const validId = value => /^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$/.test(value);
const kindLabel = kind => kinds.find(item => item.kind === kind)?.label || kind;
const drawiconSymbols = new Map(drawiconCatalog.symbols.map(symbol => [symbol.kind, symbol]));
const drawiconKinds = [...drawiconSymbols.keys()];
const electricalGroups = [
  {id: 'all', label: '全部电气图元'},
  {id: 'switches', label: '开关与连接', kinds: ['breaker', 'disconnector', 'earthingSwitch', 'loadSwitch', 'busbar', 'ground', 'terminal', 'wire', 'arrowLine', 'flowLine', 'feederLine', 'tieLine']},
  {id: 'transformers', label: '测量与变压', kinds: ['transformer', 'currentTransformer', 'voltageTransformer', 'threeWindingTransformer']},
  {id: 'sources', label: '电源与电机', kinds: ['generator', 'motor', 'battery', 'acSource', 'dcSource']},
  {id: 'protection', label: '保护与无功', kinds: ['fuse', 'capacitor', 'reactor', 'surgeArrester', 'relay']},
  {id: 'network', label: '厂站与节点', kinds: ['stationNode', 'deviceNode', 'bayNode']}
];
const electricalKinds = [...electricalGroups.flatMap(item => item.kinds || []), ...drawiconKinds];
const categories = [
  {id: 'all', label: '全部'},
  {id: 'electrical', label: '电气', kinds: electricalKinds},
  {id: 'drawicon', label: '专用电气', kinds: drawiconKinds},
  {id: 'isometric', label: '立体设备', kinds: isometricSymbols.map(symbol => symbol.kind)},
  {id: 'monitoring', label: '监控图元', kinds: monitoringSymbols.map(symbol => symbol.kind)},
  {id: 'basic', label: '基础', kinds: ['rectangle', 'ellipse', 'text', 'polygon', 'arc', 'roundRectangle']},
  {id: 'data', label: '数据显示', kinds: ['value', 'indicator', 'bar', 'gauge', 'trend', ...monitoringRangeKinds]}
];
function SymbolThumbnail({kind, element}) {
  const original = element || createElement(kind, 0, 0);
  const e = {...original, x: 0, y: 0, rotation: 0, stroke: '#475569', fill: original.fill === 'none' ? 'none' : '#edf4fc'};
  delete e.binding;
  if (e.kind === 'text') e.text = '文字';
  if (e.kind === 'value') e.text = '—';
  const points = e.kind === 'wire' ? e.points : [{x: 0, y: 0}, {x: e.width, y: e.height}];
  const left = Math.min(0, ...points.map(point => point.x)), top = Math.min(0, ...points.map(point => point.y));
  const width = Math.max(e.width, ...points.map(point => point.x)) - left, height = Math.max(e.height, ...points.map(point => point.y)) - top;
  const padding = Math.max(8, Math.max(width, height) * .14);
  return <svg className="sc-symbol-thumbnail" viewBox={`${left - padding} ${top - padding} ${width + padding * 2} ${height + padding * 2}`} aria-hidden="true"><ElementGraphic element={e} compact /></svg>;
}
function ToolButton({icon, children, label, className = '', ...props}) {
  return <button type="button" className={className} aria-label={label || (typeof children === 'string' ? children : undefined)} title={props.title || label || (typeof children === 'string' ? children : undefined)} {...props}><Icon name={icon} size={17} />{children && <span>{children}</span>}</button>;
}
function download(scene, filename = `${scene.screenId}.scene.json`) {
  const url = URL.createObjectURL(new Blob([JSON.stringify(scene, null, 2)], {
    type: 'application/json'
  }));
  const a = document.createElement('a');
  a.href = url;
  a.download = filename;
  a.click();
  setTimeout(() => URL.revokeObjectURL(url), 1000);
}
export function ScreenEditor({
  context
}) {
  const [page, setPage] = useState(null),
    [history, setHistory] = useState(null),
    [stored, setStored] = useState(null),
    [rowVersion, setRowVersion] = useState('0');
  const [selection, setSelection] = useState([]),
    [zoom, setZoom] = useState(.7),
    [fitActive, setFitActive] = useState(true),
    [fitVersion, setFitVersion] = useState(0),
    [grid, setGrid] = useState(true),
    [snap, setSnap] = useState(true),
    [showTerminals, setShowTerminals] = useState(false),
    [focusMode, setFocusMode] = useState(false),
    [preview, setPreview] = useState(false);
  const [busy, setBusy] = useState(false),
    [message, setMessage] = useState('读取工程草稿后可以创建监控图或接线图。'),
    [failure, setFailure] = useState(false),
    [conflict, setConflict] = useState(false);
  const [newOpen, setNewOpen] = useState(false),
    [newId, setNewId] = useState(''),
    [newName, setNewName] = useState(''),
    [template, setTemplate] = useState('electrical');
  const [points, setPoints] = useState([]),
    [pointCursor, setPointCursor] = useState(''),
    [pointsLoaded, setPointsLoaded] = useState(false),
    [pointSearch, setPointSearch] = useState('');
  const [tool, setTool] = useState('select'),
    [wireStart, setWireStart] = useState(null),
    [wireCursor, setWireCursor] = useState(null),
    [marquee, setMarquee] = useState(null),
    [spaceHeld, setSpaceHeld] = useState(false),
    [pointerPosition, setPointerPosition] = useState(null);
  const [leftTab, setLeftTab] = useState('palette'),
    [propertyTab, setPropertyTab] = useState('properties'),
    [paletteCategory, setPaletteCategory] = useState('all'),
    [electricalGroup, setElectricalGroup] = useState('all'),
    [isometricGroup, setIsometricGroup] = useState('all'),
    [monitoringGroup, setMonitoringGroup] = useState('all'),
    [paletteSearch, setPaletteSearch] = useState('');
  const [componentDraft, setComponentDraft] = useState(null), [batchDraft, setBatchDraft] = useState(null),
    [componentError, setComponentError] = useState(''), [clipboardOpen, setClipboardOpen] = useState(false), [clipboardText, setClipboardText] = useState('');
  const modalOpen = newOpen || !!componentDraft || !!batchDraft || clipboardOpen;
  const dialogId = useId();
  const pointVersion = useRef(null);
  const drag = useRef(null),
    host = useRef(null),
    request = useRef(0),
    callbacks = useRef(context),
    abort = useRef(null),
    dialog = useRef(null),
    newButton = useRef(null),
    fitted = useRef(true),
    addition = useRef(0);
  callbacks.current = context;
  const client = useMemo(() => createScreenClient(context), [context.projectId, context.revisionId, context.csrfToken]);
  const scene = history?.present;
  const dirty = !!scene && JSON.stringify(scene) !== stored;
  const editable = context.editable && !preview && !busy && !conflict && !newOpen;
  useEffect(() => {
    callbacks.current.onPendingChange?.(dirty);
  }, [dirty]);
  useEffect(() => {
    const existing = new Set(scene?.elements.map(element => element.id) || []);
    setSelection(current => {
      const next = current.filter(id => existing.has(id));
      return next.length === current.length ? current : next;
    });
  }, [scene]);
  useEffect(() => {if (!scene) setFocusMode(false);}, [!!scene]);
  useEffect(() => {setPointerPosition(null);setComponentDraft(null);setBatchDraft(null);setClipboardOpen(false);}, [scene?.screenId, client]);
  useEffect(() => {
    if (!dirty) return;
    const warn = event => {event.preventDefault(); event.returnValue = '';};
    window.addEventListener('beforeunload', warn);
    return () => window.removeEventListener('beforeunload', warn);
  }, [dirty]);
  useEffect(() => () => {
    request.current++;
    abort.current?.abort();
    callbacks.current.onPendingChange?.(false);
  }, []);
  useEffect(() => {
    const release = () => {setSpaceHeld(false);cancelPointer();};
    const keyup = event => {if (event.code === 'Space') setSpaceHeld(false);};
    window.addEventListener('keyup', keyup);
    window.addEventListener('blur', release);
    return () => {window.removeEventListener('keyup', keyup);window.removeEventListener('blur', release);};
  }, []);
  useEffect(() => {
    const viewport = host.current;
    if (!scene || !viewport) return;
    let frame;
    const schedule = () => {
      if (!fitted.current) return;
      cancelAnimationFrame(frame);
      frame = requestAnimationFrame(() => {
        if (!fitted.current || host.current !== viewport) return;
        setZoom(fitZoom(scene, viewport.clientWidth, viewport.clientHeight, 24));
        viewport.scrollLeft = 0;
        viewport.scrollTop = 0;
      });
    };
    const observer = new ResizeObserver(schedule);
    observer.observe(viewport);
    schedule();
    return () => {cancelAnimationFrame(frame);observer.disconnect();};
  }, [scene?.screenId, scene?.width, scene?.height, fitVersion]);
  useEffect(() => {
    if (!newOpen) return;
    const frame = requestAnimationFrame(() => dialog.current?.querySelector('input')?.focus());
    return () => cancelAnimationFrame(frame);
  }, [newOpen]);
  useEffect(() => {
    if (context.projectId && context.revisionId) void loadList();
  }, [client]);
  useEffect(() => {
    setPoints([]);
    setPointCursor('');
    setPointsLoaded(false);
    pointVersion.current = null;
    if (context.visible && context.projectId && context.revisionId && !dirty) void loadList();
  }, [context.refreshVersion, context.visible]);
  function error(reason) {
    if (reason.status === 401) callbacks.current.onSessionExpired?.();
    setFailure(true);
    setMessage(reason.message || '读取失败，请重试。');
    if (reason.status === 409) setConflict(true);
  }
  function begin() {
    // A gesture is one local history entry. Settle it before any asynchronous
    // read/write can replace the scene or its CAS baseline.
    if (drag.current) pointerUp();
    abort.current?.abort();
    abort.current = new AbortController();
    setBusy(true);
    setFailure(false);
    return ++request.current;
  }
  async function loadList() {
    const n = begin();
    try {
      const result = await client.list(false, abort.current.signal);
      if (n === request.current) {
        setPage(result);
        setMessage('画面列表已读取。保存草稿后，通过工程发布流程生效。');
      }
    } catch (reason) {
      if (n === request.current) error(reason);
    } finally {
      if (n === request.current) setBusy(false);
    }
  }
  async function load(id, asPreview = false) {
    const n = begin();
    try {
      const result = await client.get(id, false, abort.current.signal);
      if (n !== request.current) return;
      setHistory(createHistory(result.scene));
      fitted.current = true;
      setFitActive(true);
      setFitVersion(v => v + 1);
      setStored(JSON.stringify(result.scene));
      setRowVersion(result.rowVersion);
      setPage(p => ({
        ...p,
        revisionRowVersion: result.revisionRowVersion
      }));
      setSelection([]);
      setConflict(false);
      setPreview(asPreview);
      setWireStart(null);
      setWireCursor(null);
      setMarquee(null);
      setPropertyTab('properties');
      setMessage('已读取已保存草稿。');
    } catch (reason) {
      if (n === request.current) error(reason);
    } finally {
      if (n === request.current) setBusy(false);
    }
  }
  function change(next, label = '编辑画面', options) {
    if (!editable || !history) return;
    if (drag.current) pointerUp();
    setHistory(current => current ? commit(current, next, label, options) : current);
    setFailure(false);
  }
  function workingScene() {
    return drag.current?.present || scene;
  }
  function operationError(reason) {
    setFailure(true);
    setMessage([reason.message, ...(reason.details || []).slice(0, 2)].filter(Boolean).join('；'));
  }
  function mutateSelected(fn, label) {
    if (!scene || !editable || modalOpen) return;
    try {change(fn(workingScene(), selection), label || ({duplicateElements: '复制副本', deleteElements: '删除图元', groupElements: '组合图元', ungroupElements: '解组图元'}[fn.name] || '移动图元'));}
    catch (reason) {operationError(reason);}
  }
  function arrange(mode) {
    mutateSelected((source, ids) => arrangeElements(source, ids, mode, ids[0]), arrangementLabels[mode]);
  }
  function addComponent(template) {
    if (!scene || !editable || modalOpen) return;
    try {
      const source = workingScene(), bounds = host.current?.getBoundingClientRect();
      const center = bounds ? pointOf({clientX: bounds.left + bounds.width / 2, clientY: bounds.top + bounds.height / 2}) : {x: 200, y: 160};
      let x = Math.max(0, center.x - template.width / 2), y = Math.max(0, center.y - template.height / 2);
      if (snap) {x = Math.round(x / scene.gridSize) * scene.gridSize;y = Math.round(y / scene.gridSize) * scene.gridSize;}
      const next = instantiateComponent(source, formalTemplate(template), x, y);
      const oldIds = new Set(source.elements.map(e => e.id));
      change(next, `插入组件：${template.name}`);
      setSelection(next.elements.filter(e => !oldIds.has(e.id)).map(e => e.id));
      chooseTool('select');setPropertyTab('bindings');
      setMessage('组件已插入，选择“组件批量绑定”为各插槽关联逻辑点。');
    } catch (reason) {operationError(reason);}
  }
  function captureSelected() {
    if (!editable || !selection.length || modalOpen) return;
    try {setComponentDraft(captureComponent(workingScene(), selection, '新设备组件'));setComponentError('');}
    catch (reason) {operationError(reason);}
  }
  function storeComponent(template) {
    if (!editable || busy) return;
    try {
      const errors = validateComponent(template);
      const next = {...workingScene(), componentTemplates: [...(scene.componentTemplates || []), template]};
      errors.push(...validateScene(next));
      if (errors.length) throw new Error(errors.slice(0, 3).join('；'));
      change(next, `保存组件：${template.name}`);setComponentDraft(null);setLeftTab('components');
      setMessage('组件模板已加入本画面，保存草稿后随工程保留。');
    } catch (reason) {setComponentError(reason.message);}
  }
  async function importComponent(event) {
    const file = event.target.files?.[0];event.target.value = '';
    if (!file || !editable || modalOpen) return;
    const n = begin(), source = workingScene();
    try {
      if (file.size > 2097152) throw new Error('组件文件超过 2 MiB。');
      const data = JSON.parse(await file.text());
      if (n !== request.current) return;
      if (!data || Object.keys(data).sort().join(',') !== 'schemaVersion,template,type' || data.schemaVersion !== 1 || data.type !== 'powercomm-component-template') throw new Error('请选择有效的组件模板文件。');
      const errors = validateComponent(data.template);
      if (errors.length) throw new Error(errors.slice(0, 3).join('；'));
      const template = {...data.template, id: `component-${crypto.randomUUID()}`};
      const next = {...source, componentTemplates: [...(source.componentTemplates || []), template]};
      const failures = validateScene(next);if (failures.length) throw new Error(failures.slice(0, 3).join('；'));
      change(next, `导入组件：${template.name}`);setMessage('组件模板已导入；保存草稿后保留。');
    } catch (reason) {if (n === request.current) operationError(reason);}
    finally {if (n === request.current) setBusy(false);}
  }
  function openBatchBinding() {
    if (!editable || !selection.length || modalOpen) return;
    try {
      const elements = scene.elements.filter(e => selection.includes(e.id));
      if (!elements[0]?.groupId || elements.some(e => e.groupId !== elements[0].groupId)) throw new Error('请选择一个完整组件组进行批量绑定。');
      const slots = componentBindingSlots(scene, selection);
      if (!slots.length) throw new Error('该组件没有绑定槽，可以先将选区保存为组件并设置插槽。');
      setBatchDraft({ids: [...selection], slots});setComponentError('');
    } catch (reason) {operationError(reason);}
  }
  function applyBatchBindings(assignments) {
    if (!editable || busy || !batchDraft) return;
    try {
      if (!pointsLoaded || pointVersion.current !== page?.revisionRowVersion) throw new Error('点目录与当前画面草稿版本不一致，请保存或重新读取后再绑定。');
      change(applyComponentBindings(workingScene(), batchDraft.ids, assignments, points), '组件批量绑定');
      setBatchDraft(null);setMessage('组件全部插槽已应用绑定；保存草稿后保留。');
    } catch (reason) {setComponentError([reason.message, ...(reason.details || []).slice(0, 2)].join('；'));}
  }
  async function copySelection(cut = false) {
    if (!scene || !selection.length || !editable || modalOpen) return;
    const n = begin(), source = workingScene(), ids = [...selection];
    try {
      const snippet = serializeSelection(source, ids);
      localClipboard = JSON.stringify(snippet);
      let system = true;
      try {await navigator.clipboard.writeText(localClipboard);} catch {system = false;}
      clipboardInMemory = !system;
      if (n !== request.current) return;
      if (cut) change(deleteElements(source, ids), '剪切选区');
      if (cut) setSelection([]);
      setMessage(`${cut ? '已剪切' : '已复制'}选区${system ? '到剪贴板' : '到本次编辑会话'}，可跨画面粘贴后重新绑定逻辑点。`);
    } catch (reason) {if (n === request.current) operationError(reason);}
    finally {if (n === request.current) setBusy(false);}
  }
  function pasteText(text) {
    const snippet = normalizeSelectionSnippet(text), bounds = host.current?.getBoundingClientRect();
    const location = (pointerPosition && pointerPosition.x >= 0 && pointerPosition.y >= 0 && pointerPosition.x <= scene.width && pointerPosition.y <= scene.height ? pointerPosition : null) || (bounds ? pointOf({clientX: bounds.left + bounds.width / 2, clientY: bounds.top + bounds.height / 2}) : {x: 80, y: 80});
    const x = snap ? Math.round(location.x / scene.gridSize) * scene.gridSize : location.x;
    const y = snap ? Math.round(location.y / scene.gridSize) * scene.gridSize : location.y;
    const result = pasteSelection(workingScene(), snippet, x, y);
    change(result.scene, '粘贴选区');setSelection(result.ids);setClipboardOpen(false);chooseTool('select');
    setMessage('选区已粘贴，图元、组与资源使用独立 ID；请重新选择逻辑点绑定。');
  }
  async function pasteClipboard() {
    if (!scene || !editable || modalOpen) return;
    const n = begin();
    try {
      let text;
      if (clipboardInMemory && localClipboard) text = localClipboard;
      else {try {text = await navigator.clipboard.readText();} catch {text = localClipboard;}}
      if (n !== request.current) return;
      if (!text) {setClipboardText('');setComponentError('');setClipboardOpen(true);return;}
      pasteText(text);
    } catch (reason) {if (n === request.current) operationError(reason);}
    finally {if (n === request.current) setBusy(false);}
  }
  function property(key, value) {
    if (!scene || !editable) return;
    const source = workingScene();
    if (key === 'width' || key === 'height') {
      if (!Number.isFinite(value) || value < 1 || value > 10000) return;
      let next = source;
      for (const e of source.elements.filter(item => selection.includes(item.id))) {
        const bounds = elementBounds(e);
        next = resizeElement(next, e.id, key === 'width' ? 'e' : 's', key === 'width' ? value - Math.max(1, bounds.width) : 0, key === 'height' ? value - Math.max(1, bounds.height) : 0, false);
      }
      change(next, key === 'width' ? '调整宽度' : '调整高度', {mergeKey: `property:${selection.join(',')}:${key}`});
      return;
    }
    if (['range', 'flow', 'zones', 'arc', 'cornerRadius', 'points'].includes(key)) {
      try {
        change(updateMonitoringProperty(source, selection, key, value), `修改${({range: '量程', flow: '流向', zones: '警戒区间', arc: '圆弧角度', cornerRadius: '圆角比例', points: '多边形顶点'}[key])}`, {mergeKey: `property:${selection.join(',')}:${key}`});
      } catch (reason) {operationError(reason);}
      return;
    }
    const next = clone(source);
    next.elements = next.elements.map(e => selection.includes(e.id) && (key !== 'range' || ['bar', 'gauge'].includes(e.kind)) ? {
      ...e,
      [key]: value
    } : e);
    change(next, `修改${({text: '文字', binding: '点位绑定', range: '量程', stroke: '线条颜色', fill: '填充颜色', rotation: '旋转', x: 'X 坐标', y: 'Y 坐标'}[key] || key)}`, {mergeKey: `property:${selection.join(',')}:${key}`});
  }
  function makeScene(event) {
    event.preventDefault();
    if (dirty || busy || !context.editable) return;
    if (!validId(newId) || !newName.trim()) {
      setFailure(true);
      setMessage('请填写有效的画面 ID 和名称。');
      return;
    }
    if (page.screens.some(s => s.screenId === newId)) {
      setFailure(true);
      setMessage('画面 ID 已存在，请使用列表读取。');
      return;
    }
    const next = createScene(context.projectId, newId, newName.trim(), template);
    setHistory(createHistory(next));
    fitted.current = true;
    setFitActive(true);
    setFitVersion(v => v + 1);
    setStored(null);
    setRowVersion('0');
    setSelection([]);
    setNewOpen(false);
    setConflict(false);
    setPreview(false);
    setWireStart(null);
    setWireCursor(null);
    setTool('select');
    setPropertyTab('properties');
    setMessage('新画面尚未保存。');
  }
  async function save() {
    if (!scene || !editable || !page) return;
    const snapshot = workingScene();
    if (JSON.stringify(snapshot) === stored) return;
    if (drag.current) pointerUp();
    const errors = validateScene(snapshot);
    if (errors.length) {
      setFailure(true);
      setMessage(errors.join('；'));
      return;
    }
    const n = begin();
    try {
      const result = await client.save(snapshot, rowVersion, page.revisionRowVersion, abort.current.signal);
      if (n !== request.current) return;
      setHistory(createHistory(result.scene));
      setStored(JSON.stringify(result.scene));
      setRowVersion(result.rowVersion);
      setPage(p => ({
        ...p,
        revisionRowVersion: result.revisionRowVersion,
        screens: [...(p.screens || []).filter(s => s.screenId !== snapshot.screenId), {
          screenId: snapshot.screenId,
          name: snapshot.name,
          rowVersion: result.rowVersion
        }]
      }));
      setPoints([]);
      setPointCursor('');
      setPointsLoaded(false);
      pointVersion.current = null;
      setMessage('画面草稿已保存，发布后在运行工作区生效。');
      callbacks.current.onChanged?.(context.revisionId);
    } catch (reason) {
      if (n === request.current) {
        error(reason);
        if (reason.status === 0 || reason.status >= 500) {
          setConflict(true);
          setMessage('保存结果待核验，编辑内容已保留。请导出后重新读取画面，核对结果再编辑。');
        }
      }
    } finally {
      if (n === request.current) setBusy(false);
    }
  }
  function add(kind, x, y) {
    if (!scene || !editable) return;
    const source = workingScene();
    if (x === undefined || y === undefined) {
      const bounds = host.current?.getBoundingClientRect();
      const center = bounds ? pointOf({clientX: bounds.left + bounds.width / 2, clientY: bounds.top + bounds.height / 2}) : {x: 120, y: 120};
      const size = createElement(kind, 0, 0);
      const offset = addition.current++ % 5 * scene.gridSize;
      x = Math.max(0, center.x - size.width / 2 + offset);
      y = Math.max(0, center.y - size.height / 2 + offset);
    }
    if (snap) {x = Math.round(x / scene.gridSize) * scene.gridSize;y = Math.round(y / scene.gridSize) * scene.gridSize;}
    const e = createElement(kind, x, y);
    e.layer = Math.min(10000, Math.max(0, ...source.elements.map(e => e.layer)) + 1);
    change({
      ...source,
      elements: [...source.elements, e]
    }, `添加${kindLabel(kind)}`);
    setSelection([e.id]);
    setPropertyTab('properties');
  }
  function pointOf(event, snapped = false) {
    const svg = host.current?.querySelector('svg.sc-scene');
    if (!svg) return {
      x: 0,
      y: 0
    };
    const p = svg.createSVGPoint();
    p.x = event.clientX;
    p.y = event.clientY;
    const matrix = svg.getScreenCTM();
    if (!matrix) return {x: 0, y: 0};
    const q = p.matrixTransform(matrix.inverse());
    return {
      x: snapped && snap ? Math.round(q.x / scene.gridSize) * scene.gridSize : q.x,
      y: snapped && snap ? Math.round(q.y / scene.gridSize) * scene.gridSize : q.y
    };
  }
  function connectionPoint(event, source = scene) {
    if (snap) {
      const terminal = nearestDrawiconTerminal(source, pointOf(event), 12 / Math.max(.05, zoom));
      if (terminal) return {x: terminal.x, y: terminal.y, terminal: true};
    }
    return pointOf(event, true);
  }
  function capture(event) {
    if (drag.current) drag.current.pointerId = event.pointerId;
    host.current?.setPointerCapture(event.pointerId);
    host.current?.focus({preventScroll: true});
    event.preventDefault();
  }
  function fitCanvas() {
    if (!scene || !host.current) return;
    if (drag.current) pointerUp();
    fitted.current = true;
    setFitActive(true);
    setZoom(fitZoom(scene, host.current.clientWidth, host.current.clientHeight, 24));
    requestAnimationFrame(() => {if (host.current) {host.current.scrollLeft = 0;host.current.scrollTop = 0;}});
  }
  function zoomBy(factor, anchor) {
    if (!scene || !host.current) return;
    if (drag.current) pointerUp();
    const viewport = host.current;
    const bounds = viewport.getBoundingClientRect();
    const center = anchor || {clientX: bounds.left + viewport.clientWidth / 2, clientY: bounds.top + viewport.clientHeight / 2};
    const world = pointOf(center);
    const next = Math.max(.05, Math.min(3, zoom * factor));
    fitted.current = false;
    setFitActive(false);
    setZoom(next);
    requestAnimationFrame(() => {
      const svg = viewport.querySelector('svg.sc-scene'), matrix = svg?.getScreenCTM();
      if (!svg || !matrix) return;
      const point = svg.createSVGPoint();point.x = world.x;point.y = world.y;
      const screenPoint = point.matrixTransform(matrix);
      viewport.scrollLeft += screenPoint.x - center.clientX;
      viewport.scrollTop += screenPoint.y - center.clientY;
    });
  }
  useEffect(() => {
    const viewport = host.current;if (!viewport) return;
    const wheel = event => {
      if (!(event.ctrlKey || event.metaKey) || modalOpen) return;
      event.preventDefault();zoomBy(Math.exp(-Math.max(-100, Math.min(100, event.deltaY)) * .004), {clientX: event.clientX, clientY: event.clientY});
    };
    viewport.addEventListener('wheel', wheel, {passive: false});
    return () => viewport.removeEventListener('wheel', wheel);
  }, [scene?.screenId, zoom, modalOpen]);
  function setCanvasZoom(value) {
    if (drag.current) pointerUp();
    fitted.current = false;
    setFitActive(false);
    setZoom(value);
  }
  function startPan(event) {
    if (!host.current) return;
    drag.current = {type: 'pan', x: event.clientX, y: event.clientY, left: host.current.scrollLeft, top: host.current.scrollTop};
    capture(event);
  }
  function canvasPointer(event) {
    if (event.button !== 0 && event.button !== 1) return;
    event.stopPropagation();
    if (drag.current) return;
    if (tool === 'pan' || spaceHeld || event.button === 1) {startPan(event);return;}
    if (preview || busy || modalOpen) return;
    if (!editable || tool !== 'wire') {
      const p = pointOf(event);
      drag.current = {type: 'marquee', start: p, scene, selection: event.shiftKey ? selection : []};
      setMarquee({x: p.x, y: p.y, width: 0, height: 0});
      if (!event.shiftKey) setSelection([]);
      capture(event);
      return;
    }
    const p = connectionPoint(event);
    if (!wireStart) {
      setWireStart(p);
      setWireCursor(p);
      setMessage('再点击一次确定正交连线终点。');
      return;
    }
    const e = createElement('wire', wireStart.x, wireStart.y);
    e.width = Math.max(1, Math.abs(p.x - wireStart.x));
    e.height = Math.max(1, Math.abs(p.y - wireStart.y));
    e.points = [{
      x: 0,
      y: 0
    }, {
      x: p.x - wireStart.x,
      y: 0
    }, {
      x: p.x - wireStart.x,
      y: p.y - wireStart.y
    }];
    e.layer = Math.min(10000, Math.max(0, ...scene.elements.map(item => item.layer)) + 1);
    change({
      ...scene,
      elements: [...scene.elements, e]
    });
    setWireStart(null);
    setWireCursor(null);
    setSelection([e.id]);
  }
  function elementPointer(event, e) {
    event.stopPropagation();
    const keyActivation = event.type === 'keydown';
    if (drag.current || modalOpen) return;
    if (!keyActivation && event.button !== 0 && event.button !== 1) return;
    if (!keyActivation && (tool === 'pan' || spaceHeld || event.button === 1)) {startPan(event);return;}
    if (preview) {
      if (e.linkScreenId && !dirty) void load(e.linkScreenId, true);
      return;
    }
    if (tool === 'wire') {
      if (!keyActivation) canvasPointer(event);
      return;
    }
    let ids = event.altKey ? [e.id] : scene.elements.filter(item => item.id === e.id || e.groupId && item.groupId === e.groupId).map(item => item.id);
    const removing = event.shiftKey && ids.every(id => selection.includes(id));
    if (event.shiftKey) ids = removing ? selection.filter(id => !ids.includes(id)) : [...new Set([...selection, ...ids])];else if (selection.includes(e.id)) ids = selection;
    setSelection(ids);
    if (!editable || removing || keyActivation || event.button !== 0 || !ids.length) return;
    drag.current = {
      type: 'move',
      start: pointOf(event),
      scene,
      history,
      ids
    };
    capture(event);
  }
  function resizePointer(event, e, handle) {
    event.stopPropagation();
    if (drag.current || !editable || event.button !== 0 || e.rotation % 360 !== 0) return;
    drag.current = {type: 'resize', start: pointOf(event), scene, history, id: e.id, handle};
    capture(event);
  }
  function wirePointPointer(event, e, index) {
    event.stopPropagation();
    if (drag.current || !editable || event.button !== 0 || e.rotation % 360 !== 0) return;
    drag.current = {type: 'wire-point', scene, history, id: e.id, index};
    capture(event);
  }
  function pointerMove(event) {
    const p = pointOf(event);
    setPointerPosition({x: Math.round(p.x), y: Math.round(p.y)});
    if (wireStart && editable) setWireCursor(connectionPoint(event));
    const d = drag.current;
    if (!d) return;
    if (d.pointerId !== event.pointerId) return;
    if (d.type === 'pan') {
      host.current.scrollLeft = d.left - (event.clientX - d.x);
      host.current.scrollTop = d.top - (event.clientY - d.y);
      return;
    }
    if (d.type === 'marquee') {
      const box = {x: Math.min(p.x, d.start.x), y: Math.min(p.y, d.start.y), width: Math.abs(p.x - d.start.x), height: Math.abs(p.y - d.start.y)};
      setMarquee(box);
      if (box.width > 2 || box.height > 2) setSelection([...new Set([...d.selection, ...marqueeSelection(d.scene, box)])]);
      return;
    }
    if (!editable) return;
    const endpoint = d.type === 'wire-point' ? connectionPoint(event, d.scene) : null;
    const present = d.type === 'resize' ? resizeElement(d.scene, d.id, d.handle, p.x - d.start.x, p.y - d.start.y, snap)
      : d.type === 'wire-point' ? moveWireEndpoint(d.scene, d.id, d.index, endpoint, snap && !endpoint.terminal)
      : moveElements(d.scene, d.ids, p.x - d.start.x, p.y - d.start.y, snap);
    d.present = present;
    setHistory({
      ...d.history,
      present
    });
  }
  function pointerUp(event) {
    if (!drag.current) return;
    const d = drag.current;
    if (event && d.pointerId !== event.pointerId) return;
    drag.current = null;
    setMarquee(null);
    if (host.current?.hasPointerCapture(d.pointerId)) host.current.releasePointerCapture(d.pointerId);
    if (['move', 'resize', 'wire-point'].includes(d.type)) setHistory(editable ? commit(d.history, d.present || d.scene, ({move: '移动图元', resize: '调整尺寸', 'wire-point': '调整连线端点'}[d.type])) : d.history);
  }
  function cancelPointer(event) {
    const d = drag.current;
    if (event && d && d.pointerId !== event.pointerId) return;
    drag.current = null;
    setMarquee(null);
    if (d && host.current?.hasPointerCapture(d.pointerId)) host.current.releasePointerCapture(d.pointerId);
    if (d?.history) setHistory(d.history);
  }
  function selectObject(event, e) {
    if (preview) return;
    const ids = event.altKey ? [e.id] : scene.elements.filter(item => item.id === e.id || e.groupId && item.groupId === e.groupId).map(item => item.id);
    setSelection(event.shiftKey ? ids.every(id => selection.includes(id)) ? selection.filter(id => !ids.includes(id)) : [...new Set([...selection, ...ids])] : ids);
  }
  function chooseTool(next) {
    if (drag.current) pointerUp();
    setTool(next);
    setWireStart(null);
    setWireCursor(null);
  }
  function canvasDrop(event) {
    if (event.dataTransfer.types.includes('Files')) {
      event.preventDefault();
      setMessage('请通过“添加图片资源”或“导入场景”选择文件，导入前会校验类型、尺寸与场景格式。');
      return;
    }
    if (!editable) return;
    const kind = event.dataTransfer.getData('application/x-powercomm-screen-element');
    if (!kinds.some(item => item.kind === kind && kind !== 'image' && kind !== 'wire')) return;
    event.preventDefault();
    const p = pointOf(event, true);
    chooseTool('select');
    add(kind, p.x, p.y);
  }
  function keyboard(event) {
    if (modalOpen) return;
    const mod = event.ctrlKey || event.metaKey;
    if (mod && event.key.toLowerCase() === 's' && !newOpen) {event.preventDefault();void save();return;}
    if (event.key === 'Escape' && !newOpen) {
      if (drag.current || wireStart) {
        event.preventDefault();
        if (drag.current) cancelPointer();
        setWireStart(null);
        setWireCursor(null);
        setTool('select');
        return;
      }
      if (focusMode) {event.preventDefault();setFocusMode(false);return;}
    }
    if (['INPUT', 'TEXTAREA', 'SELECT', 'BUTTON'].includes(event.target.tagName) || newOpen || !scene || !history) return;
    if (event.code === 'Space') {event.preventDefault();setSpaceHeld(true);return;}
    if (event.key === '+' || event.key === '=') {event.preventDefault();zoomBy(1.2);return;}
    if (event.key === '-') {event.preventDefault();zoomBy(1 / 1.2);return;}
    if (event.key === '0') {event.preventDefault();fitCanvas();return;}
    if (event.key.toLowerCase() === 'h' && !mod) {event.preventDefault();chooseTool('pan');return;}
    if (drag.current && event.key !== 'Escape') {event.preventDefault();return;}
    if (!editable) return;
    let handled = true;
    if (mod && event.key.toLowerCase() === 'c') void copySelection();else if (mod && event.key.toLowerCase() === 'x') void copySelection(true);else if (mod && event.key.toLowerCase() === 'v') void pasteClipboard();else if (mod && event.key.toLowerCase() === 'z') setHistory(event.shiftKey ? redo(history) : undo(history));else if (mod && event.key.toLowerCase() === 'y') setHistory(redo(history));else if (mod && event.key.toLowerCase() === 'd') mutateSelected(duplicateElements);else if (event.key === 'Delete' || event.key === 'Backspace') {
      mutateSelected(deleteElements);
      setSelection([]);
    } else if (event.key === 'Escape') {
      if (drag.current) cancelPointer();
      setWireStart(null);
      setWireCursor(null);
      setTool('select');
      setSelection([]);
    } else if (mod && event.key.toLowerCase() === 'a') {
      setSelection(scene.elements.map(item => item.id));
    } else if (mod && event.key.toLowerCase() === 'g') {
      mutateSelected(event.shiftKey ? ungroupElements : groupElements);
    } else if (event.key.toLowerCase() === 'v' && !mod) {
      chooseTool('select');
    } else if (event.key.toLowerCase() === 'w' && !mod) {
      chooseTool('wire');
    } else if (['ArrowLeft', 'ArrowRight', 'ArrowUp', 'ArrowDown'].includes(event.key)) {
      const n = event.shiftKey ? scene.gridSize : 1;
      mutateSelected((s, ids) => moveElements(s, ids, event.key === 'ArrowLeft' ? -n : event.key === 'ArrowRight' ? n : 0, event.key === 'ArrowUp' ? -n : event.key === 'ArrowDown' ? n : 0, false));
    } else handled = false;
    if (handled) event.preventDefault();
  }
  async function loadPoints(more = false) {
    const n = begin();
    try {
      const q = new URLSearchParams({
        projectId: context.projectId,
        revisionId: context.revisionId,
        limit: '50'
      });
      if (more && pointCursor) q.set('afterPointId', pointCursor);
      const response = await fetch(`/api/v1/screens/points?${q}`, {
        credentials: 'same-origin',
        cache: 'no-store',
        signal: AbortSignal.any([abort.current.signal, AbortSignal.timeout(15000)])
      });
      const body = await response.json();
      if (!response.ok) throw Object.assign(new Error(body.message || '点目录读取失败。'), {
        status: response.status
      });
      if (n !== request.current) return;
      if (body.schemaVersion !== 1 || body.projectId !== context.projectId || body.revisionId !== context.revisionId || !/^[1-9][0-9]*$/.test(body.revisionRowVersion) || !Array.isArray(body.points) || body.points.length > 50 || body.points.some(p => !validId(p.pointId) || typeof p.name !== 'string' || typeof p.unit !== 'string' || !Array.isArray(p.nodes) || p.nodes.some(node => !validId(node)))) throw new Error('点目录返回范围不匹配。');
      if (more && pointVersion.current !== body.revisionRowVersion) {
        setPoints([]);
        setPointCursor('');
        setPointsLoaded(false);
        throw new Error('点目录的草稿版本已变化，请重新读取第一页。');
      }
      pointVersion.current = body.revisionRowVersion;
      setPoints(p => more ? [...p, ...body.points] : body.points);
      setPointCursor(body.nextAfterPointId || '');
      setPointsLoaded(true);
      setMessage('请选择当前草稿的逻辑点和来源节点。');
    } catch (reason) {
      if (n === request.current) error(reason);
    } finally {
      if (n === request.current) setBusy(false);
    }
  }
  function bind(value) {
    if (!scene || !selected || !editable) return;
    if (bindingSelectionHint) {
      setFailure(true);
      setMessage(bindingSelectionHint);
      return;
    }
    if (!value) {
      const next = clone(scene);
      next.elements = next.elements.map(e => {
        if (!selection.includes(e.id)) return e;
        const result = {
          ...e
        };
        delete result.binding;
        return result;
      });
      change(next);
      return;
    }
    const [pointId, nodeId] = JSON.parse(value);
    const point = points.find(p => p.pointId === pointId);
    if (!point || !point.nodes.includes(nodeId)) {
      setFailure(true);
      setMessage('该绑定不在已读取点目录中，请重新读取当前草稿的点目录后选择。');
      return;
    }
    property('binding', defaultElementBinding(selected, point, nodeId));
  }

  async function resourceUpload(event) {
    const file = event.target.files?.[0];
    event.target.value = '';
    if (!file || !editable) return;
    const source = workingScene();
    const n = begin();
    try {
      if (!['image/png', 'image/jpeg'].includes(file.type) || file.size > 512 * 1024) throw new Error('请使用不超过 512 KiB 的 PNG 或 JPEG。');
      const bytes = new Uint8Array(await file.arrayBuffer());
      const digest = await crypto.subtle.digest('SHA-256', bytes);
      const sha256 = Array.from(new Uint8Array(digest), v => v.toString(16).padStart(2, '0')).join('');
      let binary = '';
      for (let i = 0; i < bytes.length; i++) binary += String.fromCharCode(bytes[i]);
      const id = `res-${sha256.slice(0, 16)}`;
      if (n !== request.current) return;
      const e = createElement('image', 80, 80);
      e.layer = Math.min(10000, Math.max(0, ...source.elements.map(e => e.layer)) + 1);
      e.resourceId = id;
      const next = {
        ...source,
        resources: source.resources.some(r => r.id === id) ? source.resources : [...source.resources, {
          id,
          mediaType: file.type,
          sha256,
          dataBase64: btoa(binary)
        }],
        elements: [...source.elements, e]
      };
      const errors = validateScene(next);
      if (errors.length) throw new Error(errors[0]);
      change(next);
      setSelection([e.id]);
    } catch (reason) {
      if (n === request.current) error(reason);
    } finally {
      if (n === request.current) setBusy(false);
    }
  }
  async function importScene(event) {
    const file = event.target.files?.[0];
    event.target.value = '';
    if (!file || !editable) return;
    const n = begin();
    try {
      if (file.size > 2 * 1024 * 1024) throw new Error('场景文件超过 2 MiB。');
      const next = JSON.parse(await file.text());
      if (n !== request.current) return;
      next.projectId = context.projectId;
      next.screenId = scene.screenId;
      const errors = validateScene(next);
      if (errors.length) throw new Error(errors.join('；'));
      change(next);
      setSelection([]);
      setMessage('场景已导入编辑区，保存前不会改变草稿或运行画面。');
    } catch (reason) {
      if (n === request.current) error(reason);
    } finally {
      if (n === request.current) setBusy(false);
    }
  }
  function openDialog() {
    setNewOpen(true);
    setNewId(`screen-${Date.now().toString(36)}`);
    setNewName('10 kV 主接线图');
    setTemplate('electrical');
  }
  function closeDialog() {
    setNewOpen(false);
    requestAnimationFrame(() => newButton.current?.focus());
  }
  function dialogKeyDown(event) {
    event.stopPropagation();
    if (event.key === 'Escape') {event.preventDefault();closeDialog();return;}
    if (event.key !== 'Tab') return;
    const focusable = [...dialog.current.querySelectorAll('input, select, button')].filter(item => !item.disabled);
    const first = focusable[0], last = focusable[focusable.length - 1];
    if (event.shiftKey && document.activeElement === first) {event.preventDefault();last?.focus();}
    else if (!event.shiftKey && document.activeElement === last) {event.preventDefault();first?.focus();}
  }
  const selected = scene?.elements.find(e => e.id === selection[0]);
  const selectedSymbol = drawiconSymbols.get(selected?.kind);
  const selectedIsometric = isometricSymbolMap.get(selected?.kind);
  const selectedMonitoring = monitoringSymbolMap.get(selected?.kind);
  const selectedMonitoringTerminals = selected ? monitoringTerminalPositions(selected) : [];
  const componentTemplates = [...builtInComponents.map(t => ({...t, builtin: true})), ...(scene?.componentTemplates || [])];
  const referenceName = selected?.groupId ? scene.elements.find(e => e.groupId === selected.groupId && e.kind === 'text')?.text || '首选组' : selected?.text || kindLabel(selected?.kind);
  const selectedHasSlots = !!selected?.groupId && scene?.elements.some(e => e.groupId === selected.groupId && e.bindingSlot);
  const selectedMembers = scene?.elements.filter(e => selection.includes(e.id)) || [];
  const selectedGroups = new Set(selectedMembers.map(e => e.groupId).filter(Boolean));
  const selectionHasSlots = scene?.elements.some(e => e.bindingSlot && (selection.includes(e.id) || selectedGroups.has(e.groupId)));
  const bindingSelectionHint = selection.length <= 1 ? '' : selectionHasSlots
    ? '请仅选择一个组件组，通过组件批量绑定设置插槽；Alt 点击可选择组内单个图元。'
    : selectedMembers.some(e => e.kind !== selected?.kind) ? '不同类型的图元请分别绑定，以保留各自的显示方式和状态含义。' : '';
  const selectedBounds = scene && selection.length ? selectionBounds(scene, selection) : null;
  const options = points.filter(p => `${p.pointId} ${p.name}`.toLowerCase().includes(pointSearch.toLowerCase())).flatMap(p => (p.nodes || []).map(nodeId => ({point: p, nodeId})));
  const category = categories.find(item => item.id === paletteCategory);
  const electricalCategory = ['electrical', 'drawicon'].includes(paletteCategory) ? electricalGroups.find(item => item.id === electricalGroup) : null;
  const paletteKinds = kinds.filter(item => item.kind !== 'image' && (!category?.kinds || category.kinds.includes(item.kind))
    && (!electricalCategory?.kinds || electricalCategory.kinds.includes(item.kind) || drawiconSymbols.get(item.kind)?.category === electricalCategory.id)
    && (paletteCategory !== 'isometric' || isometricGroup === 'all' || isometricSymbolMap.get(item.kind)?.category === isometricGroup)
    && (paletteCategory !== 'monitoring' || monitoringGroup === 'all' || monitoringSymbolMap.get(item.kind)?.category === monitoringGroup)
    && `${item.label} ${item.kind} ${isometricSymbolMap.get(item.kind)?.keywords || ''} ${monitoringSymbolMap.get(item.kind)?.label || ''}`.toLowerCase().includes(paletteSearch.toLowerCase()));
  const objects = scene ? [...scene.elements].sort((a, b) => b.layer - a.layer).filter(e => `${e.text} ${kindLabel(e.kind)} ${e.id} ${e.binding?.pointId || ''} ${e.groupId || ''}`.toLowerCase().includes(paletteSearch.toLowerCase())) : [];
  const bindingCount = scene ? new Set(scene.elements.filter(e => e.binding).map(e => JSON.stringify([e.binding.nodeId, e.binding.pointId]))).size : 0;
  const templates = useMemo(() => [
    {id: 'blank', label: '空白画面', detail: '从空白画布开始自由绘制', scene: createScene('template', 'blank', '空白画面', 'blank')},
    {id: 'electrical', label: '电气主接线图', detail: '母线、开关与出线设备', scene: createScene('template', 'electrical', '电气主接线图', 'electrical')},
    {id: 'monitor', label: '监控概览', detail: '设备状态与关键测量值', scene: createScene('template', 'monitor', '监控概览', 'monitor')},
    {id: 'substation', label: '变电站设备总览', detail: '立体设备、量测与命名绑定槽', scene: createScene('template', 'substation', '变电站设备总览', 'substation')}
  ], []);
  function bindingControls(detailed = false) {
    if (!selected) return null;
    if (bindingSelectionHint) return <><p className="sc-field-hint">{bindingSelectionHint}</p></>;
    return <>
      <div className="sc-binding-heading"><span>{selected.binding ? '已关联逻辑点' : '未关联逻辑点'}</span><ToolButton icon="refresh" disabled={!editable} onClick={() => void loadPoints()}>读取点目录</ToolButton></div>
      <label className="sc-search-field"><Icon name="search" size={15} /><input aria-label="筛选已读取点" placeholder="搜索逻辑点名称或 ID" value={pointSearch} onChange={e => setPointSearch(e.target.value)} /></label>
      <label>逻辑点与来源<select aria-label="绑定逻辑点" disabled={!editable || !pointsLoaded} value={selected.binding ? JSON.stringify([selected.binding.pointId, selected.binding.nodeId]) : ''} onChange={e => bind(e.target.value)}>
        <option value="">不绑定</option>
        {selected.binding && !options.some(o => o.point.pointId === selected.binding.pointId && o.nodeId === selected.binding.nodeId) && <option value={JSON.stringify([selected.binding.pointId, selected.binding.nodeId])}>{selected.binding.pointId} · {selected.binding.nodeId}（当前绑定）</option>}
        {options.map(({point, nodeId}, i) => <option key={`${point.pointId}:${nodeId}:${i}`} value={JSON.stringify([point.pointId, nodeId])}>{point.name || point.pointId} · {nodeId}</option>)}
      </select></label>
      {!pointsLoaded && <p className="sc-field-hint">读取当前工程草稿的点目录后选择来源。</p>}
      {selected.binding && <div className="sc-binding-summary"><Icon name="link" size={14} /><div><strong>{selected.binding.pointId}</strong><span>{selected.binding.nodeId}</span></div></div>}
      {pointCursor && <button type="button" disabled={!editable} onClick={() => void loadPoints(true)}>读取更多点位</button>}
      {!detailed && selected.binding && <button type="button" className="sc-text-button" onClick={() => setPropertyTab('bindings')}>设置显示与状态映射</button>}
      {detailed && selected.binding && <>
        <div className="sc-property-section"><h3>显示方式</h3><label>绑定属性<select disabled={!editable} value={selected.binding.property} onChange={e => property('binding', {...selected.binding, property: e.target.value})}><option value="value">数值</option><option value="state">设备状态</option></select></label>
          <div className="sc-field-grid"><label>单位<input value={selected.binding.unit} maxLength="32" disabled={!editable} onChange={e => property('binding', {...selected.binding, unit: e.target.value})} /></label><label>小数位<input type="number" min="0" max="6" value={selected.binding.decimals} disabled={!editable} onChange={e => property('binding', {...selected.binding, decimals: Number(e.target.value)})} /></label></div>
        </div>
        <details className="sc-property-section sc-state-mapping"><summary>状态文字与颜色 <span>{selected.binding.states.length} 条</span></summary>
          <p className="sc-field-hint">按源值匹配显示文字与颜色；未知或陈旧数据保留质量标记。</p>
          {selected.binding.states.map((state, i) => <div className="sc-state" key={i}>
            <input aria-label={`状态值 ${i + 1}`} placeholder="源值" value={state.value} disabled={!editable} onChange={e => {const binding = clone(selected.binding);binding.states[i].value = e.target.value;property('binding', binding);}} />
            <input aria-label={`状态文字 ${i + 1}`} placeholder="显示文字" value={state.label} disabled={!editable} onChange={e => {const binding = clone(selected.binding);binding.states[i].label = e.target.value;property('binding', binding);}} />
            <input aria-label={`状态颜色 ${i + 1}`} type="color" value={state.color} disabled={!editable} onChange={e => {const binding = clone(selected.binding);binding.states[i].color = e.target.value;property('binding', binding);}} />
            <ToolButton icon="close" label={`删除状态映射 ${i + 1}`} disabled={!editable} onClick={() => {const binding = clone(selected.binding);binding.states.splice(i, 1);property('binding', binding);}} />
          </div>)}
          <ToolButton icon="plus" disabled={!editable || selected.binding.states.length >= 32} onClick={() => {const used = new Set(selected.binding.states.map(state => state.value));let n = 1;while (used.has(`state-${n}`)) n++;property('binding', {...selected.binding, states: [...selected.binding.states, {value: `state-${n}`, color: '#64748b', label: '新状态'}]});}}>添加状态映射</ToolButton>
        </details>
      </>}
    </>;
  }
  if (!context.projectId || !context.revisionId) return <div className="sc-empty"><Icon name="layers" size={32} /><h2>监控图与电气接线图</h2><p>选择工程并点击“开始编辑”，即可建立画面草稿。</p></div>;
  return <section className={`sc-app sc-editor ${focusMode ? 'sc-editor-focus' : ''}`} onKeyDown={keyboard} tabIndex="0" aria-label="图形编辑器">
    <header className="sc-heading"><div className="sc-heading-copy"><span className="sc-heading-icon"><Icon name="layers" size={22} /></span><div><h1>监控图与接线图</h1><p>画面设计、逻辑点绑定与工程发布</p></div></div><div className="sc-heading-state"><span className={`sc-tag ${dirty ? 'sc-tag-dirty' : ''}`}>{preview ? '只读预览' : conflict ? '保存结果待核验' : dirty ? '有未保存修改' : '工程草稿'}</span><span className="sc-revision-label" title={context.revisionId}>{context.revisionId}</span></div></header>
    <div className="sc-toolbar sc-documentbar">
      <div className="sc-document-picker"><label>画面<select aria-label="选择画面" value={scene?.screenId || ''} disabled={dirty || busy} onChange={e => e.target.value && void load(e.target.value)}><option value="">选择画面…</option>{page?.screens.map(s => <option key={s.screenId} value={s.screenId}>{s.name}</option>)}{scene && !page?.screens.some(s => s.screenId === scene.screenId) && <option value={scene.screenId}>{scene.name} · 新画面</option>}</select></label><ToolButton icon="refresh" label="刷新列表" disabled={dirty || busy} onClick={() => void loadList()} /><button type="button" ref={newButton} disabled={!page || dirty || busy || !context.editable} onClick={openDialog}><Icon name="plus" size={17} /><span>新建画面</span></button></div>
      <div className="sc-document-actions">
        {scene && <><ToolButton icon={focusMode ? 'back' : 'expand'} aria-pressed={focusMode} className={focusMode ? 'is-active' : ''} disabled={busy} onClick={() => setFocusMode(value => !value)}>{focusMode ? '退出专注' : '专注编辑'}</ToolButton><ToolButton icon={preview ? 'back' : 'preview'} disabled={busy} onClick={() => {setPreview(!preview);setWireStart(null);setWireCursor(null);}}>{preview ? '返回编辑' : '只读预览'}</ToolButton><ToolButton icon="download" label="导出场景" onClick={() => download(scene)} /><label className={`sc-upload sc-icon-upload ${!editable ? 'sc-disabled' : ''}`} title="导入场景"><Icon name="upload" size={17} /><span className="sc-visually-hidden">导入场景</span><input aria-label="导入场景" type="file" accept="application/json,.json" disabled={!editable} onChange={importScene} /></label>
        {(dirty || conflict) && <button type="button" disabled={busy} onClick={() => {if (rowVersion === '0' && !conflict) {setHistory(null);setStored(null);setSelection([]);} else void load(scene.screenId);}}>{conflict ? '重新读取核验' : '放弃修改'}</button>}
        {conflict && <button type="button" disabled={busy} onClick={() => {setHistory(null);setStored(null);setRowVersion('0');setSelection([]);setConflict(false);void loadList();}}>丢弃本地编辑并刷新列表</button>}</>}
        <ToolButton icon="save" className="sc-primary" disabled={!dirty || !editable || !page} onClick={() => void save()}>保存草稿</ToolButton>
      </div>
    </div>
    <p className={failure ? 'sc-message sc-error' : 'sc-message'} role={failure ? 'alert' : 'status'}><span className={`sc-message-dot ${busy ? 'is-busy' : ''}`} />{busy ? '正在处理，请稍候…' : message}{conflict ? ' 编辑内容已保留，请导出后重新读取画面核对。' : ''}</p>
    {!scene ? <div className="sc-empty sc-editor-empty"><span className="sc-empty-symbol"><Icon name="layers" size={42} /></span><h2>建立你的第一张监控画面</h2><p>从电气主接线、设备监控模板或空白画布开始。<br />画面草稿保存后，随工程发布到运行工作区。</p><ToolButton icon="plus" className="sc-primary" disabled={!page || busy || !context.editable} onClick={openDialog}>从模板创建画面</ToolButton>{!!page?.screens.length && <p>也可以从上方列表读取已有画面。</p>}</div> : <>
      <div className="sc-toolbar sc-editbar">
        <div className="sc-toolgroup sc-mode-tools" role="group" aria-label="绘制工具"><ToolButton icon="select" label="选择工具" title="选择 · V / Shift 多选" aria-pressed={tool === 'select' && !spaceHeld} className={tool === 'select' && !spaceHeld ? 'is-active' : ''} disabled={preview || busy} onClick={() => chooseTool('select')} /><ToolButton icon="pan" label="平移工具" title="平移 · H / 按住空格拖动画布" aria-pressed={tool === 'pan' || spaceHeld} className={tool === 'pan' || spaceHeld ? 'is-active' : ''} onClick={() => chooseTool('pan')} /><ToolButton icon="wire" label="连线工具" title="正交连线 · W / 依次点击起点与终点" aria-pressed={tool === 'wire'} className={tool === 'wire' ? 'is-active' : ''} disabled={!editable} onClick={() => chooseTool(tool === 'wire' ? 'select' : 'wire')} /></div>
        <div className="sc-toolgroup" role="group" aria-label="编辑操作"><ToolButton icon="undo" label="撤销" title="撤销 · Ctrl+Z" disabled={!editable || !history.past.length} onClick={() => setHistory(undo(history))} /><ToolButton icon="redo" label="重做" title="重做 · Ctrl+Shift+Z" disabled={!editable || !history.future.length} onClick={() => setHistory(redo(history))} /><ToolButton icon="copy" label="复制副本" title="复制副本 · Ctrl+D" disabled={!editable || !selection.length} onClick={() => mutateSelected(duplicateElements)} /><ToolButton icon="delete" label="删除" title="删除 · Delete" disabled={!editable || !selection.length} onClick={() => {mutateSelected(deleteElements);setSelection([]);}} /></div>
        <div className="sc-toolgroup" role="group" aria-label="剪贴板与操作历史">
          <ToolButton icon="copy" label="复制选区" title="跨画面复制 · Ctrl+C" disabled={!editable || !selection.length} onClick={() => void copySelection()} />
          <ToolButton icon="document" label="粘贴选区" title="粘贴选区 · Ctrl+V" disabled={!editable} onClick={() => void pasteClipboard()} />
          <details className="sc-history-menu"><summary>历史 <span>{history.past.length}</span></summary><div role="group" aria-label="操作历史">{historySteps(history).map(step => <button type="button" key={step.index} disabled={!editable || step.current} aria-current={step.current ? 'step' : undefined} onClick={event => {setHistory(jumpHistory(history, step.index));event.currentTarget.closest('details').open = false;}}><span>{step.current ? '●' : step.index}</span>{step.label}</button>)}</div></details>
        </div>
        <div className="sc-toolgroup" role="group" aria-label="组合与排列"><ToolButton icon="group" label="分组" title="分组 · Ctrl+G" disabled={!editable || selection.length < 2} onClick={() => mutateSelected(groupElements)} /><ToolButton icon="ungroup" label="解组" title="解组 · Ctrl+Shift+G" disabled={!editable || !selection.length} onClick={() => mutateSelected(ungroupElements)} /><label className="sc-toolbar-select"><Icon name="align" size={17} /><select aria-label="对齐图元" disabled={!editable || selection.length < 2} value="" title="对齐到首选对象或首选组" onChange={e => arrange(e.target.value)}><option value="">对齐</option>{[['left', '左对齐'], ['right', '右对齐'], ['top', '顶对齐'], ['bottom', '底对齐'], ['center', '水平居中'], ['middle', '垂直居中']].map(([id, label]) => <option key={id} value={id}>{label}</option>)}</select></label><label className="sc-toolbar-select"><Icon name="layers" size={17} /><select aria-label="排列图元" disabled={!editable || !selection.length} value="" onChange={e => mutateSelected((s, ids) => reorderElements(s, ids, e.target.value))}><option value="">图层</option><option value="front">置于顶层</option><option value="back">置于底层</option><option value="up">上移一层</option><option value="down">下移一层</option></select></label></div>
        <div className="sc-toolgroup"><label className="sc-toolbar-select"><Icon name="fit" size={17} /><select aria-label="尺寸与间距" disabled={!editable || selection.length < 2} value="" onChange={e => arrange(e.target.value)}><option value="">尺寸 / 间距</option>{['width', 'height', 'size', 'distributeX', 'distributeY'].map(mode => <option key={mode} value={mode}>{arrangementLabels[mode]}</option>)}</select></label></div>
        <div className="sc-toolgroup sc-canvas-options"><label><input type="checkbox" checked={grid} onChange={e => setGrid(e.target.checked)} />网格</label><label><input type="checkbox" checked={snap} onChange={e => setSnap(e.target.checked)} />吸附</label><label><input type="checkbox" checked={showTerminals} onChange={e => setShowTerminals(e.target.checked)} />端子</label></div>
        <div className="sc-zoom-control"><ToolButton icon="zoomOut" label="缩小画布" onClick={() => zoomBy(1 / 1.2)} /><select aria-label="画布缩放" value={zoom} onChange={e => setCanvasZoom(Number(e.target.value))}>{[...new Set([.1, .25, .5, .75, 1, 1.5, 2, 3, zoom])].sort((a, b) => a - b).map(n => <option key={n} value={n}>{Math.round(n * 100)}%</option>)}</select><ToolButton icon="zoomIn" label="放大画布" onClick={() => zoomBy(1.2)} /><ToolButton icon="fit" label="适应画布" title="适应画布 · 0" aria-pressed={fitActive} className={fitActive ? 'is-active' : ''} onClick={fitCanvas} /></div>
      </div>
      {preview && <p className="sc-preview"><Icon name="preview" size={16} />编辑预览 · 未发布 · 未连接实时数据 · 所有图元仅展示</p>}
      <div className="sc-workbench">
        <aside className="sc-palette" aria-label="图元与对象面板">
          <div className="sc-panel-tabs" role="tablist" aria-label="左侧面板"><button type="button" role="tab" aria-selected={leftTab === 'palette'} className={leftTab === 'palette' ? 'is-active' : ''} onClick={() => setLeftTab('palette')}>图元库</button><button type="button" role="tab" aria-selected={leftTab === 'components'} className={leftTab === 'components' ? 'is-active' : ''} onClick={() => setLeftTab('components')}>组件库</button><button type="button" role="tab" aria-selected={leftTab === 'objects'} className={leftTab === 'objects' ? 'is-active' : ''} onClick={() => setLeftTab('objects')}>对象 <span>{scene.elements.length}</span></button></div>
          {leftTab !== 'components' && <label className="sc-search-field sc-palette-search"><Icon name="search" size={16} /><input aria-label={leftTab === 'palette' ? '搜索图元' : '搜索对象'} placeholder={leftTab === 'palette' ? '搜索图元…' : '名称、类型或点位…'} value={paletteSearch} onChange={e => setPaletteSearch(e.target.value)} /></label>}
          {leftTab === 'components' ? <ComponentLibrary templates={componentTemplates} editable={editable} canCapture={!!selection.length} onInsert={addComponent} onCapture={captureSelected} onImport={importComponent}
            onDelete={template => change({...scene, componentTemplates: scene.componentTemplates.filter(t => t.id !== template.id)}, `删除组件：${template.name}`)}
            onExport={template => download({schemaVersion: 1, type: 'powercomm-component-template', template: formalTemplate(template)}, `${template.id}.component.json`)} /> : leftTab === 'palette' ? <>
            <div className="sc-palette-categories" role="group" aria-label="图元分类">{categories.map(item => <button type="button" key={item.id} aria-pressed={paletteCategory === item.id} className={paletteCategory === item.id ? 'is-active' : ''} onClick={() => setPaletteCategory(item.id)}>{item.label}</button>)}</div>
            {['electrical', 'drawicon'].includes(paletteCategory) && <label className="sc-palette-subcategory">电气分类<select aria-label="电气图元分类" value={electricalGroup} onChange={event => setElectricalGroup(event.target.value)}>{electricalGroups.map(item => <option key={item.id} value={item.id}>{item.label}</option>)}</select></label>}
            {paletteCategory === 'isometric' && <><label className="sc-palette-subcategory">设备分类<select aria-label="立体设备分类" value={isometricGroup} onChange={event => setIsometricGroup(event.target.value)}><option value="all">全部设备</option>{isometricGroups.map(group => <option key={group.id} value={group.id}>{group.label}</option>)}</select></label><div className="sc-symbol-library-note sc-isometric-library-note"><strong>{isometricSymbols.length} 种变电站设备</strong><span>固定等轴视角 · 拖入画布后绑定点位</span></div></>}
            {paletteCategory === 'monitoring' && <><label className="sc-palette-subcategory">监控分类<select aria-label="监控图元分类" value={monitoringGroup} onChange={event => setMonitoringGroup(event.target.value)}><option value="all">全部监控图元</option>{monitoringGroups.map(group => <option key={group.id} value={group.id}>{group.label}</option>)}</select></label><div className="sc-symbol-library-note"><strong>{monitoringSymbols.length} 种监控图元</strong><span>流向 · 挂牌 · 仪表 · 电网节点 · 自定义绘图</span></div></>}
            {paletteCategory === 'drawicon' && <div className="sc-symbol-library-note"><strong>{drawiconKinds.length} 种自绘图元</strong><span>绕组接法 · 开关设备 · 无功补偿</span></div>}
            <div className="sc-symbol-grid">{paletteKinds.map(item => <button type="button" className={`sc-symbol-card ${tool === 'wire' && item.kind === 'wire' ? 'is-active' : ''}`} key={item.kind} disabled={!editable} aria-label={item.label} aria-pressed={item.kind === 'wire' ? tool === 'wire' : undefined} title={item.kind === 'wire' ? '点击后在画布选择连线起点与终点' : `点击添加${item.label}，也可拖到画布`} draggable={editable && item.kind !== 'wire'} onDragStart={event => {event.dataTransfer.setData('application/x-powercomm-screen-element', item.kind);event.dataTransfer.effectAllowed = 'copy';}} onClick={() => {if (item.kind === 'wire') chooseTool(tool === 'wire' ? 'select' : 'wire');else {chooseTool('select');add(item.kind);}}}><SymbolThumbnail kind={item.kind} /><span>{item.label}</span></button>)}</div>
            {!paletteKinds.length && <p className="sc-panel-empty">没有匹配的图元</p>}
            <div className="sc-palette-resource"><label className={`sc-upload ${!editable ? 'sc-disabled' : ''}`}><Icon name="upload" size={16} /><span>添加图片资源</span><input aria-label="添加图片" type="file" accept="image/png,image/jpeg" disabled={!editable} onChange={resourceUpload} /></label><p>PNG / JPEG · 不超过 512 KiB</p></div>
            <div className="sc-shortcut-hint"><strong>绘制提示</strong><p>点击或拖入图元 · 拖动框选<br />Shift 多选 · 空格拖动平移<br />Ctrl+Z 撤销 · 方向键微调</p></div>
          </> : <div className="sc-object-list" aria-label="画面对象">{objects.map(e => <button type="button" className={`sc-object-item ${selection.includes(e.id) ? 'is-selected' : ''}`} aria-label={`${kindLabel(e.kind)} ${e.text || e.id}`} aria-pressed={selection.includes(e.id)} key={e.id} disabled={preview} onClick={event => selectObject(event, e)}><span className="sc-object-icon"><SymbolThumbnail element={e} /></span><span className="sc-object-detail"><strong>{e.text || kindLabel(e.kind)}</strong><span>{kindLabel(e.kind)} · 图层 {e.layer}</span>{e.binding && <span className="sc-object-binding"><Icon name="link" size={11} />{e.binding.pointId}</span>}</span>{e.groupId && <span className="sc-object-badge" title={e.groupId}><Icon name="group" size={12} /></span>}</button>)}{!objects.length && <p className="sc-panel-empty">{scene.elements.length ? '没有匹配的对象' : '画布中还没有图元'}</p>}<p className="sc-object-hint">按图层从上到下排列 · Shift 点击可多选</p></div>}
        </aside>
        <div className="sc-stage">
          <div className="sc-canvas-header"><div><span className="sc-canvas-document"><Icon name="layers" size={14} />{scene.name}</span><span>{scene.width} × {scene.height}</span></div><span>{preview ? '只读预览' : wireStart ? '点击确定连线终点 · Esc 取消' : tool === 'wire' ? '点击连线起点' : tool === 'pan' || spaceHeld ? '拖动平移画布' : '拖动框选 · Shift 多选'}</span></div>
          <div className={`sc-canvas ${tool === 'pan' || spaceHeld ? 'sc-tool-pan' : tool === 'wire' ? 'sc-tool-wire' : ''} ${drag.current?.type === 'pan' ? 'is-panning sc-panning' : ''}`} ref={host} data-tool={spaceHeld ? 'pan' : tool} tabIndex="0" aria-label="画布工作区" onPointerDown={event => {if (event.target === event.currentTarget) canvasPointer(event);}} onPointerMove={pointerMove} onPointerUp={pointerUp} onPointerCancel={cancelPointer} onLostPointerCapture={() => {if (drag.current) cancelPointer();}} onDragOver={event => {if (event.dataTransfer.types.includes('Files')) {event.preventDefault();event.dataTransfer.dropEffect = 'none';} else if (editable && event.dataTransfer.types.includes('application/x-powercomm-screen-element')) {event.preventDefault();event.dataTransfer.dropEffect = 'copy';}}} onDrop={canvasDrop}>
            <SceneSvg scene={scene} selection={preview ? [] : selection} showGrid={grid && !preview} showTerminals={!preview && (showTerminals || tool === 'wire')} zoom={zoom} onElementPointer={elementPointer} onCanvasPointer={canvasPointer} onResizePointer={editable ? resizePointer : undefined} onWirePointPointer={editable ? wirePointPointer : undefined} marquee={preview ? null : marquee} wirePreview={wireStart && wireCursor ? {start: wireStart, end: wireCursor} : null} />
          </div>
        </div>
        <aside className="sc-properties" aria-label="属性与绑定面板">
          <div className="sc-panel-tabs" role="tablist" aria-label="右侧面板"><button type="button" role="tab" aria-selected={propertyTab === 'properties'} className={propertyTab === 'properties' ? 'is-active' : ''} onClick={() => setPropertyTab('properties')}>属性</button><button type="button" role="tab" aria-selected={propertyTab === 'bindings'} className={propertyTab === 'bindings' ? 'is-active' : ''} onClick={() => setPropertyTab('bindings')}>绑定{selected?.binding && <span className="sc-binding-dot" />}</button></div>
          <div className="sc-property-content">
            {!selected ? propertyTab === 'bindings' ? <div className="sc-panel-empty"><Icon name="link" size={28} /><strong>选择一个图元</strong><p>将状态与数值关联到工程逻辑点。</p></div> : <>
              <div className="sc-property-title"><Icon name="settings" size={17} /><div><h2>画面属性</h2><p>{scene.screenId}</p></div></div>
              <section className="sc-property-section"><h3>基本信息</h3><label>画面名称<input aria-label="画面名称" maxLength="128" value={scene.name} disabled={!editable} onChange={e => change({...scene, name: e.target.value})} /></label><div className="sc-field-grid">{['width', 'height'].map(key => <label key={key}>{key === 'width' ? '画布宽' : '画布高'}<input type="number" value={scene[key]} min="100" max="10000" disabled={!editable} onChange={e => change({...scene, [key]: Number(e.target.value)})} /></label>)}</div></section>
              <section className="sc-property-section"><h3>画布外观</h3><label className="sc-color-field">背景颜色<div><input type="color" value={scene.background} disabled={!editable} onChange={e => change({...scene, background: e.target.value})} /><code>{scene.background}</code></div></label><label>网格间距<input type="number" value={scene.gridSize} min="1" max="100" disabled={!editable} onChange={e => change({...scene, gridSize: Number(e.target.value)})} /></label></section>
              <div className="sc-property-summary"><span><strong>{scene.elements.length}</strong> 个图元</span><span><strong>{bindingCount}</strong> 个逻辑点</span><span><strong>{scene.resources.length}</strong> 个资源</span></div>
              <div className="sc-selection-hint"><Icon name="select" size={22} /><p>选择图元编辑外观、位置与点位绑定。</p></div>
            </> : <>
              <div className="sc-property-title"><span className="sc-property-symbol"><SymbolThumbnail element={selected} /></span><div><h2>{selection.length > 1 ? `已选择 ${selection.length} 个图元` : kindLabel(selected.kind)}</h2><p className="sc-element-id" title={selected.id}>{selection.length > 1 ? '修改属性将应用到全部选中图元' : selected.id}</p></div></div>
              <div className="sc-component-actions"><button type="button" disabled={!editable} onClick={captureSelected}>保存为组件</button>{selectedHasSlots && <button type="button" disabled={!editable} onClick={openBatchBinding}>组件批量绑定</button>}</div>
              {selection.length > 1 && <p className="sc-layout-reference">对齐 / 等尺寸参照：{referenceName}</p>}
              {selected.bindingSlot && <p className="sc-field-hint">绑定槽：{selected.bindingSlot.label} · {selected.bindingSlot.key}</p>}
              {propertyTab === 'bindings' ? <section className="sc-property-section"><h3>逻辑点绑定</h3>{bindingControls(true)}</section> : <>
                <section className="sc-property-section"><h3>外观</h3><label>文字<input aria-label="图元文字" value={selected.text} disabled={!editable} maxLength="512" placeholder="图元显示文字" onChange={e => property('text', e.target.value)} /></label><div className="sc-field-grid"><label className="sc-color-field">线条<div><input aria-label="线条颜色" type="color" value={selected.stroke === 'none' ? '#000000' : selected.stroke} disabled={!editable} onChange={e => property('stroke', e.target.value)} /><code>{selected.stroke === 'none' ? '透明' : selected.stroke}</code></div></label><label className="sc-color-field">填充<div><input aria-label="填充颜色" type="color" value={selected.fill === 'none' ? '#ffffff' : selected.fill} disabled={!editable} onChange={e => property('fill', e.target.value)} /><code>{selected.fill === 'none' ? '透明' : selected.fill}</code></div></label></div><div className="sc-field-grid"><label>线宽<input type="number" min="0" max="20" value={selected.strokeWidth} disabled={!editable} onChange={e => property('strokeWidth', Number(e.target.value))} /></label><button type="button" className="sc-transparent-button" disabled={!editable} onClick={() => property('fill', 'none')}>透明填充</button></div></section>
                {['bar', 'gauge', ...monitoringRangeKinds].includes(selected.kind) && <section className="sc-property-section"><h3>显示量程</h3><div className="sc-field-grid">{['minimum', 'maximum'].map(key => <label key={key}>{key === 'minimum' ? '最小值' : '最大值'}<input aria-label={`量程${key === 'minimum' ? '最小值' : '最大值'}`} type="number" min="-1000000000000" max="1000000000000" value={selected.range?.[key] ?? ''} disabled={!editable} onChange={event => property('range', {...selected.range, [key]: Number(event.target.value)})} /></label>)}</div><p className="sc-field-hint">最小值须小于最大值；无有效数据时显示未知状态。</p></section>}
                {selection.length === 1 && selected.kind === 'flowLine' && <section className="sc-property-section"><h3>流向设置</h3><label>方向模式<select aria-label="流向模式" disabled={!editable} value={selected.flow.mode} onChange={event => property('flow', {...selected.flow, mode: event.target.value})}><option value="value">随绑定值正负</option><option value="forward">正向</option><option value="reverse">反向</option><option value="both">双向</option></select></label><label className="sc-monitoring-toggle"><input type="checkbox" aria-label="流向动画" checked={selected.flow.animated} disabled={!editable} onChange={event => property('flow', {...selected.flow, animated: event.target.checked})} />显示流向动画</label><p className="sc-field-hint">绑定值为零时停止；陈旧、坏质量或未取得当前值时显示未知。</p></section>}
                {selection.length === 1 && monitoringZoneKinds.includes(selected.kind) && <section className="sc-property-section"><h3>警戒区间</h3><label className="sc-monitoring-toggle"><input type="checkbox" aria-label="启用警戒区间" checked={!!selected.zones} disabled={!editable} onChange={event => property('zones', event.target.checked ? {warning: selected.range.minimum + (selected.range.maximum - selected.range.minimum) * .7, danger: selected.range.minimum + (selected.range.maximum - selected.range.minimum) * .9} : null)} />显示警戒区间</label>{selected.zones && <div className="sc-field-grid">{['warning', 'danger'].map(key => <label key={key}>{key === 'warning' ? '警戒值' : '危险值'}<input type="number" aria-label={key === 'warning' ? '警戒值' : '危险值'} value={selected.zones[key]} min={selected.range.minimum} max={selected.range.maximum} disabled={!editable} onChange={event => property('zones', {...selected.zones, [key]: Number(event.target.value)})} /></label>)}</div>}<p className="sc-field-hint">警戒值 &lt; 危险值，且均须位于量程内；用于画面显示。</p></section>}
                {selection.length === 1 && selected.kind === 'arc' && <section className="sc-property-section"><h3>圆弧角度</h3><div className="sc-field-grid"><label>起始角度<input type="number" aria-label="圆弧起始角度" min="0" max="360" value={selected.arc.startAngle} disabled={!editable} onChange={event => property('arc', {...selected.arc, startAngle: Number(event.target.value)})} /></label><label>扫过角度<input type="number" aria-label="圆弧扫过角度" min="-360" max="360" value={selected.arc.spanAngle} disabled={!editable} onChange={event => property('arc', {...selected.arc, spanAngle: Number(event.target.value)})} /></label></div><p className="sc-field-hint">正值顺时针，负值逆时针；不能为 0°。</p></section>}
                {selection.length === 1 && selected.kind === 'roundRectangle' && <section className="sc-property-section"><h3>圆角比例</h3><label>短边百分比<input type="number" aria-label="圆角百分比" min="0" max="50" value={selected.cornerRadius} disabled={!editable} onChange={event => property('cornerRadius', Number(event.target.value))} /></label><p className="sc-field-hint">0～50%，随图元尺寸同步缩放。</p></section>}
                {selection.length === 1 && selected.kind === 'polygon' && <section className="sc-property-section"><h3>多边形顶点 <small>{selected.points.length} / 64</small></h3><div className="sc-polygon-points">{selected.points.map((point, index) => <div className="sc-polygon-point" key={index}><span>{index + 1}</span>{['x', 'y'].map(key => <label key={key}>{key.toUpperCase()}<input type="number" aria-label={`顶点 ${index + 1} ${key.toUpperCase()}`} min="0" max={key === 'x' ? selected.width : selected.height} value={point[key]} disabled={!editable} onChange={event => property('points', selected.points.map((item, position) => position === index ? {...item, [key]: Number(event.target.value)} : item))} /></label>)}<ToolButton icon="close" label={`删除顶点 ${index + 1}`} disabled={!editable || selected.points.length <= 3} onClick={() => property('points', selected.points.filter((_, position) => position !== index))} /></div>)}</div><button type="button" disabled={!editable || selected.points.length >= 64} onClick={() => {const a = selected.points.at(-1), b = selected.points[0];property('points', [...selected.points, {x: (a.x + b.x) / 2, y: (a.y + b.y) / 2}]);}}>添加顶点</button><p className="sc-field-hint">3～64 个相对坐标顶点，位于图元尺寸内；调整宽高会按比例缩放。</p></section>}
                {selection.length === 1 && selectedMonitoring?.category === 'tags' && <p className="sc-field-hint">挂牌为状态显示图元，可编辑文字与状态映射；绑定无效时显示未知。</p>}
                {selected.kind === 'trend' && <p className="sc-field-hint">显示本次连接最近 64 次有效更新；断线、陈旧或坏质量后清空。</p>}
                <section className="sc-property-section"><h3>位置与尺寸</h3><div className="sc-field-grid">{['x', 'y', 'width', 'height', 'rotation', 'layer'].map(key => <label key={key}>{{x: 'X', y: 'Y', width: '宽度', height: '高度', rotation: '旋转角度', layer: '图层'}[key]}<input type="number" value={selected[key]} min={key === 'width' || key === 'height' ? 1 : undefined} max={key === 'width' || key === 'height' ? 10000 : undefined} disabled={!editable || (['width', 'height'].includes(key) && selected.rotation % 360 !== 0)} onChange={e => property(key, Number(e.target.value))} /></label>)}</div>{selected.rotation % 360 !== 0 && <p className="sc-field-hint">旋转图元可移动；将旋转角度设为 0 后拖动尺寸控制点。</p>}{selected.kind === 'wire' && <p className="sc-field-hint">拖动连线端点调整走向，保持正交连接。</p>}</section>
                {selectedIsometric && <section className="sc-property-section"><h3>立体设备</h3><p className="sc-field-hint">固定等轴视角 · SVG 矢量绘制。填充调整主体材质，线条调整描边；数据质量与状态沿用逻辑点绑定。</p></section>}
                {(selectedSymbol || selectedMonitoringTerminals.length > 0) && <section className="sc-property-section"><h3>连接端子</h3><div className="sc-terminal-list">{(selectedSymbol ? selectedSymbol.terminals.filter(term => !term.center) : selectedMonitoringTerminals).map(term => <span key={term.number}>T{term.number}</span>)}</div><p className="sc-field-hint">开启吸附后，绘制连线和拖动端点会优先对准端子。</p></section>}
                <section className="sc-property-section"><h3>关联</h3>{bindingControls()}<label>跳转画面<select disabled={!editable} value={selected.linkScreenId || ''} onChange={e => {if (e.target.value) property('linkScreenId', e.target.value);else {const next = clone(scene);for (const item of next.elements) if (selection.includes(item.id)) delete item.linkScreenId;change(next);}}}><option value="">无跳转</option>{page?.screens.filter(s => s.screenId !== scene.screenId).map(s => <option key={s.screenId} value={s.screenId}>{s.name}</option>)}</select></label></section>
              </>}
            </>}
          </div>
        </aside>
      </div>
      <footer className="sc-statusbar"><div><span className="sc-status-indicator" />{preview ? '只读预览' : editable ? '编辑就绪' : conflict ? '等待核验' : '只读'}<span className="sc-status-divider" />{scene.elements.length} 个图元<span>{bindingCount} 个绑定点</span>{selection.length > 0 && <span className="sc-status-selection">已选 {selection.length} 个{selectedBounds ? ` · ${Math.round(selectedBounds.width)} × ${Math.round(selectedBounds.height)}` : ''}</span>}</div><div>{pointerPosition && <span className="sc-cursor-position">X {pointerPosition.x} · Y {pointerPosition.y}</span>}<span>{Math.round(zoom * 100)}%</span><span className="sc-status-divider" /><span>Ctrl+滚轮缩放 · 0 适应 · Ctrl+S 保存</span></div></footer>
    </>}
    {componentDraft && <SaveComponentDialog template={componentDraft} error={componentError} onClose={() => setComponentDraft(null)} onSave={storeComponent} />}
    {batchDraft && <BatchBindingDialog slots={batchDraft.slots} choices={points} loaded={pointsLoaded && !busy} more={!!pointCursor} onLoad={more => {if (!busy) void loadPoints(more);}} error={componentError || (failure ? message : '')} onClose={() => setBatchDraft(null)} onApply={applyBatchBindings} />}
    {clipboardOpen && <EditorDialog title="粘贴画面选区" description="将复制的画面选区 JSON 粘贴到这里，校验后插入画布。" action="校验并粘贴" onClose={() => setClipboardOpen(false)} onSubmit={() => {try {pasteText(clipboardText);} catch (reason) {setComponentError(reason.message);}}}>
      <textarea className="sc-clipboard-text" aria-label="画面选区 JSON" maxLength={2097152} value={clipboardText} onChange={event => setClipboardText(event.target.value)} />{componentError && <p className="sc-error" role="alert">{componentError}</p>}
    </EditorDialog>}
    {newOpen && <div className="sc-dialog-backdrop" onPointerDown={event => {if (event.target === event.currentTarget) closeDialog();}}><form ref={dialog} className="sc-new" role="dialog" aria-modal="true" aria-labelledby={`${dialogId}-title`} onSubmit={makeScene} onKeyDown={dialogKeyDown}>
      <div className="sc-dialog-heading"><div><h2 id={`${dialogId}-title`}>新建画面</h2><p>选择起点，创建工程画面草稿。</p></div><ToolButton icon="close" label="关闭新建画面" onClick={closeDialog} /></div>
      <div className="sc-new-fields"><label>画面 ID<input required maxLength="64" value={newId} onChange={e => setNewId(e.target.value)} /><span>英文字母、数字、点、下划线、冒号或连字符</span></label><label>名称<input required maxLength="128" value={newName} onChange={e => setNewName(e.target.value)} /></label></div>
      <fieldset className="sc-template-field"><legend>选择模板</legend><div className="sc-template-grid">{templates.map(item => <button type="button" className={`sc-template-card ${template === item.id ? 'is-selected' : ''}`} aria-pressed={template === item.id} key={item.id} onClick={() => {setTemplate(item.id);setNewName(item.id === 'electrical' ? '10 kV 主接线图' : item.id === 'monitor' ? '设备监控概览' : item.id === 'substation' ? '变电站设备总览' : '新建画面');}}><div className={`sc-template-preview sc-template-${item.id}`}>{item.id === 'blank' ? <div className="sc-template-blank"><Icon name="plus" size={26} /></div> : <SceneSvg scene={item.scene} zoom={.14} />}</div><strong>{item.label}</strong><span>{item.detail}</span><span className="sc-template-check">{template === item.id ? '已选择' : '选择模板'}</span></button>)}</div></fieldset>
      {failure && <p className="sc-error" role="alert">{message}</p>}
      <div className="sc-dialog-footer"><span>创建后可自由调整；保存草稿不会改变运行画面。</span><button type="button" onClick={closeDialog}>取消</button><button className="sc-primary" type="submit"><Icon name="plus" size={16} />创建</button></div>
    </form></div>}
  </section>;
}
