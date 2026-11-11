// A deliberately narrow, offline detector for the overlapping circles used
// by the existing transformer templates. It does not infer wiring.
export function findTransformerSymbols({data, width, height}) {
  if (!Number.isInteger(width) || !Number.isInteger(height) || width < 20 || height < 20 || width > 1024 || height > 1024 || data?.length !== width * height * 4) throw new Error('图片尺寸无法用于离线识别。');
  const ink = new Uint8Array(width * height);
  const colored = new Uint8Array(width * height);
  for (let i=0;i<ink.length;i++) {
    const a=data[i*4+3]/255;
    const r=data[i*4],g=data[i*4+1],b=data[i*4+2];
    const light=(r*.299+g*.587+b*.114)*a+255*(1-a);
    ink[i]=light<150?1:0;
    colored[i]=a>.5&&((r>g*1.2&&r>b*1.1&&r>95)||(g>r*1.15&&g>b*1.08&&g>70))?1:0;
  }
  // A one-pixel neighbourhood accommodates antialiasing and small rotations.
  const near=(x,y)=>{x=Math.round(x);y=Math.round(y);for(let dy=-1;dy<=1;dy++)for(let dx=-1;dx<=1;dx++){const xx=x+dx,yy=y+dy;if(xx>=0&&xx<width&&yy>=0&&yy<height&&ink[yy*width+xx])return true;}return false;};
  const tooDense=(x,y,r)=>{let dark=0,total=0;for(let yy=Math.round(y-r*1.4);yy<=y+r*1.4;yy+=2)for(let xx=Math.round(x-r*1.4);xx<=x+r*1.4;xx+=2){if(xx>=0&&xx<width&&yy>=0&&yy<height){dark+=ink[yy*width+xx];total++;}}return dark/total>.52;};
  const offsets=Array.from({length:24},(_,i)=>[Math.cos(i*Math.PI/12),Math.sin(i*Math.PI/12)]);
  // Some photographed monitoring screens draw the two lower windings side by
  // side and use color for the upper circle. Look for the lower pair together
  // with colored switch marks, without assigning meaning to their colors.
  const colorNear=(x,y)=>{x=Math.round(x);y=Math.round(y);for(let dy=-3;dy<=3;dy++)for(let dx=-3;dx<=3;dx++){const xx=x+dx,yy=y+dy;if(xx>=0&&xx<width&&yy>=0&&yy<height&&colored[yy*width+xx])return true;}return false;};
  const photoCandidates=[];
  for(let radius=8;radius<=16;radius++)for(let y=35;y<height-50;y+=2)for(let x=35;x<width-35;x+=2){
    if(!colorNear(x-radius*.8,y+radius*2.4)||!colorNear(x+radius*.8,y+radius*2.4))continue;
    if(!near(x-radius*1.8,y)||!near(x+radius*1.8,y)||!near(x-radius*.8,y-radius))continue;
    let hits=0;for(const cx of [x-radius*.8,x+radius*.8])for(const [dx,dy] of offsets)if(near(cx+dx*radius,y+dy*radius))hits++;
    if(hits<46)continue;
    let dark=0,total=0;for(let yy=y-radius;yy<=y+radius;yy+=2)for(let xx=x-radius*1.8;xx<=x+radius*1.8;xx+=2){dark+=ink[yy*width+Math.round(xx)];total++;}
    if(dark/total>=.6)continue;
    photoCandidates.push({x,y,radius,score:hits/48,variant:'dual'});
    if(photoCandidates.length>4000)throw new Error('图片内容过于复杂，请裁剪后重试。');
  }
  photoCandidates.sort((a,b)=>b.score-a.score||a.radius-b.radius);
  const photoFound=[];
  for(const c of photoCandidates){if(photoFound.some(p=>Math.abs(p.x-c.x)<Math.max(p.radius,c.radius)*2.2&&Math.abs(p.y-c.y)<Math.max(p.radius,c.radius)*2))continue;photoFound.push(c);}
  const arrange=found=>{
    found.sort((a,b)=>a.y-b.y||a.x-b.x);
    const rows=[];
    for(const c of found){let row=rows.find(r=>Math.abs(r.y-c.y)<Math.max(r.radius,c.radius)*4);if(!row){row={y:c.y,radius:c.radius,items:[]};rows.push(row);}row.items.push(c);}
    return rows.flatMap(row=>row.items.sort((a,b)=>a.x-b.x));
  };
  if(photoFound.length>=3)return arrange(photoFound);
  const candidates=[];
  for(let radius=5;radius<=20;radius+=2){
    const offset=radius*.55, margin=Math.ceil(radius+offset+2);
    for(let y=margin;y<height-margin;y+=2)for(let x=margin;x<width-margin;x+=2){
      if(!near(x-radius,y-offset)||!near(x+radius,y-offset)||!near(x-radius,y+offset)||!near(x+radius,y+offset))continue;
      let hits=0;
      for(const [dx,dy] of offsets){if(near(x+dx*radius,y-offset+dy*radius))hits++;if(near(x+dx*radius,y+offset+dy*radius))hits++;}
      if(hits<43)continue;
      // Reject solid blocks: the outer corners of a symbol should be empty.
      let outside=0;for(const dx of [-1,1])for(const dy of [-1,1])if(near(x+dx*radius*1.35,y+dy*(radius+offset)*1.2))outside++;
      if(outside>1||tooDense(x,y,radius))continue;
      candidates.push({x,y,radius,score:hits/48,variant:'single'});
      if(candidates.length>20000)throw new Error('图片内容过于复杂，请裁剪后重试。');
    }
  }
  // Three-winding transformer: one upper circle and two lower circles.
  for(let radius=5;radius<=18;radius++){
    const margin=Math.ceil(radius*2.1+2);
    for(let y=margin;y<height-margin;y+=2)for(let x=margin;x<width-margin;x+=2){
      const centers=[[x,y-radius*.8],[x-radius*.8,y+radius*.65],[x+radius*.8,y+radius*.65]];
      if(!near(x,y-radius*1.8)||!near(x-radius*1.8,y+radius*.65)||!near(x+radius*1.8,y+radius*.65))continue;
      let hits=0;
      for(const [cx,cy] of centers)for(const [dx,dy] of offsets)if(near(cx+dx*radius,cy+dy*radius))hits++;
      if(hits<65)continue;
      let outside=0;for(const dx of [-1,1])for(const dy of [-1,1])if(near(x+dx*radius*2.2,y+dy*radius*2.2))outside++;
      if(outside>1||tooDense(x,y,radius))continue;
      candidates.push({x,y,radius,score:hits/72,variant:'dual'});
      if(candidates.length>20000)throw new Error('图片内容过于复杂，请裁剪后重试。');
    }
  }
  candidates.sort((a,b)=>b.score-a.score||a.radius-b.radius);
  const found=[];
  for(const c of candidates){if(found.some(p=>Math.abs(p.x-c.x)<Math.max(p.radius,c.radius)*1.4&&Math.abs(p.y-c.y)<Math.max(p.radius,c.radius)*2))continue;found.push(c);}
  return arrange(found);
}

export function collectorRowsFromSymbols(symbols) {
  if (!Array.isArray(symbols) || symbols.length<1 || symbols.length>32) throw new Error('请先识别或添加 1 至 32 台装置。');
  let previousY=null, line=0;
  return symbols.map((s,i)=>{
    if(previousY===null||Math.abs(s.y-previousY)>Math.max(s.radius,1)*4){line++;previousY=s.y;}
    return {key:`device-${i+1}`,code:`设备${i+1}`,codeNeedsConfirmation:true,line:`线路${line}`,branchBox:'',equipmentId:'',variant:s.variant==='dual'?'dual':'single',bindings:{},notApplicable:[]};
  });
}
