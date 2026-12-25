import {addContour,svgPaths} from './legacy-curves.mjs';
import {color,list,no,num,pairs,point,textBox} from './legacy-geometry.mjs';

// Editable geometry only. Never instantiate a source <svg> or evaluate CSS.
const identity = [1,0,0,1,0,0];
function multiply([a,b,c,d,e,f],[x,y,u,v,h,k]) {
  return [a*x+c*y,b*x+d*y,a*u+c*v,b*u+d*v,a*h+c*k+e,b*h+d*k+f];
}
function transform(matrix,text) {
  if (!text) return matrix;
  const item = /[\s,]*([a-zA-Z]+)\s*\(([^()]*)\)/y;
  let i = 0;
  while (i < text.length) {
    item.lastIndex = i;
    const result = item.exec(text);
    if (!result) return null;
    const [,command,args] = result;
    const values = list(args), [x,y,z] = values;
    if (command === 'matrix' && values.length === 6) matrix = multiply(matrix,values);
    else if (command === 'translate' && values.length <= 2) matrix = multiply(matrix,[1,0,0,1,x,y ?? 0]);
    else if (command === 'scale' && values.length <= 2) matrix = multiply(matrix,[x,0,0,y ?? x,0,0]);
    else if (command === 'rotate' && [1,3].includes(values.length)) {
      const c = Math.cos(x*Math.PI/180), s = Math.sin(x*Math.PI/180), cx = y || 0, cy = z || 0;
      matrix = multiply(matrix,[c,s,-s,c,cx*(1-c)+cy*s,cy*(1-c)-cx*s]);
    } else return null;
    i = item.lastIndex;
  }
  return matrix;
}

// Import only literal paint declarations from single-class rules. No selectors,
// external styles, variables, or CSS are passed on to the browser for execution.
function classRules(text) {
  if (!text || text.length > 16384) return null;
  const rule = /\s*\.([a-zA-Z_][\w-]{0,63})\s*\{([^{}]+)\}\s*/y;
  const result = new Map();
  let pos = 0;
  while (pos < text.length) {
    rule.lastIndex = pos;
    const match = rule.exec(text);
    if (!match) return null;
    const [,name,body] = match, style = result.get(name) || {};
    for (const field of body.split(';')) {
      if (!field.trim()) continue;
      const pair = /^\s*(fill|stroke|stroke-width)\s*:\s*([^:;]+)$/.exec(field);
      if (!pair) return null;
      const [,key,raw] = pair;
      if (key === 'stroke-width' ? !/^\d+(?:\.\d+)?(?:px)?$/.test(raw.trim()) : !color(raw)) return null;
      style[key] = raw.trim();
    }
    result.set(name,style);
    pos = rule.lastIndex;
  }
  return result;
}

function linearGradient(node) {
  const a = node.attrs;
  if (node.name !== 'linearGradient' || !a.id || node.children.length !== 2 ||
    a.gradientTransform || a.href || a['xlink:href'] || a.gradientUnits && a.gradientUnits !== 'objectBoundingBox') return;
  const unit = raw => ({'0':0,'0%':0,'1':1,'100%':1})[raw];
  const x = unit(a.x1 ?? '0'), y = unit(a.y1 ?? '0'), dx = unit(a.x2 ?? '1')-x, dy = unit(a.y2 ?? '0')-y;
  if (![dx,dy].every(Number.isFinite) || !dx && !dy || dx*dy < 0) return;
  const colors = node.children.map(({name,attrs:s},index) =>
    name === 'stop' && unit(s.offset) === index && !s.style && (s['stop-opacity'] ?? '1') === '1'
      ? color(s['stop-color'],'#000000') : null);
  if (colors.some(value => !value || value === 'none')) return;
  if (dx < 0 || dy < 0) colors.reverse();
  return {direction:!dx ? 'vertical' : !dy ? 'horizontal' : 'diagonal',from:colors[0],to:colors[1]};
}

function paints(root) {
  const classes = new Map(), gradients = new Map(), handled = new Set();
  for (const node of root.children) {
    if (node.name === 'style') {
      const rules = classRules(node.text);
      if (!rules) continue;
      for (const [name,style] of rules) classes.set(name,{...classes.get(name),...style});
      handled.add(node);
    } else if (node.name === 'defs') {
      let supported = true;
      for (const item of node.children) {
        const gradient = linearGradient(item), id = item.attrs.id;
        if (!gradient) {supported = false;continue;}
        gradients.set(id,gradients.has(id) ? null : gradient);
      }
      if (supported) handled.add(node);
    }
  }
  return {classes,gradients,handled};
}

const styleKeys = new Set(['stroke','stroke-width','fill','font-size','text-anchor','visibility','display',
  'opacity','stroke-opacity','fill-opacity']);
