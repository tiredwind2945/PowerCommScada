import test from 'node:test';
import assert from 'node:assert/strict';
import React from 'react';
import {renderToStaticMarkup} from 'react-dom/server';
import {build} from 'esbuild';
import {createRequire} from 'node:module';
import {mkdtemp,writeFile,rm} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {pathToFileURL} from 'node:url';
import {mapMarkerLayout} from '../features/auxiliary/map-marker-layout.mjs';
import {equipmentMapAssets} from '../features/auxiliary/equipment-map-assets.mjs';
const require=createRequire(import.meta.url),directory=await mkdtemp(join(tmpdir(),'pc-map-marker-'));
let Marker,Status;
try{
 const result=await build({stdin:{contents:"export {AuxiliaryMapMarker} from './AuxiliaryMapMarker.jsx'; export {MapDeviceStatus} from './MapDeviceStatus.jsx';",resolveDir:new URL('../features/auxiliary/',import.meta.url).pathname,loader:'jsx'},bundle:true,write:false,format:'esm',platform:'node',loader:{'.css':'empty'},plugins:[{name:'shared-react',setup(builder){builder.onResolve({filter:/^react(?:-dom)?$/},args=>({path:pathToFileURL(require.resolve(args.path)).href,external:true}));builder.onLoad({filter:/native-assets\.mjs$/},()=>({contents:"export const auxiliaryAsset=name=>'/assets/'+name;",loader:'js'}));}}]});
 const file=join(directory,'marker.mjs');await writeFile(file,result.outputFiles[0].text);({AuxiliaryMapMarker:Marker,MapDeviceStatus:Status}=await import(pathToFileURL(file).href));
}finally{await rm(directory,{recursive:true,force:true});}
const device={name:'烟感1',code:'SD01'},marker={key:'a',equipmentId:'a',placementStatus:'provisional',memberCount:1},view={visualId:'smoke',icon:'fire',tone:'offline',status:'数据未知',readings:[],fields:[],code:'SD01'};
const render=props=>renderToStaticMarkup(React.createElement(Marker,{marker,device,view,x:50,y:50,...props}));
test('markers show equipment-specific symbols, preserve unknown status and expose name/code to keyboard users',()=>{
 const html=render({});assert.match(html,/data-device-symbol="smoke"/);assert.match(html,/plan-marker offline/);assert.match(html,/aria-label="烟感1，SD01，数据未知，临时位置待调整"/);assert.doesNotMatch(html,/data-room-group|marker-group-count/);
 for(const type of ['sensor','water','manual','infrared','pump','level','sf6','gas','pd','heat','oil','firePanel','fence'])assert.match(render({view:{...view,visualId:type}}),new RegExp('data-device-symbol="'+type+'"'));
 assert.match(render({view:{...view,visualId:'generic',icon:'devices'}}),/src="\/assets\/devices.svg"/);
 assert.match(render({marker:{...marker,memberCount:3,groupLabel:'烟感',alarmCount:1}}),/data-room-group="true"/);
});
test('shared device artwork uses the original asset at every status, with business status on the button',()=>{
 for(const [visualId,path] of Object.entries(equipmentMapAssets)){
  for(const tone of ['normal','warning','danger','offline']){
   const html=render({view:{...view,visualId,tone}});
   assert.ok(html.includes(`src="/assets/${path}"`));
   assert.match(html,/data-asset-source="powercommassets"/);
   assert.ok(html.includes(`plan-marker ${tone}`));
   assert.doesNotMatch(html,/class="icon"/);
  }
 }
 const fallback=render({view:{...view,visualId:'manual'}});
 assert.match(fallback,/data-device-symbol="manual"/);assert.doesNotMatch(fallback,/data-asset-source/);
});
test('nearby equipment stays selectable through stable display offsets without altering saved anchors',()=>{
 const markers=[{key:'b',x:210,y:200},{key:'a',x:200,y:200},{key:'c',x:400,y:300}],before=structuredClone(markers);
 for(const zoom of [0.3,1,2]){
  const offsets=mapMarkerLayout(markers,zoom,800,500),a=offsets.get('a'),b=offsets.get('b');
  assert.ok(Math.abs((200-210)*zoom+a.dx-b.dx)>=58||Math.abs(a.dy-b.dy)>=58);
  assert.deepEqual(offsets,mapMarkerLayout([...markers].reverse(),zoom,800,500));
  const html=render({offset:b});assert.match(html,/marker-leader/);assert.match(html,/calc\(50% \+/);
 }
 assert.deepEqual(markers,before);
});

test('status cards show actual fields and source time, while groups show member states without representative measurements',()=>{
 const actual=renderToStaticMarkup(React.createElement(Status,{marker,device:{...device,room:'育仁变 / 控制室',locationContext:{source:'directory',label:'控制室'},sourceTime:'2026-11-26 16:20:00'},view:{...view,status:'数据有效',tone:'normal',fields:[{label:'温度',value:'23.6℃'},{label:'湿度',value:'56%'}]}}));
 for(const value of ['设备状态','数据有效','23.6℃','56%','控制室','2026-11-26 16:20:00'])assert.ok(actual.includes(value));
 const grouped=renderToStaticMarkup(React.createElement(Status,{marker:{...marker,memberCount:2,groupLabel:'控制室传感器',alarmCount:1,members:[{device:{id:'a',name:'传感器1'},view:{tone:'warning',status:'温度越限'}},{device:{id:'b',name:'传感器2'},view:{tone:'offline',status:'数据未知'}}]},device,view:{...view,fields:[{label:'温度',value:'23.6℃'}]}}));
 for(const value of ['2 台设备','1 台告警','传感器1','温度越限','传感器2','数据未知'])assert.ok(grouped.includes(value));
 assert.ok(!grouped.includes('23.6℃'));
 assert.doesNotMatch(render({}),/pc-tooltip-anchor|title=/);
});

test('status location uses the current room, never the station path or a source-position bucket',()=>{
 const card=(locationContext,extra={})=>renderToStaticMarkup(React.createElement(Status,{marker:{...marker,roomName:'图纸位置',...extra},device:{...device,room:'育仁变 / 一层 / 控制室',locationContext},view}));
 assert.match(card({source:'directory',label:'控制室'}),/位置：控制室/);
 assert.doesNotMatch(card({source:'directory',label:'控制室'}),/育仁变|一层|图纸位置/);
 assert.match(card({source:'directory',label:'控制室'},{room:{name:'消防设备室'}}),/位置：消防设备室/);
 assert.match(card({source:'name',label:'控制室'}),/位置：控制室（待核对）/);
 assert.match(card({source:'unknown',label:'区域待配置'}),/位置：未分配房间/);
 assert.match(card(undefined),/位置：未分配房间/);
});
