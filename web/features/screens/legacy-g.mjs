import {anchorPosition,sameWireAnchor} from './wire-anchors.mjs';
import {addContour} from './legacy-curves.mjs';
import {asBus,list,near,no,num,pairs,pathGeometry,point,textBox} from './legacy-geometry.mjs';

const devices = new Map(Object.entries({
  CBreaker:'breaker',DollyBreaker:'breaker',Disconnector:'disconnector',GroundDisconnector:'earthingSwitch',
  Terminal:'terminal',Fuse:'fuse',Transformer2:'transformer',Capacitor_P:'capacitor',Reactor_P:'reactor'
}));
const key = (id,end) => id+':'+end;
const endpoint = (wire,end) => wire.points[end ? wire.points.length-1 : 0];
const tails = new Set(['EnergyConsumer','ACLineEnd']);
const symbols = new Map([
  ['Protect.bh.充电就绪','充电'], ['Protect.bh.继保信号','继保'],
  ['Other.qt.重合闸遥控点','重合闸'], ['Other.qt.自切','自切'],
  ['Terminal.zd.避雷器','避雷器'], ['Terminal.zd.三圈压变','三圈压变'],
  ['Terminal.zd.接地压变','接地压变'], ['Terminal.zd.站用变35JD','站用变'], ['Terminal.zd.接地电阻','接地电阻']
]);

// A matching local reference supplies a static caption only. It cannot change
// the electrical type, provide switch state, or cause a symbol file to be read.
function symbolCaption(node) {
  const match = /^#([\w\u4e00-\u9fff]{1,64})\.([a-z]{2})\.icn\.g:\1$/.exec(node.attrs.devref);
  if (!match) return;
  const name = match[1].replace(/^[A-Za-z]{1,8}_/,'');
  return symbols.get([node.name,match[2],name].join('.'));
}

function transform(ctx,node) {
  const raw = node.attrs.tfr?.trim();
  const match = raw && /^(?:rotate\(([^()]+)\))?\s*(?:scale\(([^()]+)\))?$/.exec(raw);
  if (raw && !match) ctx.approximate(node,'变换格式未支持，按原坐标绘制。');
  const scales = match?.[2] ? list(match[2]) : [1];
  const [sx,sy = sx] = scales;
  if (scales.length > 2 || !sx || !sy) no('G 图缩放无效。');
  return {angle:num(match?.[1],0)%360,sx,sy};
}

function staticSymbol(ctx,node,props,{angle,sx,sy}) {
  const {name,attrs:a} = node, caption = symbolCaption(node);
  const marker = name === 'Protect' || name === 'Other';
  const x = num(a.x), y = num(a.y);
  const width = num(a.w,marker ? 48 : undefined)*Math.abs(sx);
  const height = num(a.h,marker ? 20 : undefined)*Math.abs(sy);
  const fields = {...props,x,y,width,height,rotation:angle,groupId:'legacy-item-'+node.index,fill:'none'};
  if (name === 'poke') {
    ctx.approximate(node,'仅保留按钮轮廓，不带跳转或操作。');
    ctx.add(node,'rectangle',{...fields,text:'静态按钮轮廓'});
    return;
  }
  if (caption) ctx.approximate(node,'按图符名保留静态标识，问号表示状态未知。');
  else ctx.placeholder(node,name === 'image' ? '图片未载入，按原尺寸占位。' : '图符未识别，按位置占位。');
  const label = caption ? caption+'？' : marker ? '图符占位' : '图片占位';
  // Small signal markers should not spread text over adjacent bays.
  const text = width >= label.length*9+8 && height >= 12 ? label : '？';
  ctx.add(node,marker ? 'roundRectangle' : 'rectangle',{...fields,text:label});
  ctx.add(node,'text',{...fields,text});
}

