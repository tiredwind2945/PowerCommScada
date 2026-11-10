import test from 'node:test';
import assert from 'node:assert/strict';
import {createHistorySelectionClient} from '../features/points/history-selection-client.mjs';

const policy={schemaVersion:1,onValueChange:false,onQualityChange:true,periodicMillis:60000,maximumGapMillis:null,floatDeadband:0,inputSource:'realtime'};
const response = body => ({ok:true,status:200,json:async()=>body});
test('screen references remain candidates until the user explicitly submits changes', async () => {
  const calls=[];
  const fetcher=async(url,options)=>{calls.push({url,options});return response(options.method==='PUT'
    ? {schemaVersion:1,projectId:'p',revisionId:'r',operationId:'op-1',revisionRowVersion:'5',requestSha256:'a'.repeat(64),replayed:false}
    : {schemaVersion:1,projectId:'p',revisionId:'r',revisionRowVersion:'4',selected:[],screenReferences:[{pointId:'a',type:'analog',screenIds:['main']}]});};
  const client=createHistorySelectionClient({projectId:'p',csrfToken:'token'},fetcher);
  const snapshot=await client.load('r');assert.equal(snapshot.selected.length,0);assert.equal(snapshot.screenReferences[0].pointId,'a');
  await client.save('r','4','op-1',[{pointId:'a',historyPolicy:policy}]);
  assert.deepEqual(JSON.parse(calls[1].options.body).changes,[{pointId:'a',historyPolicy:policy}]);
});
test('rejects mismatched scope, duplicate references, and invalid save receipts', async () => {
  const bodies=[{schemaVersion:1,projectId:'wrong',revisionId:'r',revisionRowVersion:'1',selected:[],screenReferences:[]},
    {schemaVersion:1,projectId:'p',revisionId:'r',revisionRowVersion:'1',selected:[],screenReferences:[{pointId:'a',type:'analog',screenIds:['s']},{pointId:'a',type:'analog',screenIds:['s']}]},
    {schemaVersion:1,projectId:'p',revisionId:'r',operationId:'wrong',revisionRowVersion:'2',requestSha256:'a'.repeat(64),replayed:false}];
  const client=createHistorySelectionClient({projectId:'p',csrfToken:'token'},async()=>response(bodies.shift()));
  await assert.rejects(client.load('r'));await assert.rejects(client.load('r'));
  await assert.rejects(client.save('r','1','op',[{pointId:'a',historyPolicy:policy}]));
});
