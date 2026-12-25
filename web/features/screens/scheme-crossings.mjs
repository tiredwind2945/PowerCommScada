// A crossing can be drawn only between parallel, electrically distinct buses
// identified by a common coupler or two incoming ports with paired selectors.
// Never infer a tap from coincident pixels.
export function parallelBusCrossings(elements) {
  const bars=new Map(),breakers=new Set(),taps=new Map(),couplers=new Map(),pairs=new Map(),result=new Map();
  for (const e of elements) {
    if (e.kind==='busbar' && e.primaryRef?.role==='node' && !e.rotation) {
      bars.set(e.id,e);
      taps.set(e.id,[]);
    }
    if (e.kind==='breaker' && e.primaryRef?.role==='device') breakers.add(e.id);
  }
  if (bars.size<2) return result;
  const remote=bars.size===2 && [...bars.values()].every(b=>b.electrical?.role==='port');
  const selectors=remote && new Map(elements.filter(e=>e.kind==='disconnector' && e.primaryRef?.role==='device')
    .map(e=>[e.id,{}]));
  const leads=[];
  for (const e of elements) {
    if (e.kind!=='wire') continue;
    for (const a of [e.startAnchor,e.endAnchor]) {
      const bus=bars.get(a?.elementId);
      if (bus) taps.get(bus.id).push(bus.x+bus.width*a.busRatio);
    }
    const bar=bars.get(e.endAnchor?.elementId),deviceId=e.startAnchor?.elementId;
    if (remote && selectors.has(deviceId) && e.primaryRef?.role==='lead') {
      const s=selectors.get(deviceId);
      if (bar && bar.primaryRef.nodeId===e.primaryRef.nodeId) s.bar=bar;
      else if (e.endAnchor?.terminal===1) s.middle=e.endAnchor.elementId;
    }
    if (!bar || e.primaryRef?.role!=='lead' || e.primaryRef.nodeId!==bar.primaryRef.nodeId) continue;
    leads.push(e);
    if (!breakers.has(deviceId)) continue;
    const other=couplers.get(deviceId);
    if (!other) couplers.set(deviceId,bar);
    else if (other!==bar && other.electrical?.voltageV===bar.electrical?.voltageV && Math.abs(bar.y-other.y)>40) {
      pairs.set(other.id,bar);
      pairs.set(bar.id,other);
    }
  }
  if (remote && !pairs.size) {
    const branches=new Map();
    for (const {bar,middle} of selectors.values()) if (bar && middle) {
      const other=branches.get(middle);
      if (other && other!==bar && other.electrical.voltageV===bar.electrical.voltageV && Math.abs(bar.y-other.y)>40) {
        pairs.set(other.id,bar);
        pairs.set(bar.id,other);
      }
      branches.set(middle,bar);
    }
  }
  for (const e of leads) {
    const bar=pairs.get(e.endAnchor.elementId);
    if (!bar || e.rotation || e.points.length!==2) continue;
    const [a,b]=e.points,x=e.x+a.x,y=bar.y+bar.height/2-e.y;
    if (Math.abs(a.x-b.x)>1e-5 || x<=bar.x+14 || x>=bar.x+bar.width-14 ||
        y<=Math.min(a.y,b.y)+14 || y>=Math.max(a.y,b.y)-14 ||
        taps.get(bar.id).some(t=>Math.abs(x-t)<16)) continue;
    // The gap is only an SVG convention. Both saved endpoints and the
    // ordered terminal-to-node relation remain exactly as drawn.
    const sign=Math.sign(b.y-a.y),k=a.x+9;
    const path='M'+a.x+' '+a.y+' V'+(y-sign*14)+' Q'+k+' '+(y-sign*12)+' '+k+' '+(y-sign*6)+
      ' M'+k+' '+(y+sign*6)+' Q'+k+' '+(y+sign*12)+' '+a.x+' '+(y+sign*14)+' V'+b.y;
    result.set(e.id,{busId:bar.id,path});
  }
  return result;
}
