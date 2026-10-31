import React, {useEffect, useMemo, useState} from 'react';
import {createDataClient} from '../data/client.mjs';

export function PointPicker({projectId, pointId, onPoint, onSessionExpired}) {
  const client = useMemo(() => createDataClient(), []);
  const [points, setPoints] = useState([]), [search, setSearch] = useState('');
  const [message, setMessage] = useState(''), [more, setMore] = useState(false);
  useEffect(() => {
    setPoints([]);setMore(false);
    if(!projectId) return;
    const controller = new AbortController();
    const timer = setTimeout(() => {
      setMessage('正在查找点位…');
      client.points({projectId, q:search.trim(), limit:100}, controller.signal).then(body => {
        if(controller.signal.aborted) return;
        setPoints(body.points);setMore(!!body.nextAfterPointId);setMessage(body.points.length ? '' : '没有匹配点位，请更换关键词。');
      }).catch(error => {if(!controller.signal.aborted) {setMessage('点位目录不可用，可按已获授权的逻辑点 ID 查询。');if(error.status===401) onSessionExpired?.();}});
    }, 250);
    return () => {clearTimeout(timer);controller.abort();};
  }, [client, projectId, search]);
  return <div className="pc-diag-picker">
    <label><span>查找点位</span><input aria-label="查找诊断点位" value={search} placeholder="输入点名关键词" onChange={e=>{setSearch(e.target.value);onPoint('');}}/></label>
    <label><span>点位</span><select aria-label="选择诊断点位" value={pointId} onChange={e=>onPoint(e.target.value)}><option value="">选择要核对的点位</option>{pointId && !points.some(p=>p.pointId===pointId) && <option value={pointId}>当前指定点位</option>}{points.map((p,index)=><option key={p.pointId} value={p.pointId}>{p.name || '未命名点位'}{points.filter(x=>x.name===p.name).length>1 ? `（候选 ${index+1}）` : ''}</option>)}</select></label>
    {(message || more) && <p role="status">{message || '匹配超过 100 个点位，请输入更具体的点名。'}</p>}
  </div>;
}
