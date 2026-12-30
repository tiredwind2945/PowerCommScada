import test from 'node:test';
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {createHash} from 'node:crypto';
import {sceneCaption,sceneGroups,sceneModel} from '../features/auxiliary/spatial/scene-placements.mjs';

const samples=[
  ['monitoring','SF6密度继电器远传_进线PTSF6表计','relay'],
  ['security','双鉴37_控制室南门','dual'],
  ['security','门禁1_控制室','reader'],
  ['environment','空调内机3_10kV开关室','indoor'],
  ['water','水泵3_电缆层西北角2#集水井','sump'],
  ['lighting','照明灯5(应急)_10kV开关室','emergency'],
];
test('新增外形是独立的内置 Blender 网格，设备身份不依赖名称',()=>{
  for(const [module,name,expected] of samples){
    assert.equal(sceneModel({module,name}),expected);
    assert.equal(sceneModel({module,name,spatialStale:true}),'');
    assert.equal(sceneModel({module,name,spatialInstanceId:'fixed'}),'');
  }
  assert.equal(sceneModel({module:'security',name:'门禁控制器1'}),'access');
  assert.equal(sceneModel({module:'water',name:'【模拟】排水泵'}),'pump');
  assert.equal(sceneModel({module:'water',name:'双鉴37_控制室南门'}),'');
  const root=new URL('../features/auxiliary/spatial/',import.meta.url);
  const bytes=readFileSync(new URL('scene-kit.glb',root));
  assert.ok(readFileSync(new URL('equipment-kit.mjs',root),'utf8').includes(createHash('sha256').update(bytes).digest('hex')));
  assert.equal(bytes.readUInt32LE(8),bytes.length);
  const glb=JSON.parse(bytes.toString('utf8',20,20+bytes.readUInt32LE(12)));
  assert.equal(glb.buffers.length,1);
  assert.equal(glb.buffers[0].uri,undefined);
  assert.equal(glb.images,undefined);
  assert.deepEqual(new Set(glb.nodes.map(n=>n.name)),new Set(['kit_support',...samples.map(s=>'kit_'+s[2])]));
  for(const node of glb.nodes){
    const parts=glb.meshes[node.mesh].primitives;
    assert.equal(parts.length,1);
    assert.ok(Number.isInteger(parts[0].attributes.COLOR_0));
  }
});
test('区域、回路和模拟设备分组稳定，切换顺序不丢失同名设备或混入手工模型',()=>{
  const locationContext={source:'directory',key:'room-a',path:'B1 / 配电室'};
  const items=Array.from({length:37},(_,i)=>({device:{id:'id'+i,name:'温湿度1',locationContext},model:'climate'}));
  items.push({device:{id:'other',name:'温湿度2',locationContext:{...locationContext,key:'room-b'}},model:'climate'},
    {device:{id:'sim',name:'【模拟】温湿度3',locationContext},model:'climate'},
    {device:{id:'manual',name:'温湿度4'},instanceId:'temperature_humidity'},
    ...['线路','PT'].map(id=>({device:{id,name:'SF6密度继电器远传_进线'+id+'SF6表计'},model:'relay'})));
  const groups=sceneGroups(items);
  assert.equal(groups[0].key,'manual');
  assert.deepEqual(groups,sceneGroups([...items].reverse()));
  assert.ok(groups.every(g=>g.items.length>0&&g.items.length<=6));
  assert.equal(new Set(groups.flatMap(g=>g.items.map(item=>item.device.id))).size,items.length);
  assert.equal(groups.find(g=>g.label.startsWith('进线')).items.length,2);
  assert.equal(groups.find(g=>g.key==='simulated'||g.label==='模拟设备').items.length,1);
  assert.equal(groups.find(g=>g.items.some(item=>item.device.id==='other')).items.length,1);
});
test('同名回路保留不同尾号，密度继电器保留间隔和测量位置',()=>{
  assert.equal(sceneCaption({name:'照明灯3_10kV开关室西侧2'}),'照明3 · 西侧2');
  assert.equal(sceneCaption({name:'SF6密度继电器远传_备1母线SF6表计'}),'备1母线');
  assert.equal(sceneCaption({name:'2#集水井_电缆层西北角_水位高'}),'2#集水井 · 水位高');
});
