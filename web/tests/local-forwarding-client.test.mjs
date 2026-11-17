import test from 'node:test';
import assert from 'node:assert/strict';
import {webcrypto} from 'node:crypto';
import {createLocalForwardingClient} from '../features/forwarding/local-forward-client.mjs';
import {createDestination,createMapping} from '../features/forwarding/model.mjs';
if(!globalThis.crypto)globalThis.crypto=webcrypto;
const channel={id:'c1',name:'source',enabled:true,protocol:'iec104',address:'192.0.2.10',port:2404,commonAddress:1};
const point={id:'p1',channelId:'c1',name:'开关',enabled:true,type:'single_point',address:1,typeId:1};
const original={schemaVersion:1,channels:[channel],points:[point],destinations:[],mappings:[]};
const response=(body,status=200)=>new Response(JSON.stringify(body),{status,headers:{'Content-Type':'application/json'}});
function fixture(initial=original){let config=structuredClone(initial),generation='3';const calls=[];return {
 client:createLocalForwardingClient({projectId:'local-project',csrfToken:'csrf'},async(url,options)=>{calls.push(url);if(url.endsWith('/configuration'))return response({schemaVersion:1,ok:true,configuration:config,generation,sha256:'a'.repeat(64)});if(url.endsWith('/apply')){const body=JSON.parse(options.body);assert.equal(body.expectedGeneration,generation);config=body.configuration;generation=String(Number(generation)+1);return response({schemaVersion:1,ok:true,configurationSaved:true,runtimeState:'starting'});}throw Error(url);}),calls,getConfig:()=>config};}
test('existing editor pages local sources and applies destination and mapping through v1',async()=>{
 const f=fixture(),body=await f.client.draft();assert.equal(body.configuration.destinations.length,0);
 const sources=await f.client.sources({limit:1});assert.equal(sources.points[0].id,'p1');assert.equal(sources.nodes[0].nodeId,'local-node');
 const d=createDestination('iec104Server','local-node');Object.assign(d,{name:'test',enabled:true});d.iec104Server.port=18001;
 const m=createMapping(d,sources.points[0]);body.configuration.destinations.push(d);body.configuration.mappings.push(m);
 await f.client.save(body.configuration,'3','3','');const cfg=f.getConfig();assert.deepEqual(cfg.channels,[channel]);assert.deepEqual(cfg.points,[point]);
 assert.equal(cfg.destinations[0].port,18001);assert.equal(cfg.mappings[0].address,1);assert.equal(cfg.mappings[0].pointId,'p1');
 const again=await f.client.draft();assert.equal(again.configuration.mappings[0].sourcePointId,'p1');assert.deepEqual(f.calls,['/api/forward-local/v1/configuration','/api/forward-local/v1/apply','/api/forward-local/v1/configuration']);
});
test('paging enforces configuration version and leaves unsupported ranges unsaved',async()=>{
 const f=fixture(),body=await f.client.draft();const source=await f.client.sourcePage({revisionRowVersion:'3',pageNumber:1,pageSize:50,q:'开关'});assert.equal(source.totalCount,1);
 await assert.rejects(f.client.sourcePage({revisionRowVersion:'2'}),error=>error.status===409);
 body.configuration.iec104Ranges=[{id:'invalid'}];await assert.rejects(f.client.save(body.configuration,'3','3',''));assert.equal(f.calls.filter(url=>url.endsWith('/apply')).length,0);
});