// Each G triple declares local pin, remote pin and remote graphic ID. Neither
// electrical point IDs nor coordinate coincidences supply a missing declaration.
function declarations(ctx,node,raw) {
  if (!raw) return [];
  const rows = raw.trim().replace(/;$/,'').split(';');
  if (rows.length > 256) no('单个图元的接线声明超过 256 项。');
  const result = [];
  for (const row of rows) {
    const m = /^\s*(\d{1,3}),(\d{1,3}),(\d{1,64})\s*$/.exec(row);
    if (!m) {ctx.warn(node,'端子声明格式不明，保留几何。');return [];}
    result.push({pin:+m[1],remote:+m[2],id:m[3]});
  }
  return result;
}

function restoreConnections(ctx,records,unique) {
  const ends = new Map(), connections = new Map(), terminalGroups = new Map();
  for (const r of records) {
    if (!r.wire || !unique.has(r.id)) continue;
    for (const end of [0,1]) {
      const pairs = r.links.filter(link => link.pin === end);
      const ref = key(r.id,end), pos = endpoint(r,end);
      const group = {refs:[ref],pos,anchors:[],ambiguous:false};
      ends.set(ref,group);
      for (const {id,remote} of pairs) {
        const peer = unique.get(id);
        if (!peer || peer === r || (tails.has(r.node.name) && peer.node.name !== 'ConnectLine') ||
          !peer.links.some(l => l.pin === remote && l.id === r.id && l.remote === end)) {
          group.ambiguous = true;
          continue;
        }
        if (peer.wire) {
          if (remote > 1 || !near(pos,endpoint(peer,remote))) group.ambiguous = true;
          else connections.set(ref+'|'+key(id,remote),[ref,key(id,remote)]);
        } else if (peer.bus && remote === 0) {
          const [a,b] = peer.points;
          const dx = b.x-a.x, dy = b.y-a.y;
          const busRatio = ((pos.x-a.x)*dx+(pos.y-a.y)*dy)/(dx*dx+dy*dy);
          const anchor = {elementId:peer.element.id,busRatio};
          const target = anchorPosition(peer.element,anchor);
          if (target && near(pos,target)) group.anchors.push(anchor);
          else group.ambiguous = true;
        } else if (peer.kind && remote < (peer.kind === 'earthingSwitch' ? 1 : 2)) {
          group.anchors.push({elementId:peer.element.id,terminal:remote+1});
        } else group.ambiguous = true;
      }
    }
  }
  // One explicit reciprocal wire-to-wire component becomes a single branch node.
  for (const [a,b] of connections.values()) {
    let left = ends.get(a), right = ends.get(b);
    if (left === right) continue;
    if (left.refs.length < right.refs.length) [left,right] = [right,left];
    left.refs.push(...right.refs);
    left.anchors.push(...right.anchors);
    left.ambiguous ||= right.ambiguous;
    for (const ref of right.refs) ends.set(ref,left);
  }
  for (const group of new Set(ends.values())) {
    const first = group.anchors[0];
    const {node} = unique.get(group.refs[0].split(':')[0]);
    if (group.ambiguous || group.anchors.some(a => !sameWireAnchor(a,first))) {
      ctx.warn(node,'线端缺少双向声明、端子不兼容或存在冲突，未连接。');
    } else if (first) {
      group.anchor = first;
      if (first.terminal) {
        const terminal = key(first.elementId,first.terminal);
        if (!terminalGroups.has(terminal)) terminalGroups.set(terminal,[]);
        terminalGroups.get(terminal).push(group);
      }
    } else if (group.refs.length > 1) {
      const {x,y} = group.pos;
      const wire = unique.get(group.refs[0].split(':')[0]).element;
      const dot = ctx.add(node,'junction',{x:x-3,y:y-3,width:6,height:6,stroke:wire.stroke,fill:wire.stroke,
        ...(wire.drawingLayerId && {drawingLayerId:wire.drawingLayerId})});
      group.anchor = {elementId:dot.id,terminal:1};
    }
  }
  for (const {element,node,kind} of records) {
    if (!kind) continue;
    const positions = [1,2].map(pin => {
      const groups = terminalGroups.get(key(element.id,pin)) || [];
      if (groups.some(g => !near(g.pos,groups[0].pos))) {
        for (const g of groups) delete g.anchor;
        ctx.warn(node,'同一端子声明了多个位置，保留悬空线端。');
        return null;
      }
      return groups[0]?.pos;
    });
    const [a,b] = positions;
    if (a && b && near(a,b)) {
      for (const pin of [1,2]) for (const group of terminalGroups.get(key(element.id,pin))) delete group.anchor;
      ctx.warn(node,'设备的两个端子重合，未自动连接。');
      continue;
    }
    if (a && b) {
      const length = Math.hypot(b.x-a.x,b.y-a.y);
      // Terminals use a horizontal axis, breakers and transformers a vertical one.
      if (kind === 'terminal') {
        element.width = length;
        element.height = Math.max(4,Math.min(14,length*.6));
        element.rotation = Math.atan2(b.y-a.y,b.x-a.x)*180/Math.PI;
      } else {
        element.height = length;
        element.width = Math.max(8,Math.min(element.width,length*.72));
        element.rotation = Math.atan2(a.x-b.x,b.y-a.y)*180/Math.PI;
      }
    }
    const pin = a ? 1 : b ? 2 : 0;
    if (pin) {
      const actual = anchorPosition(element,{elementId:element.id,terminal:pin});
      element.x += positions[pin-1].x-actual.x;
      element.y += positions[pin-1].y-actual.y;
    }
  }
  for (const {node,id,element,points} of records) {
    if (!unique.get(id)?.wire) continue;
    const start = ends.get(key(id,0)).anchor, end = ends.get(key(id,1)).anchor;
    if (sameWireAnchor(start,end) || near(points[0],points.at(-1))) {
      ctx.warn(node,'线端重合，未关联端子。');
      continue;
    }
    if (start) element.startAnchor = start;
    if (end) element.endAnchor = end;
  }
}

