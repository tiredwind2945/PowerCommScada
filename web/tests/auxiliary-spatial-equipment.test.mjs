import test from 'node:test';
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {createHash} from 'node:crypto';
import {deviceModel,deviceDrawing,selectedPage} from '../features/auxiliary/spatial/device-models.mjs';

const samples={
  environment:{气象站:'',温湿度传感器3:'climate',空调内机4:'cooler',微气象:'weather',诱导风机:'jet',
    离心风机8:'blower',防爆风机2:'axial',变频风机:'axial',SF6监测主机:'gasPanel','SF₆监测2':'gas',水浸传感器:'leak'},
  water:{水泵3:'pump',水位传感器:'level','1#集水井_水位高':'float','【模拟】排水泵':'pump'},
  security:{电子围栏主机:'fencePanel',电子围栏:'fence',门禁控制器:'access',红外对射:'beam',双鉴17:'infrared',门磁探测器:'contact'},
  monitoring:{SF6密度继电器远传:'density',铁芯夹件电流远传:'core'},
  fire:{感烟探测器:'smoke'},lighting:{照明灯:'lamp'},
};
test('示意外形按模块和类型选择，不凭机房描述或相似词定位',()=>{
  for(const [module,group] of Object.entries(samples))for(const [name,expected] of Object.entries(group)){
    assert.equal(deviceModel({name:name+'_控制室风机旁',module}),expected,name);
  }
  assert.equal(deviceModel({name:'水泵1',module:'security'}),'');
  assert.equal(deviceModel({card:{type:{id:'air'}},name:'水浸传感器附近空调',module:'environment'}),'cooler');
});
test('设备模型包包含所有使用的独立着色网格，无外部资源',()=>{
  const root=new URL('../features/auxiliary/spatial/',import.meta.url);
  const bytes=readFileSync(new URL('devices.glb',root));
  assert.ok(readFileSync(new URL('equipment-kit.mjs',root),'utf8').includes(createHash('sha256').update(bytes).digest('hex')));
  assert.equal(bytes.readUInt32LE(8),bytes.length);
  const glb=JSON.parse(bytes.toString('utf8',20,20+bytes.readUInt32LE(12)));
  assert.equal(glb.buffers.length,1);
  assert.equal(glb.buffers[0].uri,undefined);
  assert.equal(glb.images,undefined);
  const names=new Set(Object.values(samples).flatMap(Object.values).filter(Boolean).map(name=>'kit_'+name));
  assert.deepEqual(new Set(glb.nodes.map(node=>node.name)),names);
  for(const node of glb.nodes){
    const parts=glb.meshes[node.mesh].primitives;
    assert.equal(parts.length,1);
    assert.ok(Number.isInteger(parts[0].attributes.COLOR_0));
  }
});
test('楼层定位仅使用同站可用图纸的设备 ID，当前图优先，未定位不得回退到其他楼层',()=>{
  const a={stationId:'s',screenId:'1F',equipmentIds:['a','b']};
  const b={...a,screenId:'2F',equipmentIds:['a']};
  const entries=[{...a,stationId:'other'},{...a,overBudget:true},b,a];
  assert.equal(deviceDrawing(entries,'s','a','1F'),a);
  assert.equal(deviceDrawing(entries,'s','b','2F'),a);
  assert.equal(deviceDrawing(entries,'s','missing','1F'),undefined);
  assert.equal(deviceDrawing(entries,'third','a'),undefined);
});
test('列表按当前顺序和实际页容量定位，手动翻页及筛选后不强行跳回',()=>{
  const rows=Array.from({length:43},(_,i)=>({id:'d'+i}));
  assert.equal(selectedPage(rows,'d32',16),2);
  assert.equal(selectedPage(rows,'d32',8),4);
  assert.equal(selectedPage(rows.reverse(),'d32',16),0);
  assert.equal(selectedPage(rows.slice(12),'d32',16),null);
  assert.equal(selectedPage(rows,'',8),null);
});
