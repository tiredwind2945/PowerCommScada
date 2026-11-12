import React, { useEffect, useState } from 'react';
import { getDiagramDraft, getPublishedDiagram } from './DiagramPage.jsx';
import { ArrowsOut, Info, PencilSimple } from '@phosphor-icons/react';
import './RuntimeDiagram.css';

const examples = {
  A01: { voltage: '35.12', current: '177.01', power: '177.01' },
  A02: { voltage: '35.08', current: '165.24', power: '165.24' },
  A03: { voltage: '35.16', current: '171.30', power: '171.30' },
  B01: { voltage: '35.10', current: '168.54', power: '168.54' },
};

export default function RuntimeDiagram({ onConfigure, scenario = 'example' }) {
  const [view, setView] = useState('all');
  const [device, setDevice] = useState('A01');
  const [expanded, setExpanded] = useState(false);
  const [draft, setDraft] = useState(getDiagramDraft);
  const [published, setPublished] = useState(getPublishedDiagram);
  const [draftDevice, setDraftDevice] = useState(0);
  useEffect(() => { const sync = () => { setDraft(getDiagramDraft()); setPublished(getPublishedDiagram()); }; window.addEventListener('central-diagram-draft-updated', sync); return () => window.removeEventListener('central-diagram-draft-updated', sync); }, []);
  useEffect(() => { const navigate = e => { if (e.detail?.page !== '接线图') return; if (e.detail?.view === 'draft') setView('draft'); if (e.detail?.view === 'published') setView(getPublishedDiagram() ? 'published' : 'all'); }; const reset = () => {setView('all'); setDraftDevice(0);}; window.addEventListener('prototype-navigate', navigate); window.addEventListener('prototype-reset', reset); return () => {window.removeEventListener('prototype-navigate', navigate); window.removeEventListener('prototype-reset', reset);}; }, []);
  const selectedConfig = view === 'draft' ? draft : view === 'published' ? published : null;
  const selectedDevice = selectedConfig?.devices[Math.min(draftDevice, selectedConfig.devices.length - 1)];
  const openPage = (page, point, targetDevice) => window.dispatchEvent(new CustomEvent('prototype-navigate', { detail: { page, point, device: targetDevice } }));
  const values = examples[device];

  if (scenario === 'empty' && !selectedConfig) return <section className="rd-page"><h1>接线图</h1><div className="rd-empty"><h2>暂无可查看的画面</h2><p>可先配置接线图并核对关联；原型只展示演示清单，不生成真实接线图。</p><div><button className="rd-button" onClick={onConfigure}>前往接线图配置</button>{published && <button className="rd-button" onClick={() => setView('published')}>查看模拟已发布配置</button>}{draft && <button className="rd-button" onClick={() => setView('draft')}>查看草稿预览</button>}</div></div></section>;
  return <section className="rd-page">
    <h1>接线图</h1>
    <div className="rd-notice"><Info size={18} /><span>演示画面与示例值，仅用于评审；未连接现场，不能用于运行判断。</span></div>
    <header className="rd-card-head">
        <div className="rd-title"><h2>{selectedConfig ? '装置配置' : '集电线路'}</h2><span>{view === 'draft' ? '草稿预览' : view === 'published' ? '模拟已发布配置' : '已发布画面示例'}</span></div>
        <div className="rd-actions">
          <label className="rd-select-label">画面 <select value={view} onChange={e => setView(e.target.value)}>{scenario === 'example' && <><option value="all">集电线路总览</option><option value="a">A 集电线路</option><option value="b">B 集电线路</option></>}{draft && <option value="draft">我的草稿预览</option>}{published && <option value="published">模拟已发布配置</option>}</select></label>
          <button className="rd-button" aria-pressed={expanded} onClick={() => setExpanded(!expanded)}><ArrowsOut size={16} />{expanded ? '恢复大小' : '放大画面'}</button>
          <button className="rd-button" onClick={onConfigure}><PencilSimple size={16} />接线图配置</button>
        </div>
    </header>
    {selectedConfig ? <div className="rd-card rd-config-preview"><div className="rd-preview-note"><strong>{view === 'draft' ? '草稿预览 · 尚未发布' : '模拟已发布配置'}</strong><span>仅展示配置清单，不是生成的接线图，也不连接现场。</span></div><div className="rd-preview-layout"><div><div className="rd-device-picker"><span>查看装置</span>{selectedConfig.devices.map((item, i) => <button key={item.id} className={draftDevice === i ? 'selected' : ''} onClick={() => setDraftDevice(i)}>{item.name || '未命名装置'}</button>)}</div><div className="rd-preview-placeholder">接线图画面需依据现场资料配置并核对，此处仅预览关联关系。</div></div><aside className="rd-details"><div className="rd-details-heading"><div><span>装置详情</span><h3>{selectedDevice?.name || '未命名装置'}</h3></div><span className="rd-example-tag">{selectedDevice?.confirmed ? '已确认' : '待确认'}</span></div><p>{selectedDevice?.number || '未填写编号'} · {selectedDevice?.type}</p>{selectedDevice?.points.filter(p => p.point).map((point, index) => <div className="rd-config-point" key={index}><strong>{point.purpose}</strong><span>{point.point}</span><div><button onClick={() => openPage('实时点位', point.point, selectedDevice.name)}>查看点位</button><button onClick={() => openPage('历史数据', point.point, selectedDevice.name)}>查看历史</button></div></div>)}<p>数据值将在正式系统发布并收到数据后显示。</p></aside></div></div> : <div className="rd-card">
      <div className={`rd-workspace ${expanded ? 'rd-expanded' : ''}`}>
        <div className="rd-picture-column">
          <div className={`rd-picture rd-picture-${view}`} role="img" aria-label="隔离测试中的集电线路接线图截图，画面内容为模拟数据">
            <img src="/runtime-diagram-example.png" alt="" />
          </div>
          <div className="rd-image-note">隔离测试画面截图 · 画面为静态示例，选择装置可查看右侧示例详情</div>
          <div className="rd-device-picker"><span>查看装置</span>{Object.keys(examples).map(id => <button key={id} className={device === id ? 'selected' : ''} onClick={() => setDevice(id)} aria-pressed={device === id}>{id}</button>)}</div>
        </div>
        <aside className="rd-details" aria-live="polite">
          <div className="rd-details-heading"><div><span>装置详情</span><h3>{device}</h3></div><span className="rd-example-tag">示例值</span></div>
          <p>{device.startsWith('A') ? 'A' : 'B'} 集电线路 · 测控装置</p>
          <div className="rd-point"><span>电压</span><strong>{values.voltage} <small>kV</small></strong></div>
          <div className="rd-point"><span>电流</span><strong>{values.current} <small>A</small></strong></div>
          <div className="rd-point"><span>有功功率</span><strong>{values.power} <small>kW</small></strong></div>
          <div className="rd-detail-note">数据质量与接收时间未核验</div><div className="rd-context-actions"><button onClick={() => openPage('实时点位', undefined, device)}>查看实时点位</button><button onClick={() => openPage('历史数据', undefined, device)}>查看历史数据</button></div>
        </aside>
      </div>
    </div>}
  </section>;
}
