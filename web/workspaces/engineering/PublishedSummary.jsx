import React, {useEffect, useState} from 'react';
import {createPublishedConfigurationClient} from './../../features/project/published-client.mjs';
import {createSetupClient} from './../../features/project/setup-client.mjs';
import {createForwardingClient} from '../../features/forwarding/client.mjs';

// Every source is read at the published revision; an active-version race fails closed.
export function PublishedSummary({context}) {
  const [state, setState] = useState(null), [retry, setRetry] = useState(0);
  const projectId = context.project.projectId, revisionId = context.project.activeRevisionId;
  useEffect(() => {
    let current = true;
    const abort = new AbortController();
    setState(null);
    const scope = {projectId, revisionId, csrfToken: context.csrfToken};
    // This service bounds concurrent authenticated reads per session. Read the
    // three independent snapshots sequentially to avoid starving authentication.
    async function readSummary() {
      const results = [];
      for (const read of [
        () => createPublishedConfigurationClient(scope).read(abort.signal),
        () => createSetupClient({...scope, isCurrent: () => current}).read(revisionId),
        () => createForwardingClient(scope).published(abort.signal),
      ]) {
        if (!current) return [];
        try {
          let value;
          for (let attempt = 0; ; attempt++) {
            if (!current) return [];
            try {value = await read();break;}
            catch (reason) {
              if (reason.status !== 503 || attempt === 2) throw reason;
              await new Promise(resolve => setTimeout(resolve, 300 * (attempt + 1)));
            }
          }
          results.push({status:'fulfilled', value});
        }
        catch (reason) {results.push({status:'rejected', reason});}
      }
      return results;
    }
    readSummary().then(results => {
      if (!current) return;
      const denied = results.find(result => result.status === 'rejected' && [401, 403].includes(result.reason.status));
      if (denied) {setState({error:'当前会话无法读取配置摘要。'});if (denied.reason.status === 401) context.onSessionExpired?.();return;}
      const [published, setup, forwarding] = results.map(result => result.status === 'fulfilled' ? result.value : null);
      if (!published) {setState({error:results[0].reason?.message || '已发布配置读取失败，请刷新摘要。'});return;}
      if (forwarding && forwarding.revisionId !== revisionId) {setState({error:'已发布版本发生变化，请刷新工程后重试。'});return;}
      setState({published, setup, forwarding});
    });
    return () => {current = false;abort.abort();};
  }, [projectId, revisionId, context.epoch, retry]);
  if (!state) return <p role="status">正在读取已发布配置…</p>;
  if (state.error) return <p role="alert">{state.error}<button type="button" onClick={() => setRetry(value => value + 1)}>重新读取</button></p>;
  const files = state.setup?.setup?.sources?.flatMap(source => source.files || []);
  const channels = state.published.channels.filter(channel => channel.roleLabel !== '转发');
  const destinations = state.forwarding?.configuration.destinations;
  return <><dl className="ps-published-facts">
    <div><dt>点表文件</dt><dd>{files ? files.length ? files.map(file => <span key={file.fileId}>{file.name}</span>) : '未附点表原件' : '点表资料读取失败'}</dd></div>
    <div><dt>已发布点位</dt><dd><strong>{state.published.points.length}</strong> 点</dd></div>
    {state.setup?.setup?.scheme==='forward'&&<div><dt>历史记录</dt><dd>不支持 · 本业务仅采集转发和实时显示</dd></div>}
    <div><dt>采集装置</dt><dd>{channels.length ? channels.map(channel => <span key={channel.id}>{channel.settings?.remoteAddress || '地址未提供'}{channel.settings?.port ? `:${channel.settings.port}` : ''}<small>{channel.protocol.toUpperCase()}{!channel.enabled ? ' · 已停用' : ''}</small></span>) : '未配置'}</dd></div>
    <div><dt>转发目标</dt><dd>{destinations ? destinations.length ? destinations.map(destination => <span key={destination.destinationId}>{destination.udpSender ? `${destination.udpSender.remoteAddress}:${destination.udpSender.remotePort}` : destination.iec104Server ? `监听 ${destination.iec104Server.listenAddress}:${destination.iec104Server.port} · 公共地址 ${destination.iec104Server.commonAddress}` : destination.name || '其他协议目标'}<small>{destination.protocol === 'udpSender' ? 'UDP' : destination.protocol === 'iec104Server' ? 'IEC 104 服务端' : destination.protocol}{!destination.enabled ? ' · 已停用' : ''}</small></span>) : '未配置' : '转发资料读取失败'}</dd></div>
  </dl><p className="ps-published-note">以上为已发布配置；实际通信状态请查看运行监控。</p></>;
}
