import test from 'node:test';
import assert from 'node:assert/strict';
import {createScadaChannelClient} from '../features/channels/scada-client.mjs';
const channel = {channelId:'channel-a',nodeId:'node-1',protocolId:'iec104',role:'acquisition',enabled:false,rowVersion:'9007199254740993',iec104Client:{remoteAddress:'127.0.0.1',port:2404}};
const json = (value,status=200)=>new Response(JSON.stringify(value),{status});
const page = {schemaVersion:'1',projectId:'project-1',revisionId:'draft-1',revisionRowVersion:'9007199254740995',channels:[channel],nextAfterChannelId:null};
test('list remains scoped and keeps large decimal versions without numeric coercion',async()=>{
  let call;
  const client=createScadaChannelClient({projectId:'project-1',csrfToken:'csrf'},async(url,options)=>{call={url,options};return json(page)});
  const result=await client.list('draft-1');
  assert.equal(new URL(call.url,'http://localhost').searchParams.get('projectId'),'project-1');
  assert.equal(call.options.credentials,'same-origin');
  assert.equal(result.revisionRowVersion,'9007199254740995');
  assert.equal(result.channels[0].rowVersion,'9007199254740993');
});
test('edit sends CSRF and both independent versions, without runtime authorization flags',async()=>{
  let call;
  const client=createScadaChannelClient({projectId:'project-1',csrfToken:'csrf'},async(url,options)=>{call={url,options};return json({...channel,schemaVersion:'1',projectId:'project-1',revisionId:'draft-1'})});
  await client.save('draft-1','9007199254740995',{id:channel.channelId,nodeId:channel.nodeId,enabled:false,rowVersion:channel.rowVersion,settings:channel.iec104Client},true);
  const body=JSON.parse(call.options.body);
  assert.equal(call.options.method,'PUT');assert.equal(call.options.headers['X-CSRF-Token'],'csrf');
  assert.equal(body.expectedRevisionRowVersion,'9007199254740995');assert.equal(body.expectedChannelRowVersion,'9007199254740993');assert.equal(Object.hasOwn(body,'approved'),false);
});
test('wrong project, duplicate records, invalid cursor and numeric versions are rejected',async()=>{
  for(const invalid of [{...page,projectId:'other'},{...page,channels:[channel,channel]},{...page,nextAfterChannelId:'other'}, {...page,revisionRowVersion:3}]) {
    const client=createScadaChannelClient({projectId:'project-1'},async()=>json(invalid));
    await assert.rejects(client.list('draft-1'),{status:502});
  }
});
test('401 and 409 are preserved for session clearing and conflict recovery',async()=>{
  for(const status of [401,409]) {
    const client=createScadaChannelClient({projectId:'project-1'},async()=>json({message:'草稿已变化'},status));
    await assert.rejects(client.list('draft-1'),{status,message:'草稿已变化'});
  }
});
test('delete sends scoped dual CAS and accepts only the exact committed version',async()=>{
  let call;
  const response = {schemaVersion:'1',projectId:'project-1',revisionId:'draft-1',channelId:channel.channelId,deleted:true,revisionRowVersion:'9007199254740996'};
  const client=createScadaChannelClient({projectId:'project-1',csrfToken:'csrf'},async(url,options)=>{call={url,options};return json(response)});
  await client.remove('draft-1',page.revisionRowVersion,{id:channel.channelId,rowVersion:channel.rowVersion});
  assert.equal(call.options.method,'DELETE');
  assert.equal(call.options.headers['X-CSRF-Token'],'csrf');
  assert.deepEqual(JSON.parse(call.options.body),{schemaVersion:'1',projectId:'project-1',revisionId:'draft-1',channelId:channel.channelId,expectedRevisionRowVersion:page.revisionRowVersion,expectedChannelRowVersion:channel.rowVersion});
  for (const invalid of [{...response,projectId:'other'},{...response,deleted:false},{...response,revisionRowVersion:'9007199254740997'},{...response,revisionRowVersion:3}]) {
    const broken=createScadaChannelClient({projectId:'project-1'},async()=>json(invalid));
    await assert.rejects(broken.remove('draft-1',page.revisionRowVersion,{id:channel.channelId,rowVersion:channel.rowVersion}),{status:502});
  }
});
test('reference conflicts keep their code so the host shows the actionable reason',async()=>{
  const client=createScadaChannelClient({projectId:'project-1'},async()=>json({code:'DRAFT_CHANNEL_REFERENCED',message:'请先移除绑定'},409));
  await assert.rejects(client.remove('draft-1','1',{id:channel.channelId,rowVersion:'1'}),{status:409,code:'DRAFT_CHANNEL_REFERENCED',message:'请先移除绑定'});
});

test('MMS channel uses explicit protocol and null IEC104 settings with unchanged scoped CAS',async()=>{
  let sent;const reply={...channel,protocolId:'iec61850',iec104Client:null,schemaVersion:'1',projectId:'project-1',revisionId:'draft-1'};
  const client=createScadaChannelClient({projectId:'project-1',csrfToken:'csrf'},async(_url,options)=>{sent=JSON.parse(options.body);return json(reply)});
  const saved=await client.save('draft-1',page.revisionRowVersion,{id:channel.channelId,nodeId:channel.nodeId,protocol:'iec61850',enabled:false},false);
  assert.equal(sent.protocolId,'iec61850');assert.equal(sent.iec104Client,null);assert.equal(sent.expectedRevisionRowVersion,page.revisionRowVersion);
  assert.equal(saved.protocol,'iec61850');assert.equal(saved.settings,null);
});
