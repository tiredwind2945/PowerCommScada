import {semanticEqual} from './common-selection-value.mjs';
import {schemeTitles,bayTitle} from './scheme-versions.mjs';
import {voltageLabel} from './electrical-model.mjs';

const keyed=(items=[],key)=>new Map(items.map(x=>[x[key],x]));
const skip=(item,keys)=>Object.fromEntries(Object.entries(item||{}).filter(([k])=>!keys.includes(k)));
function pairs(a,b,key,visit) {
  const left=keyed(a,key),right=keyed(b,key);
  for (const id of new Set([...left.keys(),...right.keys()])) {
    const x=left.get(id),y=right.get(id);
    if (!semanticEqual(x,y)) visit(id,x,y);
  }
}

const labels={name:'名称',code:'编号',equipmentId:'设备关联',stationId:'站点',areaId:'区域',kind:'类型',
  category:'设备类型',slots:'点位槽',pointBindings:'槽绑定',attributeDefinitions:'属性定义',attributeValues:'属性值',
  configurationStatus:'组态状态',voltageV:'额定电压',description:'说明',terminalId:'端子',number:'端子号',
  nodeId:'接入节点',primaryRef:'一次接线',electrical:'电气属性',binding:'主绑定',statusBindings:'附加绑定',
  modelRef:'设备模型',linkScreenId:'关联画面',startAnchor:'起点',endAnchor:'终点',points:'走线',
  x:'横坐标',y:'纵坐标',width:'宽',height:'高',rotation:'角度',stroke:'线色',strokeWidth:'线宽',fill:'填充',
  text:'文字',layer:'层级',background:'背景',drawingLayers:'图层',componentTemplates:'组件母版',
  resources:'资源',displayRules:'动态显示',collector:'集电清单',navigation:'导航',panel:'运行面板',drawingLayerId:'所属层'};
function fields(a,b) {
  const keys=new Set([...Object.keys(a||{}),...Object.keys(b||{})]);
  return [...keys].filter(k=>!semanticEqual(a?.[k],b?.[k]));
}
function value(key,item,nodes,elements,names) {
  const v=item?.[key];
  if (v==null || v==='') return '—';
  if (key==='nodeId') return nodes.get(v)?.name || v;
  if (key==='voltageV') return voltageLabel(v);
  if (key==='binding') return v.nodeId+' / '+v.pointId;
  if (key==='primaryRef' && v.role==='lead') return v.terminalId+' → '+(nodes.get(v.nodeId)?.name || v.nodeId);
  if (key==='electrical') return voltageLabel(v.voltageV)+' · '+(v.peerId || v.role);
  if (key==='startAnchor' || key==='endAnchor') {
    const owner=elements?.get(v.elementId);
    const name=nodes.get(owner?.primaryRef?.nodeId)?.name || names.get(owner?.equipmentId) || owner?.text;
    return (name||v.elementId)+(v.terminal?' T'+v.terminal:'');
  }
  if (key==='statusBindings') return Object.values(v).map(b=>b.nodeId+' / '+b.pointId).join('，').slice(0,140) || '—';
  if (key==='pointBindings') return v.map(r=>r.slotId+' → '+r.pointId).join('，').slice(0,140) || '—';
  if (Array.isArray(v)) return v.length+' 项';
  if (typeof v==='object') return Object.keys(v).length+' 项';
  return String(v).slice(0,96);
}