export function convertG(root,ctx) {
  ctx.canvas(root.attrs.w,root.attrs.h,ctx.paint(root,root.attrs.bgc,'#ffffff'));
  const records = [], unique = new Map(), counts = new Map();
  for (const layer of root.children) for (const {attrs:{id}} of layer.children)
    if (id) counts.set(id,(counts.get(id) || 0)+1);
  for (const layer of root.children) {
    if (layer.name !== 'Layer' || layer.attrs.show === '0') {ctx.skip(layer,'非图层对象或隐藏层');continue;}
    const drawing = ctx.layer(layer,layer.attrs.name);
    for (const node of layer.children) {
      const {name,attrs:a} = node;
      if (a.show === '0' || a.visible === '0') {ctx.skip(node,'隐藏图元');continue;}
      const id = a.id, r = {node,id};
      const t = transform(ctx,node), {angle,sx,sy} = t;
      const props = {...drawing,stroke:ctx.paint(node,a.lc,'#000000'),strokeWidth:Math.max(1,num(a.lw,1)),
        fill:a.fm === '1' ? ctx.paint(node,a.fc,'none') : 'none'};
      const add = (kind,fields) => {r.element = ctx.add(node,kind,{...props,...fields});};
      if (a.keyid || a.keyid1 || a.ahref || name === 'DText') ctx.warn(node,'未导入旧绑定或跳转。');
      if (a.ls && a.ls !== '1') ctx.approximate(node,'线型转换为实线。');
      if (name === 'rect') {
        add('rectangle',{x:num(a.x),y:num(a.y),width:num(a.w)*Math.abs(sx),height:num(a.h)*Math.abs(sy),rotation:angle});
      } else if (name === 'circle' || name === 'ellipse') {
        const rx = num(a.r ?? a.rx)*Math.abs(sx), ry = num(a.r ?? a.ry)*Math.abs(sy);
        add('ellipse',{x:num(a.cx)-rx,y:num(a.cy)-ry,width:2*rx,height:2*ry,rotation:angle});
      } else if (name === 'Text' || name === 'DText') {
        const dynamic = name === 'DText', text = dynamic ? '—' : a.ts;
        if (!text?.trim()) {ctx.skip(node,'空文字');continue;}
        const size = Math.max(9,num(a.fs,14)), height = num(a.p_FontHeight,size*Math.abs(sy));
        const width = num(a.p_FontWidth,size*Math.abs(sx));
        const centerY = num(a.y)+(a.p_FontHeight ? height/2 : 0);
        if (dynamic) ctx.placeholder(node,'量测用未绑定数值占位。');
        else ctx.approximate(node,'文字按原字号和缩放适配本机字体。');
        add(dynamic ? 'value' : 'text',{...textBox(text,num(a.x),centerY,height),rotation:angle,
          width:dynamic ? Math.max(72,width*5) : textBox(text,0,0,width).width});
      } else if (['Protect','Other','poke','image'].includes(name)) {
        if (a.x == null || a.y == null || (['poke','image'].includes(name) && (!a.w || !a.h))) {
          ctx.skip(node,'缺少静态图符位置或尺寸');continue;
        }
        staticSymbol(ctx,node,props,t);
        continue;
      } else if (['line','polyline','polygon','ConnectLine','Bus','EnergyConsumer','ACLineEnd'].includes(name)) {
        if (angle || sx !== 1 || sy !== 1) ctx.approximate(node,'线形按已存端点绘制，未叠加变换。');
        const points = r.points = a.d || a.points ? pairs(a.d || a.points)
          : [point(num(a.x1),num(a.y1)),point(num(a.x2),num(a.y2))];
        if (name === 'polyline' || name === 'polygon') {
          if (points.length > 128) props.groupId = 'legacy-item-'+node.index;
          addContour(ctx,node,add,points,name === 'polygon');
        } else if (name === 'Bus' && points.length === 2 && !near(...points)) {
          r.bus = true;
          add('busbar',asBus(...points,props.strokeWidth));
        } else {
          if (name === 'Bus' || tails.has(name)) ctx.approximate(node,'仅保留折线和可核实接点，不迁移设备属性。');
          add('wire',pathGeometry(points));
        }
      } else if (devices.has(name)) {
        r.kind = devices.get(name);
        const flipped = (r.kind === 'terminal' ? sx : sy) < 0;
        add(r.kind,{x:num(a.x),y:num(a.y),rotation:(angle+(flipped ? 180 : 0))%360,text:symbolCaption(node) || '',
          ...(r.kind === 'terminal' && {width:18,height:12})});
        r.element.width = num(a.w,r.element.width)*Math.abs(sx);
        r.element.height = num(a.h,r.element.height)*Math.abs(sy);
        ctx.approximate(node,'以本地图元近似设备，请复核类型、端子和状态。');
      } else {ctx.skip(node);continue;}
      r.wire = name === 'ConnectLine';
      r.links = declarations(ctx,node,name === 'ConnectLine' ? a.link : a.node_area);
      if (tails.has(name)) {
        // These symbols are drawn as open lines. Only the declared first
        // point may share a junction with an explicitly reciprocal wire.
        const links = declarations(ctx,node,a.link), first = links[0];
        r.wire = !near(r.points[0],r.points.at(-1)) && links.length === 1 && first.pin === 0 && r.links.length === 1 &&
          r.links[0].pin === 0 && first.id === r.links[0].id && first.remote === r.links[0].remote;
        if (!r.wire) {
          if (a.node_area || a.link) ctx.warn(node,'出线首端缺少一致的双重声明或位置冲突，未关联。');
          r.links = [];
        }
      }
      if (id && counts.get(id) > 1) ctx.warn(node,'旧图 ID 重复，未自动连接。');
      else if (id && /^\d{1,64}$/.test(id)) unique.set(id,r);
      records.push(r);
    }
  }
  restoreConnections(ctx,records,unique);
}
