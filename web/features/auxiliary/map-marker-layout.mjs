// Screen-pixel offsets only. The small leader retains the exact saved anchor;
// neither the scene nor drag deltas are changed by icon collision avoidance.
export function mapMarkerLayout(markers,zoom,width,height){
  const placed=[],result=new Map(),gapX=68,gapY=76;
  for(const marker of [...markers].sort((a,b)=>a.key.localeCompare(b.key))){
    const x=marker.x*zoom,y=marker.y*zoom;
    let offset={dx:0,dy:0};
    search:for(let ring=0;ring<=8;ring++)for(let row=-ring;row<=ring;row++)for(let col=-ring;col<=ring;col++){
      if(Math.max(Math.abs(row),Math.abs(col))!==ring)continue;
      const dx=col*gapX,dy=row*gapY,px=x+dx,py=y+dy;
      if(px<24||py<24||px>width*zoom-24||py>height*zoom-40)continue;
      if(placed.some(p=>Math.abs(p.x-px)<gapX&&Math.abs(p.y-py)<gapY))continue;
      offset={dx,dy};break search;
    }
    result.set(marker.key,offset);placed.push({x:x+offset.dx,y:y+offset.dy});
  }
  return result;
}
