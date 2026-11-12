import {collectorMetrics} from './collector-generator.mjs';

const normalize = value => String(value||'').normalize('NFKC').toLowerCase().replace(/[\s\-_.·:：/（）()]/g,'');

// Only associate an exact station + equipment + role name, a compatible type
// and unit, and a single authorized source. Leave every ambiguity untouched.
export function matchCollectorMeasurements(station, rows, pointDefinitions, authorizedPoints, suppressed = new Set()) {
  const normalizedStation=normalize(station);
  if(!normalizedStation)throw new Error('请先填写站名。');
  const directory=new Map(authorizedPoints.map(p=>[p.pointId,p]));
  const counts=new Map();for(const row of rows){const code=normalize(row.code);counts.set(code,(counts.get(code)||0)+1);}
  let matched=0;const added=[];
  const result=rows.map(row=>{
    const code=normalize(row.code),bindings={...row.bindings};
    if(!code||row.codeNeedsConfirmation||counts.get(code)!==1)return {...row,bindings};
    for(const [role,[label,unit]] of Object.entries(collectorMetrics)){
      if(bindings[role]||row.notApplicable?.includes(role)||suppressed.has(JSON.stringify([row.key,role])))continue;
      const expected=normalizedStation+code+normalize(label);
      const candidates=pointDefinitions.filter(p=>p.type==='analog'&&p.unit===unit&&normalize(p.name)===expected);
      if(candidates.length!==1)continue;
      const p=directory.get(candidates[0].id);if(!p||p.nodes.length!==1)continue;
      bindings[role]={nodeId:p.nodes[0],pointId:p.pointId,property:'value',unit,decimals:2,states:[]};matched++;added.push([row.key,role]);
    }
    return {...row,bindings};
  });
  return {rows:result,matched,added};
}
