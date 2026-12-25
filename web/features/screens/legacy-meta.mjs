import {asBus,near,no,num,pathGeometry,point} from './legacy-geometry.mjs';
import {addContour,appendPoint,cubic} from './legacy-curves.mjs';

const child = (node,name) => node.children.find(c => c.name === name);
const rgb = (a,key) => ['red','green','blue'].map(c => a[key+'.'+c] ?? '0').join(',');
const frames = new Set(['MRectangle','MCircle','MEllipse','MArc','MString','MEquipment','ADVString','MImage']);
const lines = new Set(['MLine','MPolyline','MPolygon','MLinkLine','MBus']);
const dynamicFields = ['binding','oid','oidPath','oidString','oidField','oidClass','jsExpression','function','path','m_animationData'];
const dynamic = attrs => dynamicFields.some(key => attrs[key]?.trim()) || attrs.m_animationLine === '1';

function lineArrows(ctx,node,core,points,stroke,add) {
  const b = node.attrs;
  for (const [side,index] of [['Left',0],['Right',1]]) {
    const size = num(b[side+'Arrow'],0);
    if (!size && core['m_bLine'+side+'Arrow'] !== '1') continue;
    if (points.length !== 2 || near(...points)) {ctx.approximate(node,'箭头缺少明确方向，已省略。');continue;}
    const end = points[index], start = points[1-index];
    const theta = Math.atan2(end.y-start.y,end.x-start.x), cos = Math.cos(theta), sin = Math.sin(theta);
    const length = size >= 4 && size <= 32 ? size : 12;
    const degrees = Math.abs(num(b.ArrowDegree,0));
    const half = length*Math.tan((degrees >= 10 && degrees <= 60 ? degrees : 25)*Math.PI/180);
    // V2.14 extends the tip four logical units beyond the line endpoint.
    const at = (x,y) => point(end.x+cos*x-sin*y,end.y+sin*x+cos*y);
    add('polygon',{...pathGeometry([at(4,0),at(4-length,half),at(4-length,-half)],true),
      fill:stroke,stroke:'none',strokeWidth:0});
  }
}

function pointShape(ctx,node,shape,core,props,add) {
  const {name,attrs:b} = node;
  const x = num(core.x), y = num(core.y), theta = num(core.rotate,0)*Math.PI/180;
  const sin = Math.sin(theta), cos = Math.cos(theta);
  const absolute = (b.m_bAbsFlag ?? shape.attrs.m_bAbsFlag) === '1';
  let points = shape.children.filter(p => p.name === 'MPoint').map(({attrs}) => {
    const dx = num(attrs.x), dy = num(attrs.y);
    return absolute ? point(dx,dy) : point(x+cos*dx-sin*dy,y+sin*dx+cos*dy);
  });
  if (points.length > 4096) no('单条轮廓超过 4096 个顶点。');
  if (b.m_isBezier === '1' || shape.attrs.m_isBezier === '1') {
    if (shape.name !== 'MPolyline') {ctx.skip(node,'此曲线类型暂不支持');return;}
    const source = points;
    points = source.slice(0,1);
    let i = 1;
    for (;i+2 < source.length;i += 3) cubic(points,source[i],source[i+1],source[i+2]);
    for (;i < source.length;i++) appendPoint(points,source[i]);
    ctx.approximate(node,'三次曲线按轮廓采样，尾段保留直线。');
  }
  if (name === 'MBus' && points.length === 2 && !near(...points)) add('busbar',asBus(...points,props.strokeWidth));
  else {
    if (name === 'MLinkLine' || name === 'MBus') ctx.warn(node,'仅保留折线，旧节点号不能确定端子。');
    addContour(ctx,node,add,points,name === 'MPolygon');
    if (name === 'MLine') lineArrows(ctx,node,core,points,props.stroke,add);
    else if (core.m_bLineLeftArrow === '1' || core.m_bLineRightArrow === '1') ctx.approximate(node,'折线箭头未保留。');
  }
}

function label(ctx,node,box,bound,add) {
  const b = node.attrs, advanced = node.name === 'ADVString';
  const clock = advanced && [b.showDate === '1' && '日期',b.showTime === '1' && '时间'].filter(Boolean).join('');
  const text = bound || clock ? (clock || '动态文字')+'占位' : advanced ? b.textString : b.text;
  if (!text?.trim()) {ctx.skip(node,'空文字');return;}
  if (bound || clock) ctx.placeholder(node,'动态文字或时钟仅保留静态占位。');
  else ctx.approximate(node,'文字按本机字体和边框适配。');
  if (advanced) {
    // ADVString properties use the upper left corner, unlike MString.
    const scale = num(b.scale,1), rotation = num(b.rotation,box.rotation)%360;
    const width = num(b.width,box.width)*scale, height = num(b.height,box.height)*scale;
    const theta = rotation*Math.PI/180, cos = Math.cos(theta), sin = Math.sin(theta);
    const x = num(b.x,box.x+box.width/2)+(width*(cos-1)-height*sin)/2;
    const y = num(b.y,box.y+box.height/2)+(height*(cos-1)+width*sin)/2;
    add('text',{x,y,width,height,text,rotation,stroke:ctx.paint(node,b.textColor,'#000000')});
  } else if (b.font_id === '1' && !bound) {
    const chars = Array.from(text);
    if (chars.length > 512 || box.height < chars.length) no('竖排文字超过容量或高度不足。');
    const height = box.height/chars.length, theta = box.rotation*Math.PI/180;
    const width = Math.min(box.width,height*.62+8);
    for (const [i,char] of chars.entries()) {
      const delta = (i+.5)*height-box.height/2;
      add('text',{...box,width,height,text:char,x:box.x+(box.width-width)/2-Math.sin(theta)*delta,
        y:box.y+(box.height-height)/2+Math.cos(theta)*delta});
    }
  } else add('text',{...box,text});
}

