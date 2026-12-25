import {near,no,pathGeometry,point} from './legacy-geometry.mjs';

const limit = 4096;
const midpoint = (p,q) => point((p.x+q.x)/2,(p.y+q.y)/2);
function deviation(p,a,b) {
  const x = b.x-a.x, y = b.y-a.y, length2 = x*x+y*y;
  const t = length2 ? Math.min(1,Math.max(0,((p.x-a.x)*x+(p.y-a.y)*y)/length2)) : 0;
  return Math.hypot(p.x-a.x-x*t,p.y-a.y-y*t);
}
export function appendPoint(points,p) {
  if (points.length >= limit) no('单条轮廓展开后超过 4096 个顶点。');
  points.push(p);
}

// Split at t=.5 until both controls are close to the chord. Bound recursion
// independently of the requested tolerance and the source transform.
export function cubic(points,b,c,d,tolerance = .4,depth = 0) {
  const a = points.at(-1);
  if (depth === 10 || Math.max(deviation(b,a,d),deviation(c,a,d)) <= tolerance) {
    appendPoint(points,d);
    return;
  }
  const ab = midpoint(a,b), bc = midpoint(b,c), cd = midpoint(c,d);
  const left = midpoint(ab,bc), right = midpoint(bc,cd);
  cubic(points,ab,left,midpoint(left,right),tolerance,depth+1);
  cubic(points,right,cd,d,tolerance,depth+1);
}

// Convert SVG endpoint arcs into an ellipse in local coordinates. Preserve the
// original endpoint exactly so following relative commands do not drift.
function arc(points,rx,ry,degrees,large,sweep,end,tolerance) {
  const start = points.at(-1);
  if (near(start,end)) return;
  if (!rx || !ry) {appendPoint(points,end);return;}
  const phi = degrees*Math.PI/180, cos = Math.cos(phi), sin = Math.sin(phi);
  const x = (start.x-end.x)/2, y = (start.y-end.y)/2;
  const u = cos*x+sin*y, v = -sin*x+cos*y;
  const stretch = Math.max(1,Math.hypot(u/rx,v/ry));
  rx *= stretch;
  ry *= stretch;
  const squared = (u/rx)**2+(v/ry)**2;
  const k = (large === sweep ? -1 : 1)*Math.sqrt(Math.max(0,1/squared-1));
  const cx = k*rx*v/ry, cy = -k*ry*u/rx;
  const angle = Math.atan2((v-cy)/ry,(u-cx)/rx);
  let span = Math.atan2((-v-cy)/ry,(-u-cx)/rx)-angle;
  if (sweep && span < 0) span += 2*Math.PI;
  if (!sweep && span > 0) span -= 2*Math.PI;
  const step = Math.min(Math.PI/4,2*Math.acos(Math.max(-1,1-tolerance/Math.max(rx,ry))));
  const count = Math.ceil(Math.abs(span)/step);
  if (!Number.isFinite(count) || count > limit) no('椭圆弧展开超出容量。');
  for (let i = 1;i < count;i++) {
    const t = angle+span*i/count, dx = cx+rx*Math.cos(t), dy = cy+ry*Math.sin(t);
    appendPoint(points,point((start.x+end.x)/2+cos*dx-sin*dy,(start.y+end.y)/2+sin*dx+cos*dy));
  }
  appendPoint(points,end);
}

// Retain the most distant corner in each remaining gap, up to the Scene v1
// polygon budget. Open paths can be split without removing any vertices.
function reducedPolygon(points) {
  const chosen = [0,points.length-1];
  while (chosen.length < 64) {
    let distance = -1, index, insertAt;
    for (let i = 1;i < chosen.length;i++) {
      const first = chosen[i-1], last = chosen[i];
      for (let j = first+1;j < last;j++) {
        const next = deviation(points[j],points[first],points[last]);
        if (next > distance) {distance = next;index = j;insertAt = i;}
      }
    }
    chosen.splice(insertAt,0,index);
  }
  return chosen.map(i => points[i]);
}
export function addContour(ctx,node,add,points,closed) {
  if (points.length > limit) no('单条轮廓超过 4096 个顶点。');
  if (closed) {
    if (points.length > 1 && near(points[0],points.at(-1))) points = points.slice(0,-1);
    if (points.length > 64) {
      ctx.approximate(node,'多边形保留主要转角，缩减至 64 个顶点。');
      points = reducedPolygon(points);
    }
    add('polygon',pathGeometry(points,true));
    return;
  }
  if (points.length < 2) no('折线至少需要两个顶点。');
  if (points.length > 128) ctx.warn(node,'长折线分段保留全部顶点。');
  for (let i = 0;i < points.length-1;i += 127)
    add('wire',pathGeometry(points.slice(i,i+128)));
}

