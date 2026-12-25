import {ports} from './electrical-model.mjs';
import {analyzeTopology} from './electrical-graph.mjs';
import {useEffect, useMemo, useRef, useState} from 'react';
import {subscribeAuthorityInvalidation} from '../../shared/lifecycle/authority-events.mjs';
import {subscribePublishedScreen} from './live.mjs';
import {advanceMeasurementReadings} from './measurements.mjs';
import {elementReferences} from './collector.mjs';
import {embeds, resolveComposition} from './scene-composition.mjs';
import {usePanelData} from './DataPanels.jsx';

const empty = [];
const signature = result => JSON.stringify([result.documents.map(d => [d.scene.screenId,d.revisionId,d.rowVersion]), [...result.issues]]);

// A child is always read through the scene API in its parent's revision. Keep poll
// results scoped to the exact parent object, including across visibility changes.
function useComposition(root, client, published, onExpired) {
  const [state, setState] = useState(null);
  const expired = useRef(onExpired);
  expired.current = onExpired;
  const basic = useMemo(() => root ? {root, documents:[root], issues:new Map()} : null, [root]);
  useEffect(() => {
    setState(null);
    if (!root || !embeds(root.scene).length && !ports(root.scene).length) return;
    let stopped = false, timer, controller;
    function clear(message) {
      controller?.abort();
      if (!stopped) setState({...basic, error:message});
    }
    async function read() {
      const current = controller = new AbortController();
      const timeout = setTimeout(() => clear('子画面读取超时'), 8000);
      try {
        const result = await resolveComposition(root, client, {published, signal:current.signal, partial:true});
        if (stopped || current.signal.aborted) return;
        const id = signature(result);
        setState(old => old?.root === root && old.signature === id ? old : {...result,signature:id});
      } catch (e) {
        if (stopped || current.signal.aborted) return;
        clear(e.message || '子画面暂不可用');
        if (e.status === 401) expired.current?.();
      } finally {
        clearTimeout(timeout);
        if (!stopped) timer = setTimeout(read,10000);
      }
    }
    const unsubscribe = subscribeAuthorityInvalidation(() => clear('子画面待重新授权'));
    void read();
    return () => {stopped = true;unsubscribe();clearTimeout(timer);controller?.abort();};
  }, [root, client, published, basic]);
  return state?.root === root ? state : basic;
}

export function useDraftPanels(scene, client, page, enabled, onExpired) {
  const root = useMemo(() => enabled && scene && page && !scene.collector && embeds(scene).length
    ? {scene,revisionId:page.revisionId,revisionRowVersion:page.revisionRowVersion} : null,[scene, page, enabled]);
  const graph = useComposition(root,client,false,onExpired);
  return useMemo(() => graph && ({issues:graph.issues, error:graph.error,
    children:new Map(graph.documents.slice(1).map(d => [d.scene.screenId,{scene:d.scene,ready:true}]))}),[graph]);
}

export function usePublishedPanels(root, client, onExpired, readings, paint) {
  const graph = useComposition(root,client,true,onExpired);
  const [streams, setStreams] = useState(null);
  useEffect(() => {
    if (!graph || graph.documents.length === 1) {setStreams(null);return;}
    let active = true;
    const children = new Map(), stops = [];
    function publish() {
      if (active) setStreams({graph, children:new Map(children)});
    }
    for (const doc of graph.documents.slice(1)) {
      const scene = doc.scene, key = scene.screenId;
      const dynamic = elementReferences(scene.elements).length > 0;
      children.set(key,{scene, ready:!dynamic, readings:{}});
      if (!dynamic) continue;
      stops.push(subscribePublishedScreen(doc,'',(next,ready) => {
        if (!active) return;
        const readings = ready ? advanceMeasurementReadings(children.get(key).readings,next) : {};
        children.set(key,{scene,ready,readings});publish();
      }, error => {
        if (!active) return;
        children.set(key,{scene,ready:false,readings:{},error:error.status === 403 ? '子画面授权已变化' : '子画面连接已中断'});
        publish();
      }));
    }
    publish();
    return () => {active = false;stops.forEach(stop => stop());};
  }, [graph]);
  const children = streams?.graph === graph ? streams.children : null;
  // Do not restart HTTP panel reads on every point delta. Only a change to the
  // authorized and synchronized set of drawings changes the request set.
  const ready = graph?.documents.map((doc,i) => !i || children?.get(doc.scene.screenId)?.ready ? '1' : '0').join('');
  // When only the parent contains data panels, authorizing a static child or
  // receiving its first snapshot must not trigger another history/alarms fetch.
  const parentOnly = useMemo(() => root ? [root] : empty,[root]);
  const documents = useMemo(() => {
    if (!graph) return empty;
    const reachable = new Set([graph.root.scene.screenId]);
    const allowed = graph.documents.filter((_,i) => ready[i] === '1');
    for (let i = 0; i < 2; i++) for (const {scene} of allowed)
      if (reachable.has(scene.screenId)) for (const e of embeds(scene)) reachable.add(e.linkScreenId);
    const dataChildren = allowed.slice(1).filter(({scene}) => reachable.has(scene.screenId) &&
      scene.elements.some(e => e.panel?.type === 'alarms' || e.panel?.type === 'history' && e.binding));
    return dataChildren.length ? [...parentOnly,...dataChildren] : parentOnly;
  },[graph,ready,parentOnly]);
  const data = usePanelData(documents, !!root, onExpired);
  const powerDocuments = useMemo(() => {
    if (!root || paint === false || (paint !== true && !graph.documents.some(d => d.scene.elements.some(e => e.electrical)))) return empty;
    // Recompute from reachable, currently authorized snapshots only. A stale
    // intermediate drawing must not expose its remote sources or their names.
    const connected = new Set(documents.map(d => d.scene.screenId));
    const byId = new Map(graph.documents.filter((_,i) => ready[i] === '1').map(d => [d.scene.screenId,d]));
    const active = [];
    for (const id of connected) {
      const doc = byId.get(id);
      if (!doc) continue;
      active.push(doc);
      for (const e of [...ports(doc.scene), ...embeds(doc.scene).filter(() => graph.visible?.has(id))])
        if (byId.has(e.linkScreenId)) connected.add(e.linkScreenId);
    }
    return active;
  },[root,graph,ready,paint,documents]);
  const topology = useMemo(() => {
    if (!powerDocuments.length) return null;
    const values = new Map(powerDocuments.map(({scene},i) =>
      [scene.screenId,i ? children?.get(scene.screenId)?.readings || {} : readings]));
    return analyzeTopology(powerDocuments,{readings:values});
  },[powerDocuments,children,readings]);
  return {live:true, topology, powerDocuments, children, data, issues:graph?.issues, error:graph?.error, waiting:!root};
}
