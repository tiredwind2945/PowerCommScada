import test from 'node:test';
import assert from 'node:assert/strict';
import {auxiliaryTopology,emptyTopologyFilters,topologyToken,topologyRoleState,topologyPointIds} from '../features/auxiliary/topology.mjs';
import {renderAuxiliaryTopology} from '../features/auxiliary/topology-render.mjs';
import {auxiliaryPointBudget} from '../features/auxiliary/point-budget.mjs';
const role=(id,state='on')=>({id,isBoolean:true,configured:state!=='unconfigured',current:state==='on'||state==='off',active:state==='on'?true:state==='off'?false:null,pointId:'point-'+id});
const device=(id,profileId,extra={})=>({id,name:'同名设备',stationId:'s',module:'fire',room:'安装区域',specialized:{profileId,roles:[role('fire'),role('fault','unconfigured')],related:[],...extra}});
const c1=device('c1','fireController'),c2=device('c2','fireController');
const end=(id,controller=c1,zone='z1',state='on')=>device(id,'fireDevice',{controller:{id:controller.id,name:controller.name},circuit:'相同回路',zone:{id:zone,name:'同名防区'},roles:[{...role('fire',state),pointId:id+'-fire'},role('fault','unconfigured')]});
const directory=[c1,c2,end('a'),end('b',c2),end('off',c1,'z2','off'),end('unknown',c1,'z1','unknown'),device('pending','fireDevice',{roles:[role('fire','unconfigured')]}),device('water','fireWater',{roles:[role('powerFault','off')]}),{id:'legacy',stationId:'s',module:'fire',name:'火警主机回路 z1',room:'z1'}, {...end('elsewhere'),stationId:'other'}];
const build=(filters={},devices=directory,module='fire')=>auxiliaryTopology(devices,{stationId:'s',module,filters:{...emptyTopologyFilters(),...filters}});