const transparent = value => /^(?:0+(?:\.0*)?|\.0+)%?$/.test(value);
function visit(ctx,node,parent,style,group,palette) {
  const {name,attrs:a} = node;
  if (['title','desc','metadata'].includes(name) || palette.handled.has(node)) return;
  const local = {...style};
  for (const k of styleKeys) if (a[k] !== undefined) local[k] = a[k];
  const rule = palette.classes.get(a.class);
  if (rule) Object.assign(local,rule);
  let unsupportedStyle = !!(a.class && !rule || a['stroke-dasharray'] || a.filter || a['clip-path']);
  for (const entry of (a.style || '').split(';')) {
    if (!entry.trim()) continue;
    const [raw,value] = entry.split(':');
    if (styleKeys.has(raw.trim()) && value) local[raw.trim()] = value.trim();
    else unsupportedStyle = true;
  }
  if (['hidden','collapse'].includes(local.visibility) || local.display === 'none' || transparent(local.opacity)) {
    ctx.skip(node,'隐藏对象');return;
  }
  if (['opacity','stroke-opacity','fill-opacity'].some(k => local[k] && !transparent(local[k]) && local[k] !== '1'))
    ctx.approximate(node,'半透明色转换为不透明色。');
  if (unsupportedStyle) ctx.approximate(node,'省略了样式表或特效。');
  const matrix = transform(parent,a.transform?.trim());
  if (!matrix) {ctx.skip(node,'无法表示的变换');return;}
  if (name === 'g' || name === 'svg' && node.index === 1) {
    const id = group || (name === 'g' ? 'group-'+node.index : '');
    for (const c of node.children) visit(ctx,c,matrix,local,id,palette);
    return;
  }
  if (!['rect','circle','ellipse','text','line','polygon','polyline','path'].includes(name)) {
    ctx.skip(node,'未支持的 SVG 图元、资源或样式');return;
  }
  const [u,v,r,s,tx,ty] = matrix;
  const toScene = ({x,y}) => point(x*u+y*r+tx,x*v+y*s+ty);
  const sx = Math.hypot(u,v), sy = Math.hypot(r,s);
  if (![sx,sy].every(n => n > 0 && Number.isFinite(n))) no('SVG 缩放无效。');
  const paint = transparent(local['fill-opacity']) ? 'none' : local.fill;
  const gradient = palette.gradients.get(/^url\(\s*#([\w.-]{1,64})\s*\)$/.exec(paint)?.[1]);
  const stroke = transparent(local['stroke-opacity']) ? 'none' : ctx.paint(node,local.stroke,'none');
  const fill = gradient?.from ?? ctx.paint(node,paint ?? '#000000','none');
  const strokeWidth = stroke === 'none' ? 0 : num(local['stroke-width'],1)*Math.sqrt(sx*sy);
  let groupId = group;
  const add = (kind,geometry) => {
    const surface = ['polygon','rectangle','roundRectangle','ellipse'].includes(kind);
    if (gradient && (!surface || kind === 'polygon' && (v || r) || u*s-v*r < 0))
      ctx.approximate(node,'渐变方向或填色在此图元上需复核。');
    return ctx.add(node,kind,{stroke,fill,strokeWidth,...(groupId && {groupId}),
      ...(surface && gradient && {fillGradient:gradient}),...geometry});
  };
  if (['path','line','polygon','polyline'].includes(name)) {
    const paths = name === 'path' ? svgPaths(a.d?.trim(),Math.max(sx,sy)) : [{closed:name === 'polygon',points:name === 'line'
      ? [point(num(a.x1,0),num(a.y1,0)),point(num(a.x2,0),num(a.y2,0))] : pairs(a.points)}];
    if (!paths?.length) {ctx.skip(node,'路径为空或命令、参数无效');return;}
    if (!groupId && (paths.length > 1 || paths[0].points.length > 128)) groupId = 'legacy-item-'+node.index;
    if (paths.length > 1 && fill !== 'none') ctx.approximate(node,'复合路径已拆分，需复核孔洞和填充。');
    if (paths.some(path => path.curved)) ctx.approximate(node,'曲线按轮廓采样为可编辑顶点。');
    for (const path of paths) {
      const points = path.points.map(toScene);
      if (points.length < 2) {ctx.skip(node,'空路径');continue;}
      const closed = path.closed && points.length >= 3;
      if (!closed && fill !== 'none' && points.length > 2) ctx.approximate(node,'未闭合路径仅保留描边。');
      if (!closed && stroke === 'none') {ctx.skip(node,'无可见描边的开放路径');continue;}
      addContour(ctx,node,add,points,closed);
    }
    return;
  }
  if (Math.abs(u*r+v*s) > 1e-6*sx*sy || u*s-v*r < 0 && name === 'text') {
    ctx.skip(node,'斜切或镜像文字无法保留');return;
  }
  const rotation = Math.atan2(v,u)*180/Math.PI;
  function box(x,y,width,height) {
    const center = toScene(point(x+width/2,y+height/2));
    return {x:center.x-width*sx/2,y:center.y-height*sy/2,width:width*sx,height:height*sy,rotation};
  }
  const x = num(a.x,0), y = num(a.y,0);
  if (name === 'text') {
    const text = node.text.trim();
    if (!text || node.children.length) {ctx.skip(node,'空白或复杂排版文字');return;}
    const size = num(local['font-size'],16);
    const bounds = textBox(text,x,y-size*.35,size,local['text-anchor']);
    ctx.approximate(node,'文字按本机字体和边框适配。');
    add('text',{...box(bounds.x,bounds.y,bounds.width,bounds.height),text,stroke:fill === 'none' ? stroke : fill});
  } else if (name === 'rect') {
    const w = num(a.width), h = num(a.height), radius = num(a.rx ?? a.ry,0);
    if (radius > 0) add('roundRectangle',{...box(x,y,w,h),cornerRadius:Math.min(50,radius/Math.min(w,h)*100)});
    else add('rectangle',box(x,y,w,h));
  } else {
    const rx = num(a.r ?? a.rx), ry = num(a.r ?? a.ry);
    add('ellipse',box(num(a.cx,0)-rx,num(a.cy,0)-ry,rx*2,ry*2));
  }
}

export function convertSvg(root,ctx) {
  const a = root.attrs;
  const bounds = a.viewBox ? list(a.viewBox) : [0,0,num(a.width),num(a.height)];
  if (bounds.length !== 4) no('SVG viewBox 需要四个数。');
  const [x,y,w,h] = bounds;
  ctx.canvas(w,h);
  visit(ctx,root,[...identity.slice(0,4),-x,-y],{},'',paints(root));
}