const counts = {M:2,L:2,V:1,H:1,C:6,S:4,Q:4,T:2,A:7,Z:0};
const reflect = (p,c) => c ? point(2*p.x-c.x,2*p.y-c.y) : p;
const control = (p,c) => point((p.x+2*c.x)/3,(p.y+2*c.y)/3);

export function svgPaths(d,scale) {
  if (!d || d.length > 65536) return null;
  const token = /[\s,]*([mMlLhHvVzZcCsSqQtTaA]|[+-]?(?:\d+\.?\d*|\.\d+)(?:[eE][+-]?\d{1,3})?)/y;
  const tokens = [];
  let i = 0;
  while (i < d.length) {
    token.lastIndex = i;
    const match = token.exec(d);
    if (!match) return null;
    const value = match[1];
    if (/^[a-z]$/i.test(value)) tokens.push(value);
    else {
      if (!(Math.abs(+value) <= 100000)) no('SVG 路径坐标超出范围。');
      tokens.push(+value);
    }
    i = token.lastIndex;
  }
  const paths = [], tolerance = .4/scale;
  let current = point(0,0), cmd = '', path, lastCubic, lastQuad, total = 0;
  i = 0;
  while (i < tokens.length) {
    if (typeof tokens[i] === 'string') cmd = tokens[i++];
    const op = cmd.toUpperCase(), relative = op !== cmd;
    if (!cmd || !path && op !== 'M') return null;
    const values = tokens.slice(i,i+counts[op]);
    if (values.length !== counts[op] || !values.every(Number.isFinite)) return null;
    i += values.length;
    const at = j => point(values[j]+(relative ? current.x : 0),values[j+1]+(relative ? current.y : 0));
    const [a,b,angle,large,sweep] = values;
    let c, q;
    if (op === 'Z') {
      path.closed = true;
      current = path.points[0];
      cmd = '';
    } else if (op === 'M') {
      current = at(0);
      path = {points:[current],closed:false};
      paths.push(path);
      cmd = relative ? 'l' : 'L';
      total++;
    } else {
      if (path.closed) {path = {points:[current],closed:false};paths.push(path);total++;}
      const points = path.points, before = points.length;
      if (op === 'C' || op === 'S') {
        const first = op === 'C' ? at(0) : reflect(current,lastCubic);
        c = at(values.length-4);
        cubic(points,first,c,at(values.length-2),tolerance);
      } else if (op === 'Q' || op === 'T') {
        const end = at(values.length-2);
        q = op === 'Q' ? at(0) : reflect(current,lastQuad);
        cubic(points,control(current,q),control(end,q),end,tolerance);
      } else if (op === 'A') {
        if (a < 0 || b < 0 || ![0,1].includes(large) || ![0,1].includes(sweep)) return null;
        arc(points,a,b,angle,large,sweep,at(5),tolerance);
      } else if (op === 'H') appendPoint(points,point(a+(relative ? current.x : 0),current.y));
      else if (op === 'V') appendPoint(points,point(current.x,a+(relative ? current.y : 0)));
      else appendPoint(points,at(0));
      if (c || q || op === 'A') path.curved = true;
      current = points.at(-1);
      total += points.length-before;
    }
    lastCubic = c;
    lastQuad = q;
    if (paths.length > 2000 || total > 16384) no('SVG 路径展开超出容量。');
  }
  return paths;
}
