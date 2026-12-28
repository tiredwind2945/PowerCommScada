// Accept a closed, texture-free subset of glTF before GLTFLoader can allocate
// buffers or ask a loader for a URL. Keep the limits in step with the server.
const maxBytes=100*1024*1024,maxEntries=2048,maxAccessors=8192;
const maxVertices=4000000,maxTriangles=2000000;
const strength='KHR_materials_emissive_strength';
const integer=(v,min,max)=>Number.isSafeInteger(v)&&v>=min&&v<=max;
const finite=v=>Number.isFinite(v)&&Math.abs(v)<=1e6;
const unit=v=>Number.isFinite(v)&&v>=0&&v<=1;
const vector=(v,n,valid=finite)=>Array.isArray(v)&&v.length===n&&v.every(valid);
const optional=(v,valid)=>v===undefined||valid(v);
const string=v=>typeof v==='string';
function check(ok,message='GLB 结构或数据无效。'){
  if(!ok)throw Error(message);
}
function fields(value,names){
  const allowed=names.split(' ');
  check(value&&typeof value==='object'&&!Array.isArray(value)&&Object.keys(value).every(k=>allowed.includes(k)),
    '现场模型仅支持静态三角形和无贴图材质，不能使用外部资源或附加扩展。');
  check(optional(value.name,string));
}
function list(items,max,min=0){
  check(Array.isArray(items)&&items.length>=min&&items.length<=max,'GLB 清单缺失或数量超限。');
  return items;
}
function at(items,index){
  check(integer(index,0,items.length-1),'GLB 数据引用越界。');
  return items[index];
}

function unpack(bytes){
  check(bytes instanceof ArrayBuffer&&bytes.byteLength>=32&&bytes.byteLength<=maxBytes,'请使用不超过 100 MiB 的 GLB 2.0 文件。');
  const data=new DataView(bytes),word=i=>data.getUint32(i,true);
  check(word(0)===0x46546c67&&word(4)===2&&word(8)===bytes.byteLength,'GLB 文件头或版本不正确。');
  const size=word(12),bin=20+size;
  check(word(16)===0x4e4f534a&&size%4===0&&size<=2*1024*1024&&bin+8<=bytes.byteLength,'GLB 的 JSON 块无效或超过 2 MiB。');
  const length=word(bin);
  check(word(bin+4)===0x004e4942&&length%4===0&&bin+8+length===bytes.byteLength,'GLB 只能包含一个内嵌二进制块。');
  let doc;
  try{doc=JSON.parse(new TextDecoder('utf-8',{fatal:true}).decode(new Uint8Array(bytes,20,size)));}
  catch{throw Error('GLB 的 JSON 块无法解析。');}
  fields(doc,'asset extensionsUsed extensionsRequired scene scenes nodes buffers bufferViews accessors meshes materials');
  fields(doc.asset,'version minVersion generator copyright');
  check(doc.asset.version==='2.0'&&optional(doc.asset.minVersion,v=>v==='2.0')&&
    optional(doc.asset.generator,string)&&optional(doc.asset.copyright,string));
  const [buffer]=list(doc.buffers,1,1);
  fields(buffer,'byteLength name');
  check(integer(buffer.byteLength,1,length)&&length-buffer.byteLength<4,'GLB 内嵌数据长度不符。');
  for(let i=buffer.byteLength;i<length;i++)check(data.getUint8(bin+8+i)===0,'GLB 二进制块填充无效。');
  return {doc,data:new DataView(bytes,bin+8,buffer.byteLength)};
}

