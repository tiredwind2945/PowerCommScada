import React, {useEffect, useState} from 'react';
import {createForwardingClient} from '../../features/forwarding/client.mjs';

// Display the generated draft without treating proposed protocol addresses as confirmed.
export function QuickForwardBrowse({context, revisionRowVersion}) {
  const [state, setState] = useState({loading: true, points: [], error: ''});
  useEffect(() => {
    let current = true;
    const controller = new AbortController();
    const client = createForwardingClient(context);
    setState({loading: true, points: [], error: ''});
    (async () => {
      let cursor = '', points = [], version = '';
      do {
        const page = await client.sources({afterPointId: cursor, limit: 128}, controller.signal);
        if (revisionRowVersion && page.revisionRowVersion !== revisionRowVersion) throw Error('点位与当前草稿版本不一致，请重新读取工程。');
        if (version && version !== page.revisionRowVersion) throw Error('工程草稿已变化，请重新读取。');
        version = page.revisionRowVersion;
        points.push(...page.points);
        if (points.length > 2048) throw Error('点位超过浏览上限，请进入详细配置查看。');
        cursor = page.nextAfterPointId;
      } while (cursor);
      if (current) setState({loading: false, points, error: ''});
    })().catch(error => {if (current) setState({loading: false, points: [], error: error.message || '点位读取失败。'});});
    return () => {current = false; controller.abort();};
  }, [context.projectId, context.revisionId, context.epoch, revisionRowVersion]);
  return <section className="quick-forward-browse" aria-label="采集点浏览">
    <div className="quick-forward-browse-heading"><h2>采集点</h2><span>{state.loading ? '读取中…' : `${state.points.length} 个点位`}</span></div>
    <p>草稿尚未发布，暂无实时数据。点表缺少地址或类型时，生成的候选值需要与实际装置核对。</p>
    {state.error ? <p role="alert">{state.error}</p> : state.points.length > 0 ? <div className="ps-map-table"><table><thead><tr><th>点名</th><th>类型</th><th>候选地址</th><th>数值</th></tr></thead><tbody>{state.points.map(point => <tr key={point.id}><td>{point.name}</td><td>{{single_point:'遥信',double_point:'双点遥信',analog:'遥测',counter:'累计量',enumeration:'枚举',text:'文本'}[point.type] || point.type}</td><td>{point.inputs.find(input => input.enabled)?.ioa ?? '未绑定'}</td><td>待发布</td></tr>)}</tbody></table></div> : !state.loading && <p>暂无采集点。</p>}
  </section>;
}
