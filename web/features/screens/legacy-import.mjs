import {createElement,createScene,validateScene} from './model.mjs';
import {decodeLegacy,parseLegacyXml} from './legacy-xml.mjs';
import {color,no,num} from './legacy-geometry.mjs';
import {convertG} from './legacy-g.mjs';
import {convertMeta} from './legacy-meta.mjs';
import {convertSvg} from './legacy-svg.mjs';

export function convertLegacy(input, destination) {
  const {text,encoding} = decodeLegacy(input);
  const root = parseLegacyXml(text);
  const scene = createScene(destination.projectId,destination.screenId,destination.name);
  const issues = [], mappings = [], names = new Set(), fidelity = new Map();
  const source = node => {
    const id = node.attrs.id || node.attrs.rno || '';
    return {index:node.index,tag:node.name,sourceId:/^[\w.\-\u4e00-\u9fff]{1,64}$/.test(id) ? id : ''};
  };
  const ctx = {
    scene,
    warn(node,reason) {
      if (issues.length >= 10000) no('转换差异过多，请分图后重试。');
      issues.push({...source(node),reason});
    },
    approximate(node,reason) {
      if (fidelity.get(node.index) !== 'placeholder') fidelity.set(node.index,'approximate');
      this.warn(node,reason);
    },
    placeholder(node,reason) {
      fidelity.set(node.index,'placeholder');
      this.warn(node,reason);
    },
    skip(node,reason = '未支持的图元或容器') {
      this.skipped++;
      this.warn(node,'跳过 · '+reason);
    },
    skipped:0,
    paint(node,value,fallback) {
      const result = color(value,fallback);
      if (result) return result;
      this.approximate(node,'颜色或渐变不能直接表示，已替换。');
      return fallback;
    },
    canvas(w,h,bg) {
      const width = num(w), height = num(h);
      if (width <= 0 || height <= 0 || width > 10000 || height > 10000) no('原图画布宽高须为正数，且各不超过 10000。');
      if (width < 100 || height < 100) this.warn(root,'小画布补白至最小边长 100。');
      Object.assign(scene,{width:Math.max(100,width),height:Math.max(100,height),background:bg && bg !== 'none' ? bg : '#ffffff'});
    },
    layer(node,name) {
      scene.drawingLayers ??= [];
      const index = scene.drawingLayers.length;
      if (index >= 64) no('原图图层超过 64 层。');
      const clipped = (name || '').replace(/[\u0000-\u001f\u007f-\u009f]/g,' ').trim().slice(0,48).trimEnd();
      const base = clipped || '图层 '+(index+1);
      let label = base;
      for (let n = 2; names.has(label);n++) label = base.slice(0,40)+' ('+n+')';
      names.add(label);
      if (label !== name) this.warn(node,'图层名称已规范化。');
      const id = index ? 'plane-'+index : 'base';
      scene.drawingLayers.push({id,name:label,hidden:false,locked:false});
      return index ? {drawingLayerId:id} : {};
    },
    add(node,kind,props) {
      const n = scene.elements.length;
      if (n >= 2000) no('转换后图元超过 2000 个，请拆分旧图。');
      const e = {...createElement(kind),layer:n,...props,id:'legacy-'+(n+1)};
      if (e.strokeWidth > 20) {e.strokeWidth = 20;this.approximate(node,'线宽限制为 20。');}
      if (e.x + e.width < 0 || e.y + e.height < 0 || e.x > scene.width || e.y > scene.height)
        this.warn(node,'图元位于画布外。');
      scene.elements.push(e);
      mappings.push({...source(node),id:e.id,kind});
      return e;
    }
  };
  let format;
  if (root.name === 'MCurveMeta') {format = 'MCurveMeta V2.14';convertMeta(root,ctx);}
  else if (root.name === 'G') {format = 'G';convertG(root,ctx);}
  else if (root.name === 'svg') {format = 'SVG';convertSvg(root,ctx);}
  else no('仅接受 MCurveMeta V2.14、G 或 SVG 画面。');
  if (!scene.elements.length) no('没有可转换的可见图元。');
  const errors = validateScene(scene);
  if (errors.length) no('转换结果无效。'+errors.slice(0,2).join('，'));
  const wires = scene.elements.filter(e => e.kind === 'wire');
  const anchors = wires.reduce((n,e) => n+Number(!!e.startAnchor)+Number(!!e.endAnchor),0);
  // A source can expand into several elements, e.g. one arrow line or a vertical label.
  // Count each source once and let the weakest fidelity apply to all of its parts.
  const sources = new Map();
  for (const [index,entry] of mappings.entries()) {
    entry.fidelity = fidelity.get(entry.index) || 'geometry';
    const element = scene.elements[index];
    if (entry.kind === 'wire') {
      entry.startAnchor = element.startAnchor ? {...element.startAnchor} : null;
      entry.endAnchor = element.endAnchor ? {...element.endAnchor} : null;
    }
    sources.set(entry.index,entry.fidelity);
  }
  const count = quality => [...sources.values()].filter(value => value === quality).length;
  const report = {schemaVersion:1,format,encoding,width:scene.width,height:scene.height,
    elements:scene.elements.length,layers:scene.drawingLayers?.length ?? 1,skipped:ctx.skipped,
    geometry:count('geometry'),approximate:count('approximate'),placeholders:count('placeholder'),
    wires:wires.length,anchors,unattached:wires.length*2-anchors,
    review:'请复核外观、图层和端子。旧图点位、控制、跳转和脚本不导入。',issues,mappings};
  return {scene,report};
}