function frame(ctx,node,c,bound,add) {
  const {name,attrs:b} = node;
  const width = num(c.width), height = num(c.height);
  const box = {x:num(c.x)-width/2,y:num(c.y)-height/2,width,height,rotation:num(c.rotate,0)%360};
  if (name === 'MString' || name === 'ADVString') label(ctx,node,box,bound,add);
  else if (name === 'MEquipment' || name === 'MImage') {
    const text = name === 'MEquipment' ? '设备占位' : '图片占位';
    ctx.placeholder(node,'外部图片或图符未载入，按原尺寸占位。');
    add('rectangle',{...box,text,fill:'none'});
    if (width >= 16 && height >= 12) add('text',{...box,text:width >= 44 ? text : '？'});
  } else if (name === 'MRectangle') {
    if (b.m_isRound === '1' || c.join_style === '2') {
      const ratio = Math.abs(num(b.m_fRatioX,0)) || (b.m_isRound === '1' ? .1 : 0);
      if (b.m_fRatioY !== b.m_fRatioX) ctx.approximate(node,'圆角按短边统一半径。');
      add('roundRectangle',{...box,cornerRadius:Math.min(50,ratio*100)});
    } else add('rectangle',box);
  } else {
    // Despite its name spanAngle stores the second endpoint in legacy files.
    const start = num(b.startAngle,0), end = num(b.spanAngle,0), angle = Math.abs(start-end);
    if (!angle || angle >= 360) add('ellipse',{...box,fill:'none'});
    else add('arc',{...box,fill:'none',arc:{startAngle:((-Math.min(start,end)%360)+360)%360,spanAngle:-angle}});
  }
}

// EV V2.14 stores shape centers and local coordinates. A saved connect_node
// or term_num is not evidence of which endpoint belongs to which terminal.
export function convertMeta(root,ctx) {
  const g = child(root,'g'), a = g?.attrs;
  if (root.children.length !== 1 || a?.version !== 'V2.14') no('仅支持 MCurveMeta V2.14。');
  ctx.canvas(a.logic_width,a.logic_height,a.m_bBackgroundColor === '1'
    ? ctx.paint(g,rgb(a,'m_colorBackground'),'#ffffff') : '#ffffff');
  for (const plane of g.children) {
    if (plane.name !== 'plane_list') {ctx.warn(plane,'忽略画面附加信息。');continue;}
    const header = child(plane,'MPlane'), region = child(plane,'region_obj_list');
    if (!region || !header) no('旧图缺少图层或图元列表。');
    if (header.attrs.showing === '0') {ctx.skip(plane,'隐藏层');continue;}
    const layer = ctx.layer(plane,header.attrs.plane_name);
    const shapes = [];
    for (const node of region.children) {
      const {name,attrs:b} = node;
      if (!frames.has(name) && !lines.has(name)) {ctx.skip(node);continue;}
      const shape = name === 'MEquipment' ? child(node,'MSymbol')
        : ['MBus','MLinkLine'].includes(name) ? child(node,'MPolyline') : node;
      const core = shape && child(shape,'MDrawCore'), c = core?.attrs;
      if (!core || c.visible === '0' || num(b.opacity,1) === 0) {ctx.skip(node,'隐藏或缺少绘图参数');continue;}
      if (name === 'MEquipment' && (!c.width || !c.height)) {ctx.skip(node,'旧设备缺少尺寸');continue;}
      const bound = dynamic(c) || dynamic(b) || dynamic(shape.attrs);
      if (bound) ctx.warn(node,'旧绑定和动画已移除。');
      if (name !== 'ADVString' && num(c.line_style,0)) ctx.approximate(node,'线型转换为实线。');
      if (child(core,'MFillStyle')) ctx.warn(node,'仅按静态图元的绘图颜色填充，未载入画刷资源。');
      if (['color_id.alpha','fill_color.alpha'].some(k => num(c[k],255) !== 255) || num(b.opacity,1) !== 1)
        ctx.approximate(node,'透明度已简化为不透明。');
      const props = {...layer,stroke:ctx.paint(node,rgb(c,'color_id'),'#000000'),strokeWidth:num(c.line_width,1),
        fill:c.is_fill_style === '1' ? ctx.paint(node,rgb(c,'fill_color'),'none') : 'none'};
      if (/^[1-9]\d{0,15}$/.test(c.m_iGroupID)) props.groupId = 'legacy-plane-'+plane.index+'-'+c.m_iGroupID;
      else if (c.m_iGroupID && c.m_iGroupID !== '0') ctx.warn(node,'组号无效，组内元素已展开。');
      const start = shapes.length;
      const add = (kind,geometry) => {
        if (ctx.scene.elements.length+shapes.length >= 2000) no('转换后图元超过 2000 个，请拆分旧图。');
        shapes.push({node,kind,z:num(c.z,0),fields:{...props,...geometry}});
      };
      if (lines.has(name)) pointShape(ctx,node,shape,c,props,add);
      else frame(ctx,node,c,bound,add);
      if (!props.groupId && shapes.length-start > 1)
        for (let i = start;i < shapes.length;i++) shapes[i].fields.groupId = 'legacy-item-'+node.index;
    }
    shapes.sort((a,b) => a.z-b.z);
    for (const {node,kind,fields} of shapes) ctx.add(node,kind,fields);
  }
}
