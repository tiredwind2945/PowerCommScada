import React, {useEffect, useRef, useState} from 'react';
import {readCurrentProject} from './current-project.mjs';
import './current-project.css';

export function useCurrentProject(context) {
  const projectId = context.openPoint?.projectId || context.projectId || '';
  const key = `${context.epoch}:${projectId}`;
  const callbacks = useRef(context); callbacks.current = context;
  const [attempt, setAttempt] = useState(0), [state, setState] = useState({});
  useEffect(() => {
    const controller = new AbortController();
    setState({key, loading:true});
    readCurrentProject({projectId, signal:controller.signal}).then(project => {
      if (!controller.signal.aborted) setState({key, project, loading:false});
    }).catch(error => {
      if (controller.signal.aborted) return;
      if (error.status === 401) callbacks.current.onSessionExpired?.();
      setState({key, loading:false, error:error.message || '当前工程读取失败，请重试。'});
    });
    return () => controller.abort();
  }, [key, attempt]);
  return {...(state.key === key ? state : {loading:true}), retry:() => setAttempt(value => value + 1)};
}

export function CurrentProjectState({state, context, diagnostic = false}) {
  if (state.loading) return <section className="pc-project-empty" aria-label="当前工程"><p role="status">正在核验当前工程…</p></section>;
  if (state.error) return <section className="pc-project-empty" aria-label="当前工程"><p role="alert">{state.error}</p><button type="button" onClick={state.retry}>重新读取工程状态</button></section>;
  return <section className="pc-project-empty" aria-label={diagnostic ? '点位诊断准备' : '运行准备'}>
    <h2>{state.project ? '工程尚未发布' : '尚未建立工程'}</h2>
    <p>{state.project ? '当前保存的是工程草稿，尚未生成已发布运行版本。' : '请先建立工程并完成采集与转发配置。'}</p>
    <p>{diagnostic ? '发布后可读取运行点位并进行诊断；操作记录仍可查看。' : '完成点表、采集地址和接收地址配置，检查并确认发布后，这里将显示运行状态。'}</p>
    {context.onOpenConfiguration ? <button type="button" onClick={context.onOpenConfiguration}>前往工程配置</button> : <p>请联系有工程配置权限的管理员完成发布。</p>}
    <button type="button" onClick={state.retry}>重新读取工程状态</button>
  </section>;
}
