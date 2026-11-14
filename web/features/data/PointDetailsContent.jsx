import React, {useId, useState} from 'react';
import {PointDiagnostics} from '../diagnostics/PointDiagnostics.jsx';
import {Icon} from '../screens/ScreenUI.jsx';
import './point-details.css';

export function PointDetailsContent({point, projectId, revisionId, context, onClose, children, initialTab = 'data'}) {
  const id = useId();
  const canDiagnose = context.canDiagnose === true && !!revisionId && point.sourceStatus !== 'archived';
  const [tab, setTab] = useState(initialTab);
  const current = canDiagnose && tab === 'diagnostics' ? 'diagnostics' : 'data';
  return <section className="pc-data-details" aria-label="点位详情">
    <header><h3>{point.name || point.pointId} · 点位详情</h3><button className="pc-control pc-control--compact" type="button" aria-label="关闭点位详情" onClick={onClose}><Icon name="close" size={16}/></button></header>
    {canDiagnose && <div className="pc-point-detail-tabs pc-tabs" role="tablist" aria-label="点位详情视图">
      {[['data', '点位信息'], ['diagnostics', '诊断']].map(([value, label]) => <button className="pc-tab" type="button" key={value} id={`${id}-${value}`} role="tab" aria-selected={current === value} aria-controls={`${id}-content`} onClick={() => setTab(value)}>{label}</button>)}
    </div>}
    <div id={`${id}-content`} role={canDiagnose ? 'tabpanel' : undefined} aria-labelledby={canDiagnose ? `${id}-${current}` : undefined}>
      {current === 'diagnostics' ? <PointDiagnostics context={{...context, projectId, pointId: point.pointId, activeRevisionId: revisionId}}/> : children}
    </div>
  </section>;
}