test('topology isolates station and module; names do not assign legacy devices',()=>{
 const model=build();assert.equal(model.list.length,9);assert.equal(model.unclassified,1);assert.equal(model.controllerOptions.length,3);
 assert.equal(model.controllerOptions.filter(option=>option.label.includes('同名设备')).length,2);
 assert.equal(build({controller:topologyToken('controller','c1')}).scope.some(device=>device.id==='legacy'),false);
});
test('circuit identity includes controller; duplicate labels never merge',()=>{
 const model=build();assert.equal(model.circuitOptions.length,3);
 assert.deepEqual(build({circuit:topologyToken('circuit','c1','相同回路')}).scope.map(device=>device.id),['a','off','unknown']);
 assert.deepEqual(build({controller:topologyToken('controller','c2'),circuit:topologyToken('circuit','c1','相同回路')}).matches,[]);
});
test('business zones use IDs and remain separate from installation room',()=>{
 assert.equal(build().zoneOptions.length,3);
 assert.deepEqual(build({zone:topologyToken('zone','z2')}).scope.map(device=>device.id),['off']);
 assert.equal(build({zone:topologyToken('zone','z1')}).scope.some(device=>device.id==='legacy'),false);
});
test('unassigned ends exclude independent water and controller devices',()=>{
 assert.deepEqual(build({controller:topologyToken('missing')}).scope.map(device=>device.id),['pending']);
 assert.deepEqual(build({circuit:topologyToken('missing')}).scope.map(device=>device.id),['pending']);
});
test('configured unknown and unconfigured are distinct and unsupported roles excluded',()=>{
 const counts=build().summaries.find(role=>role.id==='fire');
 assert.deepEqual([counts.counts.on,counts.counts.off,counts.counts.unknown,counts.counts.unconfigured,counts.total],[4,1,1,1,7]);
 assert.equal(build({role:'fire',signalState:'unknown'}).matches[0].id,'unknown');
 assert.equal(build({role:'fire',signalState:'unconfigured'}).matches[0].id,'pending');
});
test('false current active is a confirmed off, never replaced by an unknown or truthy fallback',()=>{
 assert.equal(topologyRoleState(role('fire','off')),'off');
 assert.equal(topologyRoleState({...role('fire','on'),current:false}),'unknown');
 assert.equal(topologyRoleState({...role('fire','on'),active:undefined}),'unknown');
 assert.equal(topologyRoleState({id:'level',isBoolean:false}),null);
});
test('security online off is offline and never conflated with unknown',()=>{
 const devices=['on','off','unknown','unconfigured'].map((state,i)=>({...device('cam'+i,'camera',{roles:[role('online',state)]}),module:'security'}));
 const model=build({},devices,'security'),counts=model.summaries[0];assert.equal(counts.id,'online');assert.equal(counts.counts.off,1);assert.equal(counts.counts.unknown,1);assert.equal(counts.off,'离线');
 assert.equal(build({role:'online',signalState:'off'},devices,'security').matches[0].id,'cam1');
});
test('removed selected group and unknown role/state fail closed until reset',()=>{
 for(const filters of [{controller:'old'},{circuit:'old'},{zone:'old'},{role:'guessed'},{signalState:'invalid'}]){
  const model=build(filters);assert.equal(model.valid,false);assert.equal(model.scope.length,0);assert.equal(topologyPointIds(model,{open:true}).length,0);
 }
 const filters={controller:topologyToken('controller','c1')};assert.equal(build(filters,directory.filter(device=>device.id!=='c1')).valid,false);
 assert.equal(build().valid,true);
});
test('state filtering preserves source group and subscriptions as values change',()=>{
 const filters={...emptyTopologyFilters(),controller:topologyToken('controller','c1'),role:'fire',signalState:'on'},before=build(filters);
 const after=build(filters,directory.map(device=>device.specialized?{...device,specialized:{...device.specialized,roles:device.specialized.roles.map(role=>({...role,current:false,active:null}))}}:device));
 assert.equal(after.matches.length,0);assert.equal(before.scope.length,after.scope.length);
 assert.deepEqual(topologyPointIds(before,{filters}),topologyPointIds(after,{filters}));
 assert.equal(topologyPointIds(before).length,0);assert.ok(topologyPointIds(before,{open:true}).length>0);
});
test('preview remains unknown rather than synthesizing off counts',()=>{
 const preview=directory.map(device=>device.specialized?{...device,specialized:{...device.specialized,roles:device.specialized.roles.map(role=>({...role,current:false,active:null}))}}:device);
 const counts=build({},preview).summaries.find(role=>role.id==='fire');assert.equal(counts.counts.off,0);assert.equal(counts.counts.on,0);assert.equal(counts.counts.unknown,6);assert.equal(counts.counts.unconfigured,1);assert.equal(counts.on,'火警');assert.equal(counts.off,'无火警');
});
test('summary inputs remain complete beyond existing view budget for caller whole-set rejection',()=>{
 const devices=Array.from({length:auxiliaryPointBudget+1},(_,i)=>end('end'+i));
 assert.equal(topologyPointIds(build({},[c1,...devices]),{open:true}).length,auxiliaryPointBudget+2);
});
test('native panel escapes IDs and labels and keeps stale scope warning visible while collapsed',()=>{
 const malicious=end('x');malicious.specialized.zone={id:'z',name:'<script>alert(1)</script>'};
 const model=build({},[c1,malicious]),html=renderAuxiliaryTopology(model,{module:'fire',filters:emptyTopologyFilters(),open:true});
 assert.ok(html.includes('&lt;script&gt;'));assert.ok(!html.includes('<script>'));assert.ok(html.includes('业务分组信号汇总'));assert.ok(html.includes('火警 · 火警 · 2 台'));assert.ok(html.includes('无火警'));assert.ok(html.includes('无故障'));
 const filters={...emptyTopologyFilters(),zone:'missing'};
 assert.match(renderAuxiliaryTopology(build(filters),{module:'fire',filters}),/保持空范围/);
});
