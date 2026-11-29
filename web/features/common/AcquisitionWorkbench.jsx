import React from 'react';

// Host adapters own DTOs, revision/CAS checks and mutations. This workbench only
// composes the common acquisition navigation and editing surface.
export function AcquisitionWorkbench({title = '采集配置', description, actions, status, navigation, views = [], activeView, onViewChange, contextSummary, editResult, children, className = '', headingClassName = ''}) {
  return <section className={`pc-acquisition-workbench ${className}`}>
    <header className={`pc-acquisition-heading ${headingClassName} pc-module-header`}><div><h2>{title}</h2>{description && <p>{description}</p>}</div>{actions}
      {(navigation || views.length > 0) && <nav className="pc-acquisition-navigation" aria-label="采集配置视图">{views.map(view => <button key={view.id} type="button" aria-pressed={activeView === view.id} disabled={view.disabled} onClick={() => onViewChange?.(view.id)}>{view.label}</button>)}{navigation}</nav>}
    </header>
    <div className="pc-module-body pc-module-body--inset">
    {contextSummary && <p className="pc-acquisition-context">{contextSummary}</p>}
    {editResult && <p className="pc-acquisition-result" role="status" data-configuration-stage={editResult.stage}>{editResult.message}{editResult.revision && <span> · 草稿版本 {editResult.revision}</span>}</p>}
    {status && <div className="pc-acquisition-status" role="status">{status}</div>}
    <div className="pc-acquisition-content">{children}</div>
    </div>
  </section>;
}