function validateMaterials({extensionsUsed=[],extensionsRequired=[],materials=[]}){
  check(list(extensionsUsed,1).every(key=>key===strength)&&list(extensionsRequired,1).every(key=>extensionsUsed.includes(key)),
    'GLB 仅允许自发光强度扩展。');
  for(const m of list(materials,128)){
    fields(m,'name pbrMetallicRoughness emissiveFactor doubleSided alphaMode alphaCutoff extensions');
    check(optional(m.doubleSided,v=>typeof v==='boolean')&&optional(m.alphaMode,v=>['OPAQUE','MASK','BLEND'].includes(v))&&
      optional(m.alphaCutoff,unit)&&optional(m.emissiveFactor,v=>vector(v,3,unit)));
    const p=m.pbrMetallicRoughness;
    if(p!==undefined){
      fields(p,'baseColorFactor metallicFactor roughnessFactor');
      check(optional(p.baseColorFactor,v=>vector(v,4,unit))&&optional(p.metallicFactor,unit)&&optional(p.roughnessFactor,unit));
    }
    if(m.extensions!==undefined){
      fields(m.extensions,strength);
      const e=m.extensions[strength];
      fields(e,'emissiveStrength');
      check(extensionsUsed.includes(strength)&&optional(e.emissiveStrength,v=>Number.isFinite(v)&&v>=0&&v<=100));
    }
  }
}

function readAccessors({bufferViews,accessors},data){
  let total=0;
  for(const v of list(bufferViews,maxAccessors,1)){
    fields(v,'name buffer byteOffset byteLength byteStride target');
    const {byteOffset:start=0,byteLength:length}=v;
    check(v.buffer===0&&integer(start,0,data.byteLength)&&integer(length,1,data.byteLength-start)&&total+length<=maxBytes,
      'GLB 数据视图越界或总量超过 100 MiB。');
    total+=length;
    check(optional(v.byteStride,n=>integer(n,4,252)&&n%4===0)&&optional(v.target,n=>n===34962||n===34963));
  }
  return list(accessors,maxAccessors,1).map(a=>{
    fields(a,'name bufferView byteOffset componentType count type min max normalized');
    const v=at(bufferViews,a.bufferView);
    const {byteOffset:base=0,byteLength:length,byteStride,target}=v;
    const {byteOffset:offset=0,type,componentType:kind,count}=a;
    const index=type==='SCALAR',width=kind===5121?1:kind===5123?2:4;
    check(index?[5121,5123,5125].includes(kind)&&byteStride===undefined:kind===5126&&['VEC2','VEC3','VEC4'].includes(type));
    check(optional(target,n=>n===(index?34963:34962))&&optional(a.normalized,v=>v===false));
    const size=index?1:Number(type[3]),item=width*size,stride=byteStride??item;
    const validBound=index?n=>integer(n,0,maxVertices-1):finite;
    check(optional(a.min,v=>vector(v,size,validBound))&&optional(a.max,v=>vector(v,size,validBound)));
    if(a.min&&a.max)check(a.min.every((n,i)=>n<=a.max[i]),'GLB 数据上下界无效。');
    check(integer(offset,0,length)&&offset%width===0&&base%width===0&&integer(count,1,index?maxTriangles*3:maxVertices)&&
      stride>=item&&offset+(count-1)*stride+item<=length,'GLB 顶点或索引数据越界。');
    if(stride!==item)check(offset%stride+item<=stride&&offset-offset%stride+count*stride<=length);
    return {type,count,size,width,start:base+offset,stride};
  });
}

function meshSizes({meshes,materials=[]},accessors){
  return list(meshes,maxEntries,1).map(mesh=>{
    fields(mesh,'name primitives');
    let vertices=0,triangles=0;
    for(const p of list(mesh.primitives,maxEntries,1)){
      fields(p,'attributes indices material mode');
      check(optional(p.mode,v=>v===4),'现场模型仅支持三角形图元。');
      if(p.material!==undefined)at(materials,p.material);
      fields(p.attributes,'POSITION NORMAL TEXCOORD_0 TEXCOORD_1 COLOR_0');
      const position=at(accessors,p.attributes.POSITION);
      for(const [key,id] of Object.entries(p.attributes)){
        const a=at(accessors,id);
        const matches=key==='COLOR_0'?a.size===3||a.size===4:a.size===(key.startsWith('TEXCOORD_')?2:3);
        check(matches&&a.count===position.count,'GLB 顶点属性不匹配。');
        a.used=true;
      }
      let count=position.count;
      if(p.indices!==undefined){
        const a=at(accessors,p.indices);
        check(a.type==='SCALAR');
        a.used=true;
        a.limit=Math.min(a.limit??Infinity,position.count);
        count=a.count;
      }
      check(count%3===0,'GLB 三角形顶点数量不完整。');
      vertices+=position.count;
      triangles+=count/3;
    }
    return {vertices,triangles,primitives:mesh.primitives.length};
  });
}

