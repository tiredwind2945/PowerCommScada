import React, {useEffect, useRef, useState} from 'react';
import {readCurrentProject} from './current-project.mjs';
import './current-project.css';

export function useCurrentProject(context) {
  const projectId = context.openPoint?.projectId || context.projectId || '';
  const key = `${context.epoch}:${projectId}`;
  const callbacks = useRef(context); callbacks.current = context;
  const [attempt, setAttempt] = useState(0), [state, setState] = useState({});
  // The shell adopts the project we just resolved when it had no selection.
  // That adoption is not a project change and must not remount the workspace.
  const adopted = !!projectId && state.key === `${context.epoch}:`
    && !state.loading && !state.error && state.project?.projectId === projectId;
  useEffect(() => {
    if (adopted) {
      setState(previous => ({...previous, key}));
      return;
    }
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
  return {...(state.key === key || adopted ? state : {loading:true}), retry:() => setAttempt(value => value + 1)};
}

export function CurrentProjectState({state, context, diagnostic = false}) {
  if (state.loading) return <section className="pc-project-empty" aria-label="当前工程"><p role="status">正在核验当前工程…</p></section>;
  if (state.error) return <section className="pc-project-empty" aria-label="当前工程"><p role="alert">{state.error}</p><button type="button" onClick={state.retry}>重新读取工程状态</button></section>;
  return <section className="pc-project-empty" aria-label={diagnostic ? '点位诊断准备' : '运行准备'}>
    <h2>{state.emptyTitle || (state.project ? '工程尚未发布' : '尚未建立工程')}</h2>
    <p>{state.emptyMessage || (state.project ? '草稿尚未发布。' : '请先创建并发布工程。')}</p>
    {context.onOpenConfiguration ? <button type="button" onClick={context.onOpenConfiguration}>{context.configurationLabel||'前往工程配置'}</button> : <p>请联系有工程配置权限的管理员完成发布。</p>}
    <button type="button" onClick={state.retry}>重新读取工程状态</button>
  </section>;
}
