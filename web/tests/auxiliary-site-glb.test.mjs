import test from 'node:test';
import assert from 'node:assert/strict';
import {readFile} from 'node:fs/promises';
import {validateSiteGlb} from '../features/auxiliary/spatial/site-glb.mjs';

const MiB=1024*1024;
function glb(change=()=>{},length=40,{jsonSize,fileSize}={}){
  const doc={
    asset:{version:'2.0'},scenes:[{nodes:[0]}],nodes:[{mesh:0}],
    meshes:[{primitives:[{attributes:{POSITION:0},indices:1,material:0}]}],
    materials:[{pbrMetallicRoughness:{baseColorFactor:[.3,.4,.5,1]}}],
    buffers:[{byteLength:length}],
    bufferViews:[{buffer:0,byteLength:36,target:34962},{buffer:0,byteOffset:36,byteLength:3,target:34963}],
    accessors:[{bufferView:0,type:'VEC3',componentType:5126,count:3},{bufferView:1,type:'SCALAR',componentType:5121,count:3}],
  };
  const data=new ArrayBuffer(length);
  new Float32Array(data,0,9).set([0,0,0,1,0,0,0,0,1]);
  new Uint8Array(data,36,3).set([0,1,2]);
  change(doc,data);
  // Extend the binary chunk with zero padding inside the declared buffer,
  // keeping the actual triangle data small even at the upload boundary.
  if(fileSize)length=doc.buffers[0].byteLength=fileSize-28-jsonSize;
  const text=new TextEncoder().encode(JSON.stringify(doc));
  const size=jsonSize||((text.length+3)&~3);
  const bytes=new ArrayBuffer(28+size+length);
  new Uint32Array(bytes,0,5).set([0x46546c67,2,bytes.byteLength,size,0x4e4f534a]);
  new Uint8Array(bytes,20,size).fill(32).set(text);
  new Uint32Array(bytes,20+size,2).set([length,0x004e4942]);
  new Uint8Array(bytes,28+size).set(new Uint8Array(data));
  return bytes;
}

test('all seven shipped self-contained GLBs satisfy the site profile',async()=>{
  for(const name of ['overview','environment','fire','water','security','monitoring','lighting']){
    const file=new URL('../features/auxiliary/spatial/'+name+'/Scene.glb',import.meta.url);
    const bytes=await readFile(file);
    assert.doesNotThrow(()=>validateSiteGlb(bytes.buffer.slice(bytes.byteOffset,bytes.byteOffset+bytes.byteLength)),name);
  }
});

test('one GLB scene supports TRS, matrices, interleaved attributes and reused meshes',()=>{
  validateSiteGlb(glb());
  validateSiteGlb(glb((d,data)=>{
    d.nodes=[{translation:[1,2,3],scale:[1,2,1],rotation:[0,0,0,1],children:[1,2]},
      {mesh:0},{mesh:0,matrix:[1,0,0,0,0,1,0,0,0,0,1,0,2,1,0,1]}];
    d.bufferViews=[{buffer:0,byteStride:24,byteLength:72}];
    d.accessors=[d.accessors[0],{...d.accessors[0],byteOffset:12}];
    d.meshes[0].primitives=[{attributes:{POSITION:0,NORMAL:1}}];
    new Float32Array(data).set([0,0,0,0,1,0,1,0,0,0,1,0,0,0,1,0,1,0]);
  },72));
});

test('file, chunk and version limits are checked before parsing geometry',()=>{
  for(const [offset,value] of [[0,0],[1,1],[2,8],[3,2*MiB+4],[4,0]]){
    const bytes=glb();
    new Uint32Array(bytes)[offset]=value;
    assert.throws(()=>validateSiteGlb(bytes),/GLB/);
  }
  const bytes=glb();
  new DataView(bytes).setUint32(bytes.byteLength-44,0,true);
  assert.throws(()=>validateSiteGlb(bytes),/二进制/);
  validateSiteGlb(glb(undefined,40,{jsonSize:2*MiB,fileSize:100*MiB}));
  assert.throws(()=>validateSiteGlb(glb(undefined,40,{jsonSize:2*MiB+4})),/2 MiB/);
  assert.throws(()=>validateSiteGlb(new ArrayBuffer(100*MiB+1)),/100 MiB/);
  assert.throws(()=>validateSiteGlb(glb(d=>{d.asset.version='1.0';})),/GLB/);
  assert.throws(()=>validateSiteGlb(glb((d,data)=>{d.buffers[0].byteLength=39;new Uint8Array(data)[39]=1;})),/填充/);
});

