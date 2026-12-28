// A label in the cut-out of an L-shaped room belongs to another space.
export function insideRoom([x,y],points){
  let odd=false;
  for(let i=0,j=points.length-1;i<points.length;j=i++){
    const [a,b]=points[i],[c,d]=points[j];
    if((b>y)!==(d>y)&&x<a+(c-a)*(y-b)/(d-b))odd=!odd;
  }
  return odd;
}

// If a concave room has no interior label, use the widest interior span
// along a horizontal cut between vertices instead of a point in its cut-out.
export function roomAnchor(points,box,label){
  const [l,t,r,b]=box,center=[(l+r)/2,(t+b)/2];
  if(insideRoom(center,points))return center;
  if(label)return label;
  const levels=[...new Set(points.map(point=>point[1]))].sort((a,b)=>a-b);
  const middle=Math.floor(levels.length/2),y=(levels[middle-1]+levels[middle])/2;
  const xs=[];
  for(let i=0,j=points.length-1;i<points.length;j=i++){
    const [a,b]=points[i],[c,d]=points[j];
    if((b>y)!==(d>y))xs.push(a+(c-a)*(y-b)/(d-b));
  }
  xs.sort((a,b)=>a-b);
  let widest=0,anchor=points[0];
  for(let i=1;i<xs.length;i+=2){
    const width=xs[i]-xs[i-1];
    if(width>widest){widest=width;anchor=[xs[i-1]+width/2,y];}
  }
  return anchor;
}