function validateTree({scene=0,scenes,nodes},sizes){
  check(scene===0);
  const [root]=list(scenes,1,1);
  fields(root,'name nodes');
  list(nodes,maxEntries,1);
  const visited=new Set(),meshes=new Set();
  let vertices=0,triangles=0,primitives=0;
  function visit(id,depth){
    check(depth<=32&&!visited.has(id),'GLB 场景树重复引用节点或深度超过 32 层。');
    visited.add(id);
    const node=at(nodes,id);
    fields(node,'name mesh children matrix translation rotation scale');
    const {matrix,translation,rotation,scale,mesh,children=[]}=node;
    if(matrix!==undefined){
      check(translation===undefined&&rotation===undefined&&scale===undefined&&vector(matrix,16)&&matrix[15]===1&&
        [0,4,8].every(i=>matrix[i+3]===0&&Math.hypot(matrix[i],matrix[i+1],matrix[i+2])>0));
    }else{
      check(optional(translation,v=>vector(v,3))&&optional(scale,v=>vector(v,3)&&v.every(n=>n!==0))&&
        optional(rotation,v=>vector(v,4)&&Math.abs(Math.hypot(...v)-1)<=.001),'GLB 节点变换无效。');
    }
    if(mesh!==undefined){
      const size=at(sizes,mesh);
      meshes.add(mesh);
      primitives+=size.primitives;vertices+=size.vertices;triangles+=size.triangles;
      check(primitives<=maxEntries&&vertices<=maxVertices&&triangles<=maxTriangles,'GLB 超过 2048 个图元、400 万顶点或 200 万个三角形。');
    }
    for(const child of list(children,maxEntries))visit(child,depth+1);
  }
  for(const id of list(root.nodes,maxEntries,1))visit(id,1);
  check(visited.size===nodes.length&&meshes.size===sizes.length,'GLB 含有场景外节点或网格。');
}

function layout(bytes){
  const {doc,data}=unpack(bytes);
  validateMaterials(doc);
  const accessors=readAccessors(doc,data);
  validateTree(doc,meshSizes(doc,accessors));
  for(const a of accessors)check(a.used,'GLB 含有未引用的数据访问器。');
  return {data,accessors};
}

export function validateSiteGlb(bytes){
  const {data,accessors}=layout(bytes);
  // Scan binary values only after charging every mesh instance. A shared
  // index accessor must fit the smallest position array referencing it.
  for(const {start,count,stride,type,width,size,limit} of accessors){
    for(let i=0,p=start;i<count;i++,p+=stride){
      if(type==='SCALAR'){
        const index=width===1?data.getUint8(p):width===2?data.getUint16(p,true):data.getUint32(p,true);
        check(index<limit,'GLB 三角形索引越界。');
      }else for(let k=0;k<size;k++)check(finite(data.getFloat32(p+4*k,true)),'GLB 的顶点数据超出允许范围。');
    }
  }
}

// siteBytes registers only the exact buffer returned by inspection after
// matching the manifest digest. Never use a filename, digest or byte count as
// evidence that a different buffer was inspected. The weak set owns no bytes.
const inspected=new WeakSet();
export function verifiedSiteGlb(bytes){
  inspected.add(bytes);
  return bytes;
}
export function validateSiteViewport(bytes){
  if(inspected.has(bytes))layout(bytes);
  else validateSiteGlb(bytes);
}
