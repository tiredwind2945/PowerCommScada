import test from 'node:test';
import assert from 'node:assert/strict';
import {deviceControlGroups,renderDeviceControlPanel} from '../features/auxiliary/v2/device-control-panel.mjs';
const esc=value=>String(value).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('>','&gt;').replaceAll('"','&quot;');
const render=extra=>renderDeviceControlPanel({groups:deviceControlGroups([],{includeAir:true}),activeType:'air',production:true,esc,icon:()=>'',getQuality:()=>{throw new Error('Empty panels must not read device quality');},...extra});
test('every production station retains an air panel without classifying devices by name',()=>{
 assert.deepEqual(deviceControlGroups([]),[]);
 const groups=deviceControlGroups([{id:'fake-air',type:'generic',name:'空调1'},{id:'pump',type:'pump'}],{includeAir:true});
 assert.deepEqual(groups.map(group=>[group.type,group.devices.map(device=>device.id)]),[['air',[]],['pump',['pump']]]);
 const html=render({canConfigure:true,unconfiguredCount:8});
 assert.match(html,/data-station-control="air"/);
 assert.match(html,/本站 8 台环境设备/);
 assert.match(html,/data-configure-control="air"/);
 assert.doesNotMatch(html,/v2-station-control-actions|role="tab"/);
 assert.doesNotMatch(html,/data-device-control|data-equipment-run|data-equipment-adjust/);
});
test('unconfigured air panel respects configuration permission',()=>{
 const html=render({canConfigure:false});
 assert.doesNotMatch(html,/data-configure-control/);
 assert.match(html,/有设备建模权限/);
});
test('configured air retains exact device identity and unknown-result guards',()=>{
 const device={id:'air-2',type:'air',name:'<空调>',floor:1,room:'设备室',value:'停止',control:{mode:'自动'}};
 const base={groups:deviceControlGroups([device],{includeAir:true}),selectedId:'air-2',production:true,canControl:true,getQuality:()=>({valid:true}),getStatus:()=> 'normal'};
 const html=render(base);
 assert.match(html,/data-equipment-run="air-2"/);
 assert.match(html,/&lt;空调&gt;/);
 assert.match(html,/data-device="air-2"/);
 const blocked=render({...base,isBlocked:()=>true});
 assert.match(blocked,/data-pending-device="air-2"/);
 assert.doesNotMatch(blocked,/data-equipment-run=/);
 const unknown=render({...base,getQuality:()=>({valid:false})});
 assert.equal((unknown.match(/data-device-control="air-2"[^>]+disabled/g)||[]).length,3);
});
