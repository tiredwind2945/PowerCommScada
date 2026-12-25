export const point = (x,y) => ({x,y});
export const near = (a,b) => Math.hypot(a.x-b.x,a.y-b.y) < 1e-5;
export const no = message => {throw new Error(message);};

export function num(raw,fallback) {
  if (raw === undefined && fallback !== undefined) return fallback;
  const text = String(raw).trim();
  if (!/^[+-]?(?:\d+\.?\d*|\.\d+)(?:e[+-]?\d{1,3})?(?:px)?$/i.test(text)) no('坐标或尺寸无效。');
  const value = parseFloat(text);
  if (!Number.isFinite(value) || Math.abs(value) > 100000) no('坐标或尺寸超出范围。');
  return value;
}
export function list(raw) {
  if (!raw || raw.length > 16384) no('缺少坐标序列或序列过长。');
  return raw.trim().split(/[\s,]+/).map(x => num(x));
}
export function pairs(raw) {
  const values = list(raw);
  if (values.length % 2) no('坐标未成对。');
  return Array.from({length:values.length/2},(_,i) => point(values[i*2],values[i*2+1]));
}
export function pathGeometry(points,closed = false) {
  if (closed && points.length && near(points[0],points.at(-1))) points = points.slice(0,-1);
  if (points.length < (closed ? 3 : 2) || points.length > (closed ? 64 : 128))
    no(closed ? '多边形需要 3～64 个顶点。' : '折线需要 2～128 个顶点。');
  const xs = points.map(p => p.x), ys = points.map(p => p.y);
  const x = Math.min(...xs), y = Math.min(...ys);
  return {x,y,width:Math.max(1,Math.max(...xs)-x),height:Math.max(1,Math.max(...ys)-y),
    points:points.map(p => point(p.x-x,p.y-y))};
}
export function asBus(a,b,strokeWidth) {
  const width = Math.hypot(b.y-a.y,b.x-a.x), height = Math.max(5,strokeWidth);
  return {x:(a.x+b.x-width)/2,y:(a.y+b.y-height)/2,width,height,
    rotation:Math.atan2(b.y-a.y,b.x-a.x)*180/Math.PI};
}
const names = new Map(Object.entries({none:'none',black:'#000000',white:'#ffffff',red:'#ff0000',blue:'#0000ff',
  green:'#008000',yellow:'#ffff00',gray:'#808080',grey:'#808080',orange:'#ffa500',cyan:'#00ffff',magenta:'#ff00ff'}));
export function color(raw,fallback) {
  if (raw === undefined) return fallback;
  const s = raw.trim().toLowerCase();
  if (names.has(s)) return names.get(s);
  if (/^#[0-9a-f]{6}$/.test(s)) return s;
  if (/^#[0-9a-f]{3}$/.test(s)) return '#'+[...s.slice(1)].map(x => x+x).join('');
  const rgb = /^rgb\(([^()]*)\)$/.exec(s)?.[1] ?? s;
  const parts = /^\d{1,3}$/.test(rgb) ? [rgb,rgb,rgb] : rgb.split(',');
  if (parts.length === 3 && parts.every(c => /^\d{1,3}$/.test(c.trim()) && Number(c) <= 255))
    return '#'+parts.map(c => Number(c).toString(16).padStart(2,'0')).join('');
  return null;
}
export function textBox(text,x,y,size,align = 'start') {
  const units = Array.from(text).reduce((s,c) => s+(c.charCodeAt(0)>255 ? 1 : .62),0);
  const width = Math.ceil(units*size+10), height = Math.ceil(size/.62);
  return {x:x-(align === 'middle' ? width/2 : align === 'end' ? width-4 : 4),y:y-height/2,width,height,text};
}
