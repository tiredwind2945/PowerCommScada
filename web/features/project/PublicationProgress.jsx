import React from 'react';
import './publication-progress.css';
const steps = [['saving','保存配置'],['checking','检查配置'],['generating','生成配置'],['preparing','准备发布'],['publishing','下发与应用'],['confirming','确认就绪']];
export function PublicationVersions({versions, className = 'pc-publication-versions'}) {
  return <dl className={className} aria-label="工程配置版本">
    <div><dt>草稿</dt><dd>{versions.draft}</dd></div>
    <div><dt>中心已发布</dt><dd>{versions.published}</dd></div>
    <div><dt>节点实际生效</dt><dd>{versions.applied}</dd></div>
  </dl>;
}

export function PublicationProgress({progress, versions, onContinue}) {
  if (!progress) return null;
  const stage = ['submitting','review'].includes(progress.phase) ? 'publishing' : progress.phase;
  const index = steps.findIndex(([id]) => id === stage);
  const attention = ['error','waiting','unknown','restore_error','pending','review_error'].includes(stage);
  return <section className="pc-publication-progress" aria-label="本次发布进度" aria-busy={!attention && stage !== 'completed'}>
    <h2>{stage === 'completed' ? '发布完成，正在进入实时数据' : attention ? '发布需要处理' : '正在检查并发布'}</h2>
    <ol>{steps.map(([id,label],position) => <li key={id} data-state={stage === 'completed' || index > position ? 'done' : index === position ? 'current' : 'pending'} aria-current={index === position ? 'step' : undefined}>{label}</li>)}</ol>
    <p role={stage === 'error' ? 'alert' : 'status'} aria-live="polite">{progress.message || '正在查询本次发布进度…'}</p>
    {versions && <PublicationVersions versions={versions}/>}
    {attention && progress.canContinue !== false && onContinue && <button className="eg-button" type="button" onClick={onContinue}>{stage === 'unknown' ? '核查节点状态' : stage === 'pending' ? '继续发布' : '继续核验本次发布'}</button>}
  </section>;
}
