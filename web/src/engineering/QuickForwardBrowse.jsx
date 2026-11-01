import React, {useEffect, useState} from 'react';
import {createForwardingClient} from '../../features/forwarding/client.mjs';
import {sortDraftPointRows} from './quick-forward-browse-model.mjs';

// Display the generated draft without treating proposed protocol addresses as confirmed.
export function QuickForwardBrowse({context, revisionRowVersion, evidence, sources = []}) {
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
        if (points.length > 2048) throw Error('点位超过浏览上限，请展开本页高级设置查看。');
        cursor = page.nextAfterPointId;
      } while (cursor);
      if (current) setState({loading: false, points, error: ''});
    })().catch(error => {if (current) setState({loading: false, points: [], error: error.message || '点位读取失败。'});});
    return () => {current = false; controller.abort();};
  }, [context.projectId, context.revisionId, context.epoch, revisionRowVersion]);
  const counts={signal:state.points.filter(point=>['single_point','double_point'].includes(point.type)).length,measurement:state.points.filter(point=>point.type==='analog').length};
  const byId=new Map(state.points.map(point=>[point.id,point]));
  const ordered=evidence?.candidates?.length===state.points.length&&evidence.candidates.every(point=>byId.has(point.pointId)&&Number.isInteger(evidence.monitorIndexes?.[point.pointId]))?evidence.candidates.map((candidate,index)=>({point:byId.get(candidate.pointId),candidate,index:evidence.monitorIndexes[candidate.pointId]})):null;
  const rows=sortDraftPointRows(ordered||state.points.map(point=>({point})));
  const channelNames=new Map(sources.map(source=>[source.channelId,source.name]));
  const showChannel=new Set(rows.map(row=>row.binding.channelId).filter(Boolean)).size>1;
  return <section className="quick-forward-browse" aria-label="草稿点表浏览">
    <p>{state.loading ? '读取中…' : <>遥信 {counts.signal} · 遥测 {counts.measurement} · 其他 {state.points.length-counts.signal-counts.measurement}</>}</p>
    <p>按采集地址从小到大排列；未绑定、多重绑定和计算点排在末尾。{ordered?'接收端索引为本次生成的映射。':'接收端索引请在本页高级转发映射中查看。'} 实时数据请查看运行监控中的已发布版本。</p>
    {state.error ? <p role="alert">{state.error}</p> : state.points.length > 0 ? <div className="ps-map-table quick-forward-browse-table" role="region" aria-label="草稿点表" tabIndex={0}><table><thead><tr>{ordered&&<><th>接收端索引</th><th>点表来源</th></>}<th>点名</th><th>类型</th>{showChannel&&<th>采集通道</th>}<th>采集地址</th></tr></thead><tbody>{rows.map(({point,candidate,index,binding}) => <tr key={point.id}>{ordered&&<><td>{index}</td><td>{evidence.files.find(file=>file.fileId===candidate.fileId)?.name||'点表'}{candidate.sourceSheet?` · ${candidate.sourceSheet}`:''} · 第 {candidate.row} 行</td></>}<td>{point.name}</td><td>{{single_point:'遥信',double_point:'双点遥信',analog:'遥测',counter:'累计量',enumeration:'枚举',text:'文本'}[point.type] || point.type}</td>{showChannel&&<td title={binding.channelId||undefined}>{binding.channelId?(channelNames.get(binding.channelId)||binding.channelId):'—'}</td>}<td>{binding.label}</td></tr>)}</tbody></table></div> : !state.loading && <p>草稿暂无点位。</p>}
  </section>;
}
