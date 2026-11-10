import React, {useEffect, useState} from 'react';
import {createPublishedPageClient} from '../project/published-client.mjs';
import {pointForwardingMappings} from './point-forwarding.mjs';

export function PointForwarding({projectId, revisionId, point, published, onSessionExpired}) {
  const config = published?.projectId === projectId && published?.revisionId === revisionId ? published : null;
  const hasRanges = !!config?.configuration.iec104Ranges.some(range => point.sources.some(source => source.channelId === range.sourceChannelId));
  const [inputState, setInputState] = useState(null);
  useEffect(() => {
    if (!config || !hasRanges) return;
    const controller = new AbortController(); let active = true;
    setInputState(null);
    createPublishedPageClient({projectId, revisionId}).read({text:point.pointId, limit:100, expectedRevisionRowVersion:config.revisionRowVersion}, controller.signal)
      .then(page => {if (active) {const match = page.points.find(item => item.id === point.pointId);setInputState(match ? {pointId:point.pointId, revisionId, version:config.revisionRowVersion, inputs:match.inputs} : {pointId:point.pointId, revisionId, version:config.revisionRowVersion, error:'未能在查询结果中核验此点的来源地址。'});}})
      .catch(error => {if (active) {setInputState({pointId:point.pointId, revisionId, version:config.revisionRowVersion, error:error.status === 403 ? '当前账号无权核验来源地址。' : '来源地址暂无法核验。'});if (error.status === 401) onSessionExpired?.();}});
    return () => {active = false;controller.abort();};
  }, [projectId, revisionId, point.pointId, config, hasRanges]);
  const input = inputState?.pointId === point.pointId && inputState?.revisionId === revisionId && inputState?.version === config?.revisionRowVersion ? inputState : null;
  const rows = config ? pointForwardingMappings(config.configuration, point.pointId, input?.inputs) : [];
  return <section className="pc-data-forwarding" aria-label="点位转发配置">
    <h4>已发布转发配置</h4>
    {!config ? <p role="status">转发配置尚未核验或版本不一致，无法判断此点的映射。</p> : <>
      {rows.map(row => <div className="pc-data-forwarding-row" key={row.key}><strong>{row.name}</strong><span>{row.endpoint}</span><span>{row.address}</span><span>{row.status}</span></div>)}
      {hasRanges && !input && <p role="status">正在核验区间映射的来源地址…</p>}
      {input?.error && <p role="status">{input.error} 区间映射状态未知。</p>}
      {!rows.length && (!hasRanges || input?.inputs) && <p>此点在已发布配置中没有转发映射。</p>}
      <p>以上仅为已发布配置；单点转发及上级是否收到暂无可确认的观测。</p>
    </>}
  </section>;
}
