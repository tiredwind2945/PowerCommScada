import React from 'react';
import {elementBounds} from './geometry.mjs';
import {sceneCanvasHeight} from './scene-viewport.mjs';
import {DataPanel} from './DataPanels.jsx';

const clip = (text, width, font) => {
  const letters = Array.from(text);
  const count = Math.max(1, Math.floor(width / font));
  return letters.length > count ? letters.slice(0,count-1).join('') + '…' : text;
};

export function ScenePanel({element, scene, panels, path, renderScene}) {
  const {x,y,width,height,panel,linkScreenId:id} = element;
  if (panel.type !== 'embed') return <g transform={`translate(${x} ${y})`}>
    <DataPanel element={element} scene={scene} data={panels?.data}/>
  </g>;
  const child = panels?.children?.get(id);
  const message = path.includes(id) || path.length >= 3 ? '嵌入层级无效' :
    panels?.error || panels?.issues?.get(id) || child?.error || (!panels ? '预览时读取子画面' :
      panels.waiting || !child?.ready ? '子画面待同步' : '');
  const title = element.text || child?.scene?.name || '嵌入子画面';
  const w = Math.max(220,width), h = Math.max(120,height);
  return <svg x={x} y={y} width={width} height={height} viewBox={`0 0 ${w} ${h}`} preserveAspectRatio="none"
    data-panel-kind="embed" data-panel-state={message ? 'unavailable' : 'ready'} aria-label={title}>
    <rect x={.5} y={.5} width={w-1} height={h-1} rx="6" fill="#fff" stroke="#cbd8e8"/>
    <rect x="14" y="11" width="3" height="14" rx="1.5" fill="#1867c4"/>
    <text x="24" y="22" fill="#213a5b" fontSize="14" fontWeight="600">{clip(title,w-110,14)}</text>
    <text x={w-14} y="21" textAnchor="end" fontSize="12" fill="#536b86">{panels?.live && !message ? '打开画面 ↗' : '子画面'}</text>
    <line x1="1" y1="34" x2={w-1} y2="34" stroke="#dce6f0"/>
    {message ? <text x={w/2} y={(h+34)/2} textAnchor="middle" fontSize="13" fill="#536b86">
      <title>{message}</title>{clip(message,w-24,13)}</text> :
      <svg x="2" y="36" width={w-4} height={h-38} viewBox={`0 0 ${child.scene.width} ${sceneCanvasHeight(child.scene,true)}`}
        pointerEvents="none" overflow="hidden" preserveAspectRatio="xMidYMid meet">
        {renderScene(child,[...path,id])}
      </svg>}
  </svg>;
}

// Draw over the outside edge of the real symbol. Do not repaint its physical state or data quality.
export function RuleDecoration({element, display, scene}) {
  if (!display || !(display.unknown || display.highlight || display.text)) return null;
  const box = elementBounds(element);
  const color = display.unknown ? '#64748b' : display.color;
  const label = display.unknown ? '条件未知' : display.text;
  const width = label ? Math.min(scene.width, Array.from(label).length*12+16) : 0;
  const left = Math.max(0,Math.min(box.left,scene.width-width));
  const top = box.top >= 26 ? box.top-25 : Math.max(0,Math.min(scene.height-21,box.bottom+4));
  return <g pointerEvents="none" data-display-effect={display.unknown ? 'unknown' : label ? 'label' : 'highlight'}>
    <rect x={box.left-3} y={box.top-3} width={box.width+6} height={box.height+6} rx="4" fill="none"
      strokeWidth={display.highlight ? 2.5 : 1.5} stroke={color} vectorEffect="non-scaling-stroke" strokeDasharray={display.unknown ? '4 3' : undefined}/>
    {label && <g transform={`translate(${left} ${top})`}><title>{label}</title>
      <rect width={width} height="21" rx="4" fill="#ffffff" stroke={color}/>
      <rect x="2" y="3" width="3" height="15" rx="1" fill={color}/>
      <text x="9" y="15" fontSize="12" fontWeight="600" fill="#253c55">{clip(label,width-16,12)}</text>
    </g>}
  </g>;
}
