import React, { useEffect, useRef, useState } from 'react';
import { ArrowLeft, ArrowRight, CheckCircle, FileImage, ImageSquare, Info, Plus, Trash } from '@phosphor-icons/react';
import './DiagramPage.css';
import { points as examplePoints } from './OtherPages.jsx';

const initialDevices = () => [
  { id: 1, name: '1号主变', number: 'T-01', type: '主变压器', points: [{ purpose: '电压', point: '1# A 相电压' }], confirmed: false },
  { id: 2, name: '1号进线', number: 'QF-01', type: '进线开关', points: [{ purpose: '开关状态', point: '2# 开关位置' }], confirmed: false },
  { id: 3, name: '2号进线', number: 'QF-02', type: '进线开关', points: [{ purpose: '开关状态', point: '' }], confirmed: false },
];
const pointOptions = examplePoints.map(point => point.name);
const isPointValid = point => pointOptions.includes(point);
let savedDraft = null;
let publishedDraft = null;
export const getDiagramDraft = () => savedDraft;
export const getPublishedDiagram = () => publishedDraft;

const navigate = (page, view) => window.dispatchEvent(new CustomEvent('prototype-navigate', { detail: { page, view, diagramSaved: true } }));

export default function DiagramPage() {
  const fileRef = useRef(null);
  const [step, setStep] = useState(0);
  const [image, setImage] = useState(null);
  const [fileName, setFileName] = useState('');
  const [devices, setDevices] = useState(initialDevices);
  const [topologyConfirmed, setTopologyConfirmed] = useState(false);
  const [, setSaved] = useState(false);
  const [triedPreview, setTriedPreview] = useState(false);

  useEffect(() => {
    const publish = () => {
      if (savedDraft && savedDraft.topologyConfirmed && savedDraft.devices.length && savedDraft.devices.every(d => d.confirmed && d.name.trim() && d.number.trim() && d.points.length && d.points.every(p => isPointValid(p.point)))) {
        publishedDraft = structuredClone(savedDraft);
        window.dispatchEvent(new Event('central-diagram-draft-updated'));
      }
    };
    const reset = () => {
      savedDraft = null; publishedDraft = null; setStep(0); setImage(null); setFileName('');
      setDevices(initialDevices()); setTopologyConfirmed(false); setSaved(false); setTriedPreview(false);
      if (fileRef.current) fileRef.current.value = '';
      window.dispatchEvent(new Event('central-diagram-draft-updated'));
    };
    window.addEventListener('prototype-publish', publish);
    window.addEventListener('prototype-reset', reset);
    return () => { window.removeEventListener('prototype-publish', publish); window.removeEventListener('prototype-reset', reset); };
  }, []);

  const setField = (id, field, value) => {
    setSaved(false);
    setDevices(items => items.map(item => item.id === id ? { ...item, [field]: value, confirmed: field === 'confirmed' ? value : false } : item));
  };
  const updatePoint = (id, index, field, value) => {
    setSaved(false);
    setDevices(items => items.map(item => item.id === id ? { ...item, confirmed: false, points: item.points.map((point, i) => i === index ? { ...point, [field]: value } : point) } : item));
  };
  const changePoints = (id, fn) => {
    setSaved(false);
    setDevices(items => items.map(item => item.id === id ? { ...item, confirmed: false, points: fn(item.points) } : item));
  };
  const loadFile = event => {
    const file = event.target.files?.[0];
    if (!file) return;
    const reader = new FileReader();
    reader.onload = () => { setImage(reader.result); setFileName(file.name); setSaved(false); setTopologyConfirmed(false); setDevices(items => items.map(item => ({ ...item, confirmed: false }))); };
    reader.readAsDataURL(file);
  };
  const startDemo = () => { setFileName('示例数据（未上传图片）'); setImage(null); setSaved(false); setTopologyConfirmed(false); setDevices(items => items.map(item => ({ ...item, confirmed: false }))); setStep(1); };
  const addDevice = () => { setDevices(items => [...items, { id: Date.now(), name: '', number: '', type: '其他装置', points: [{ purpose: '电压', point: '' }], confirmed: false }]); setSaved(false); setTopologyConfirmed(false); };
  const removeDevice = id => { setDevices(items => items.filter(item => item.id !== id)); setSaved(false); setTopologyConfirmed(false); };
  const confirmed = devices.filter(item => item.confirmed).length;
  const missingNames = devices.filter(item => !item.name.trim() || !item.number.trim()).length;
  const saveDraft = () => {
    const draft = { devices, topologyConfirmed, savedAt: Date.now() };
    savedDraft = structuredClone(draft);
    window.dispatchEvent(new Event('central-diagram-draft-updated'));
    setSaved(true);
  };
  useEffect(() => {
    const saveFromHeader = () => saveDraft();
    window.addEventListener('prototype-save-diagram', saveFromHeader);
    return () => window.removeEventListener('prototype-save-diagram', saveFromHeader);
  }, [devices, topologyConfirmed]);
  const preview = () => { setTriedPreview(true); setStep(3); };

  return <section className="diagram-page">
    <div className="diagram-heading"><div><h1>接线图配置</h1><p>从现场图片开始，逐步核对装置并关联采集点。</p></div></div>
    <div className="diagram-steps" aria-label="接线图配置步骤">
      {['导入图片', '核对装置', '关联采集点', '预览与检查'].map((label, index) => <button key={label} className={`diagram-step ${step === index ? 'active' : ''} ${step > index ? 'done' : ''}`} onClick={() => (index <= step || (index === 3 && triedPreview)) && setStep(index)} disabled={index > step && !(index === 3 && triedPreview)}><span>{step > index ? <CheckCircle size={19} weight="fill" /> : index + 1}</span>{label}</button>)}
    </div>
    {step === 0 && <div className="diagram-card diagram-import-card">
      <div className="diagram-card-header"><div><h2>导入接线图图片</h2><p>上传现场照片或已有接线图，作为配置时的参考。</p></div></div>
      <div className="diagram-import-body"><input ref={fileRef} type="file" accept="image/*" hidden onChange={loadFile} /><button className="diagram-upload" onClick={() => fileRef.current?.click()}>{image ? <img src={image} alt="已上传的参考图片" /> : <ImageSquare size={32} weight="light" />}<strong>{fileName || '选择图片'}</strong><span>{fileName ? '点击更换图片' : '支持常见图片格式，图片仅在本地预览'}</span></button><div className="diagram-notice"><Info size={18} /><div><strong>请人工核对识别结果</strong><p>此原型使用示例装置演示流程，不会实际识别图片。装置数量、编号和真实电气拓扑均需人工确认。</p></div></div></div>
      <div className="diagram-card-footer"><button className="diagram-link" onClick={startDemo}>先使用示例数据体验</button><button className="diagram-button primary" disabled={!fileName} onClick={() => setStep(1)}>下一步：核对装置 <ArrowRight size={15} /></button></div>
    </div>}
    {step === 1 && <div className="diagram-card">
      <div className="diagram-card-header"><div><h2>核对装置</h2><p>对照图片检查装置数量，填写名称与编号；示例不代表识别结果。</p></div><span className="diagram-count">共 {devices.length} 个装置</span></div>
      <div className="diagram-review-layout"><aside className="diagram-reference"><div className="diagram-reference-title"><FileImage size={17} /> 参考图片 <button className="diagram-link" onClick={() => setStep(0)}>更换</button></div>{image ? <img src={image} alt="待核对的参考图片" /> : <div className="diagram-reference-empty"><ImageSquare size={28} />未上传图片<br />当前使用示例装置</div>}<span>{fileName}</span></aside>
      <div className="diagram-review-content"><div className="diagram-table-wrap"><table className="diagram-table"><thead><tr><th>序号</th><th>装置名称</th><th>装置编号</th><th>装置类型</th><th>操作</th></tr></thead><tbody>{devices.map((device, index) => <tr key={device.id}><td>{String(index + 1).padStart(2, '0')}</td><td><input aria-label={`装置 ${index + 1} 名称`} value={device.name} onChange={e => setField(device.id, 'name', e.target.value)} placeholder="填写装置名称" /></td><td><input aria-label={`装置 ${index + 1} 编号`} value={device.number} onChange={e => setField(device.id, 'number', e.target.value)} placeholder="填写编号" /></td><td><select aria-label={`装置 ${index + 1} 类型`} value={device.type} onChange={e => setField(device.id, 'type', e.target.value)}><option>主变压器</option><option>进线开关</option><option>母线</option><option>其他装置</option></select></td><td><button className="diagram-icon-button" aria-label={`删除 ${device.name || '装置'}`} onClick={() => removeDevice(device.id)}><Trash size={17} /></button></td></tr>)}{!devices.length && <tr><td colSpan="5" className="diagram-empty">暂无装置，请添加装置。</td></tr>}</tbody></table></div><button className="diagram-add" onClick={addDevice}><Plus size={17} /> 添加装置</button></div></div>
      <label className="diagram-check"><input type="checkbox" checked={topologyConfirmed} onChange={e => { setTopologyConfirmed(e.target.checked); setSaved(false); }} /> {image ? '我已依据现场资料核对装置与电气拓扑；此原型不生成实际拓扑。' : '我已核对示例装置及关联；此处仅为演示，不代表现场拓扑。'}</label>
      <div className="diagram-card-footer"><button className="diagram-button" onClick={() => setStep(0)}><ArrowLeft size={15} /> 上一步</button><button className="diagram-button primary" disabled={!devices.length} onClick={() => setStep(2)}>下一步：关联采集点 <ArrowRight size={15} /></button></div>
    </div>}
    {step === 2 && <div className="diagram-card"><div className="diagram-card-header"><div><h2>关联采集点</h2><p>按用途选择采集点，一个装置可以关联多个点位。</p></div><span className="diagram-count">已确认 {confirmed} / {devices.length}</span></div>
      <div className="diagram-info"><Info size={16} /> 以下为演示建议，请逐项核对；采集点选项为示例数据。</div><datalist id="diagram-point-options">{pointOptions.map(point => <option key={point} value={point} />)}</datalist>
      <div className="diagram-bind-list">{devices.map((device, index) => <div className="diagram-bind-card" key={device.id}><div className="diagram-bind-head"><div><strong>{device.name || '未命名装置'}</strong><span>{device.number || '未填写编号'} · {device.type}</span></div><span className={`diagram-status ${device.confirmed ? 'confirmed' : ''}`}>{device.confirmed ? '已确认' : '待确认'}</span></div>{device.points.map((point, pointIndex) => <div className="diagram-point-row" key={pointIndex}><label>用途<select aria-label={`${device.name || `装置 ${index + 1}`} 点位 ${pointIndex + 1} 用途`} value={point.purpose} onChange={e => updatePoint(device.id, pointIndex, 'purpose', e.target.value)}><option>电压</option><option>电流</option><option>有功功率</option><option>开关状态</option><option>其他</option></select></label><label className="diagram-point-input">采集点<input list="diagram-point-options" aria-label={`${device.name || `装置 ${index + 1}`} 点位 ${pointIndex + 1} 采集点`} value={point.point} onChange={e => updatePoint(device.id, pointIndex, 'point', e.target.value)} placeholder="搜索或选择采集点" aria-invalid={!!point.point && !isPointValid(point.point)} />{point.point && !isPointValid(point.point) && <small className="diagram-invalid">请从列表选择已有采集点</small>}</label><button className="diagram-icon-button" aria-label={`移除${device.name}的点位 ${pointIndex + 1}`} onClick={() => changePoints(device.id, points => points.filter((_, i) => i !== pointIndex))}><Trash size={17} /></button></div>)}<div className="diagram-bind-actions"><button className="diagram-link" onClick={() => changePoints(device.id, points => [...points, { purpose: '电压', point: '' }])}><Plus size={15} /> 添加点位</button><button className="diagram-button" disabled={!device.name.trim() || !device.number.trim() || !device.points.length || device.points.some(p => !isPointValid(p.point))} onClick={() => setField(device.id, 'confirmed', !device.confirmed)}>{device.confirmed ? '取消确认' : '确认关联'}</button></div></div>)}</div>
      <div className="diagram-card-footer"><button className="diagram-button" onClick={() => setStep(1)}><ArrowLeft size={15} /> 上一步</button><button className="diagram-button primary" onClick={preview}>下一步：预览与检查 <ArrowRight size={15} /></button></div></div>}
    {step === 3 && <div className="diagram-card"><div className="diagram-card-header"><div><h2>预览与检查</h2><p>以下为配置清单预览，不代表真实电气接线图或现场状态。</p></div></div><div className="diagram-preview"><div className="diagram-preview-summary"><strong>检查结果</strong><span>{missingNames ? `${missingNames} 个装置名称或编号未填写` : '装置名称与编号已填写'}</span><span>{devices.length - confirmed ? `${devices.length - confirmed} 个装置关联待确认` : '采集点关联已确认'}</span><span>{topologyConfirmed ? '已勾选现场拓扑核对' : '现场拓扑待核对'}</span></div><div className="diagram-preview-grid">{devices.map(device => <div className="diagram-preview-device" key={device.id}><strong>{device.name || '未命名装置'}</strong><span>{device.number || '未填写编号'} · {device.type}</span>{device.points.filter(p => p.point).length ? device.points.filter(p => p.point).map((p, i) => <small key={i}>{p.purpose}：{p.point}</small>) : <small>尚未关联采集点</small>}</div>)}</div><div className="diagram-reminder"><Info size={17} /><span>保存的是本次原型会话中的演示草稿，刷新后重置；不会连接现场设备。正式运行需要完成现场检查。</span></div></div><div className="diagram-card-footer"><button className="diagram-button" onClick={() => setStep(2)}><ArrowLeft size={15} /> 返回关联</button><div className="diagram-final-actions"><button className="diagram-button" onClick={() => { saveDraft(); navigate('接线图', 'draft'); }}>保存并查看运行页示例</button><button className="diagram-button primary" onClick={() => { saveDraft(); navigate('检查与发布'); }}>保存并前往检查与发布</button></div></div></div>}
  </section>;
}
