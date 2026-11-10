import React, {useEffect, useRef, useState} from 'react';
import {readMappingReview, renderMappingReview} from '../../features/forwarding/forward-mapping-review.mjs';

// Display the generated draft without treating proposed protocol addresses as confirmed.
export function QuickForwardBrowse({context, revisionRowVersion, evidence, sources = []}) {
  const panel=useRef(null);
  const [state, setState] = useState({loading: true, points: [], error: ''});
  useEffect(() => {
    let current = true;
    const controller = new AbortController();
    setState({loading: true, points: [], error: ''});
    (async () => {
      const review = await readMappingReview(context, revisionRowVersion, controller.signal);
      if (current) setState({loading: false, points: review.points, review, error: ''});
    })().catch(error => {if (current) setState({loading: false, points: [], error: error.message || '点位读取失败。'});});
    return () => {current = false; controller.abort();};
  }, [context.projectId, context.revisionId, context.epoch, revisionRowVersion]);
  useEffect(()=>{if(panel.current){if(state.review)renderMappingReview(panel.current,state.review);else panel.current.replaceChildren();}},[state.review]);
  return <section className="quick-forward-browse" aria-label="草稿点表浏览">
    {state.loading&&<p role="status">读取完整映射中…</p>}
    {state.review&&<p role="status">{(()=>{const count=state.points.filter(point=>point.type==='analog'&&!point.unit.trim()).length;return count?`资料提示：已保存草稿中 ${count} 个遥测点未填写单位；这是资料提醒，不计入映射异常。可在点位高级设置中补充，不会自动换算数值。`:'资料提示：已保存草稿的遥测点均已填写单位。';})()}</p>}
    {state.error?<p role="alert">草稿点表核对未完成：{state.error}</p>:<details><summary>查看已保存草稿点表 · {state.points.length} 个点位</summary><p>已保存版本的输入与输出映射，发布后生效。</p><div ref={panel}/></details>}
  </section>;
}