// A change in CAS versions, ordering of documents or assignment of DB rows is
// not a drawing change. Element order on a sheet can affect stacking.
export function compareGraphs(left,right) {
  if (!left || !right || left.projectId!==right.projectId) throw Error('请选择同一工程的两个版本。');
  const rows=[],counts={added:0,removed:0,changed:0},screenIds=new Set();
  const a=left.directory,b=right.directory;
  const oldNodes=keyed(a?.primaryWiring?.nodes,'nodeId'),nodes=keyed(b?.primaryWiring?.nodes,'nodeId');
  const names=new Map([...(a?.equipment||[]),...(b?.equipment||[])].map(d=>[d.equipmentId,d.name]));
  function push(kind,title,x,y,location={},message='',before,after) {
    const action=!x?'added':!y?'removed':'changed';
    counts[action]++;
    if (location.screenId) screenIds.add(location.screenId);
    const details=[];
    if (message) details.push(message);
    else if (x && y) {
      for (const key of fields(x,y)) {
        const from=value(key,x,oldNodes,before,names),to=value(key,y,nodes,after,names);
        details.push((labels[key]||key)+(from===to?'已变化':'　'+from+' → '+to));
      }
    } else if (kind==='端子') {
      const t=y||x;
      details.push('接入节点　'+value('nodeId',t,y?nodes:oldNodes));
    }
    rows.push({kind,title,action,details,...location});
  }
  for (const [list,key,kind] of [['stations','stationId','站点'],['areas','areaId','区域'],['equipment','equipmentId','设备']])
    pairs(a?.[list],b?.[list],key,(id,x,y)=>push(kind,(y||x).name+' · '+id,x,y,{equipmentId:kind==='设备'?id:''}));
  const other=d=>d && skip(d,['schemaVersion','projectId','stations','areas','equipment','primaryWiring']);
  if (!semanticEqual(other(a),other(b))) push('目录','设备目录',other(a),other(b));
  pairs(a?.primaryWiring?.schemes,b?.primaryWiring?.schemes,'instanceId',(id,x,y)=>{
    const scheme=y||x,caption=s=>s?schemeTitles[s.templateId]+' v'+s.version+' · '+s.name:'—';
    const order=s=>s?.bays.map(bay=>bay.bayId);
    const reordered=x && y && !semanticEqual(order(x),order(y));
    const member=scheme.bays.flatMap(bay=>bay.devices)[0];
    push('接线方案',scheme.name,x,y,{equipmentId:member?.equipmentId},
      caption(x)+' → '+caption(y)+(reordered?'，间隔清单或顺序变化':''));
    pairs(x?.bays,y?.bays,'bayId',(bayId,m,n)=>{
      const bay=n||m;
      const summary=b=>b?'v'+b.version+' · '+b.devices.map(d=>names.get(d.equipmentId)||d.equipmentId).join('、'):'—';
      const from=summary(m),to=summary(n);
      push('标准间隔',scheme.name+' · '+bayTitle(bay),m,n,
        {equipmentId:bay.devices[0]?.equipmentId,nodeId:bay.nodes[0]?.nodeId},
        from===to?'间隔参数、接点或显示槽映射变化':from+' → '+to);
    });
  });
  pairs(a?.primaryWiring?.nodes,b?.primaryWiring?.nodes,'nodeId',(id,x,y)=>
    push('节点',(y||x).name+' · '+id,x,y,{nodeId:id}));
  pairs(a?.primaryWiring?.devices,b?.primaryWiring?.devices,'equipmentId',(id,x,y)=>{
    const name=names.get(id)||id;
    if (x?.kind!==y?.kind) push('一次设备',name,x && {kind:x.kind},y && {kind:y.kind},{equipmentId:id});
    pairs(x?.terminals,y?.terminals,'terminalId',(tid,m,n)=>{
      push('端子',name+' · T'+(n||m).number+' · '+tid,m,n,{equipmentId:id,terminalId:tid});
    });
  });
  pairs(left.screens.map(r=>r.scene),right.screens.map(r=>r.scene),'screenId',(screenId,x,y)=>{
    const name=(y||x).name,where={screenId,screenName:name};
    if (!x || !y) {
      push('画面',name,x,y,where,(y||x).elements.length+' 个图元');
      return;
    }
    const p=skip(x,['elements']),q=skip(y,['elements']);
    if (!semanticEqual(p,q)) push('画面',name,p,q,where);
    const before=keyed(x.elements,'id'),after=keyed(y.elements,'id');
    if (!semanticEqual([...before.keys()].filter(k=>after.has(k)),[...after.keys()].filter(k=>before.has(k))))
      push('画面',name,x,y,where,'图元叠放顺序已变化');
    pairs(x.elements,y.elements,'id',(elementId,u,v)=>{
      const e=v||u,kind=e.electrical?.role==='port' || u?.electrical?.role==='port'?'跨图端口':
        e.primaryRef?.role==='lead'?'引线':'图元';
      const nodeId=e.primaryRef?.nodeId;
      const title=names.get(e.equipmentId)||nodes.get(nodeId)?.name||oldNodes.get(nodeId)?.name||e.text||elementId;
      const suffix=kind==='引线' ? ' · T'+e.startAnchor.terminal : title===elementId?'':' · '+elementId;
      push(kind,title+suffix,u,v,{...where,elementId},'',before,after);
    });
  });
  if (!!a?.primaryWiring!==!!b?.primaryWiring) push('目录','一次接线模型',a?.primaryWiring,b?.primaryWiring);
  return {rows,counts,screenCount:screenIds.size};
}

export function locateChange(row,left,right,preferred) {
  if (row.screenId) return row;
  for (const snapshot of [right,left]) {
    const ordered=snapshot.screens.slice().sort((a,b)=>Number(b.screenId===preferred)-Number(a.screenId===preferred));
    for (const {scene} of ordered) {
      const match=scene.elements.find(e=>row.nodeId ? e.primaryRef?.role==='node' && e.primaryRef.nodeId===row.nodeId :
        row.equipmentId && e.equipmentId===row.equipmentId && (!row.terminalId || e.primaryRef?.terminalId===row.terminalId));
      if (match) return {screenId:scene.screenId,elementId:match.id};
    }
  }
  return {};
}