test('rejects resource loading, extra extensions and non-static content at any supported level',()=>{
  for(const change of [
    d=>{d.buffers[0].uri='mesh.bin';},d=>{d.buffers[0].uri='data:application/octet-stream;base64,AA==';},
    d=>{d.images=[{bufferView:0,mimeType:'image/png'}];},d=>{d.textures=[{source:0}];},
    d=>{d.materials[0].pbrMetallicRoughness.baseColorTexture={index:0};},
    d=>{d.extensionsUsed=['KHR_lights_punctual'];},d=>{d.nodes[0].extensions={EXT_mesh_gpu_instancing:{}};},
    d=>{d.materials[0].extensions={KHR_materials_emissive_strength:{emissiveStrength:1}};},
    d=>{d.extensionsUsed=['KHR_materials_emissive_strength'];d.materials[0].extensions={KHR_materials_emissive_strength:{emissiveStrength:101}};},
    d=>{d.nodes[0].extras={name:'label'};},d=>{d.animations=[];},d=>{d.nodes[0].skin=0;},
    d=>{d.meshes[0].primitives[0].targets=[];},d=>{d.meshes[0].primitives[0].mode=1;},
    d=>{d.accessors[0].sparse={count:3};},
  ])assert.throws(()=>validateSiteGlb(glb(change)),Error);
});

test('rejects invalid transforms, tree topology, read ranges and actual binary values',()=>{
  for(const change of [
    d=>{d.nodes[0].rotation=[1,1,1,1];},d=>{d.nodes[0].scale=[1,0,1];},
    d=>{d.nodes[0].children=[0];},d=>{d.scenes[0].nodes=[0,0];},d=>{d.nodes.push({mesh:0});},
    d=>{d.nodes=Array.from({length:33},(_,i)=>i===32?{mesh:0}:{children:[i+1]});},
    d=>{d.bufferViews[0].byteLength=35;},d=>{d.bufferViews[0].byteStride=16;},
    d=>{d.accessors[0].byteOffset=1;},d=>{d.accessors[0].count=4000001;},
    d=>{d.accessors[0].min=[0,2,0];d.accessors[0].max=[1,1,1];},
    d=>{d.accessors[1].count=2;},d=>{d.accessors[1].componentType=5126;},
    (d,data)=>{new Uint8Array(data)[38]=3;},(d,data)=>{new Float32Array(data)[3]=NaN;},
    (d,data)=>{new Float32Array(data)[3]=1e7;},
  ])assert.throws(()=>validateSiteGlb(glb(change)),Error);
});

test('mesh reuse counts against vertex, triangle and primitive limits independently',()=>{
  function instances(d,n){
    d.nodes=Array.from({length:n},()=>({mesh:0}));
    d.scenes[0].nodes=d.nodes.map((_,i)=>i);
  }
  const vertices=n=>glb(d=>{
    instances(d,n);
    d.accessors[0].count=249999;
    d.bufferViews[0].byteLength=249999*12;
    d.bufferViews[1].byteOffset=249999*12;
  },249999*12+4);
  validateSiteGlb(vertices(16));
  assert.throws(()=>validateSiteGlb(vertices(17)),/400 万顶点/);
  const triangles=n=>glb(d=>{
    instances(d,n);
    d.accessors[1].count=d.bufferViews[1].byteLength=300000;
  },300036);
  validateSiteGlb(triangles(20));
  assert.throws(()=>validateSiteGlb(triangles(21)),/200 万个三角形/);
  const primitives=n=>glb(d=>{
    instances(d,n);
    d.meshes[0].primitives.push(d.meshes[0].primitives[0]);
  });
  validateSiteGlb(primitives(1024));
  assert.throws(()=>validateSiteGlb(primitives(1025)),/2048 个图元/);
});
