// 28 bytes of headers, 4104 bytes of JSON, 2,550,000 interleaved vertices
// and 1,937,789 indexed triangles. Only the JSON padding varies at the edge.
export function largeSiteGlb(delta=0){
  if(![-4,0,4].includes(delta))throw Error('Expected a four-byte GLB boundary case');
  const vertices=2550000,triangles=1937789,stride=32;
  const vertexBytes=vertices*stride,indexBytes=triangles*12;
  const jsonBytes=4104+delta,start=28+jsonBytes;
  const glb=new ArrayBuffer(start+vertexBytes+indexBytes);
  const data=new Float32Array(glb,start,vertices*8);
  const indices=new Uint32Array(glb,start+vertexBytes,triangles*3);
  let vertex=0,index=0,min=Infinity,max=-Infinity;
  function write(x,z){
    const y=.6*Math.sin(.8*x)+.8*Math.sin(.6*z);
    const nx=-.48*Math.cos(.8*x),nz=-.48*Math.cos(.6*z),unit=1/Math.sqrt(1+nx*nx+nz*nz);
    const p=vertex++*8;
    data[p]=x;data[p+1]=y;data[p+2]=z;
    data[p+3]=nx*unit;data[p+4]=unit;data[p+5]=nz*unit;
    data[p+6]=(x+17)/34;data[p+7]=(z+15)/30;
    min=Math.min(min,data[p+1]);max=Math.max(max,data[p+1]);
  }
  // Surface strips have shared edges and explicit seams. Every vertex is
  // referenced. Leave one triangular corner at the end for an odd face count.
  for(let row=0;row<750;row++){
    const count=row<645?1292:1291,seams=1700-count-1;
    const z=-15+row/25;
    for(let col=0;col<=count;col++){
      const x=34*col/count-17;
      write(x,z);write(x,z+.04);
      if(!col)continue;
      const a=vertex-4;
      if(index+3<indices.length){
        indices[index++]=a;indices[index++]=a+1;indices[index++]=a+2;
      }
      indices[index++]=a+1;indices[index++]=a+3;indices[index++]=a+2;
      if(col<=seams){write(x,z);write(x,z+.04);}
    }
  }
  if(vertex!==vertices||index!==indices.length)throw Error('Invalid site fixture geometry');
  const doc={
    asset:{version:'2.0'},scene:0,scenes:[{nodes:[0]}],nodes:[{mesh:0}],
    meshes:[{primitives:[{attributes:{POSITION:0,NORMAL:1,TEXCOORD_0:2},indices:3,material:0}]}],
    materials:[{doubleSided:true,pbrMetallicRoughness:{baseColorFactor:[.21,.63,.82,1],metallicFactor:.06,roughnessFactor:.78}}],
    buffers:[{byteLength:vertexBytes+indexBytes}],
    bufferViews:[{buffer:0,byteStride:stride,byteLength:vertexBytes,target:34962},
      {buffer:0,byteOffset:vertexBytes,byteLength:indexBytes,target:34963}],
    accessors:[
      {bufferView:0,componentType:5126,count:vertices,type:'VEC3',min:[-17,min,-15],max:[17,max,15]},
      {bufferView:0,componentType:5126,count:vertices,byteOffset:12,type:'VEC3'},
      {bufferView:0,componentType:5126,count:vertices,byteOffset:24,type:'VEC2'},
      {bufferView:1,componentType:5125,count:indices.length,type:'SCALAR',min:[0],max:[vertices-1]},
    ],
  };
  new Uint32Array(glb,0,5).set([0x46546c67,2,glb.byteLength,jsonBytes,0x4e4f534a]);
  new Uint8Array(glb,20,jsonBytes).fill(32).set(new TextEncoder().encode(JSON.stringify(doc)));
  new Uint32Array(glb,start-8,2).set([vertexBytes+indexBytes,0x004e4942]);
  return glb;
}
