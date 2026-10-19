import test from 'node:test';import assert from 'node:assert/strict';
import {validateShelving,validateState,createRule} from '../features/alarms/model.mjs';
import {createAlarmClient} from '../features/alarms/client.mjs';
import {createCurrentReminder} from '../features/alarms/reminder.mjs';
const shelf=()=>({occurrenceId:'o',operationId:'id',operatorId:'user',reason:'现场检修',time:{seconds:'100',nanos:0},until:{seconds:'1000',nanos:0}});
const record=()=>({rule:{...createRule('p','r'),nodeId:'n',ruleId:'rule',pointId:'point',bindingId:'b',channelId:'c'},state:{rowVersion:'2',active:true,acknowledged:false,synchronized:true,indeterminate:false,occurrenceId:'o'}});
test('shelving validates identity reason and bounded expiry without boolean coercion',()=>{
 assert.equal(validateShelving(shelf()),true);for(const x of [{reason:''},{reason:'x'.repeat(513)},{reason:'\x00'},{until:{seconds:'99',nanos:0}},{until:{seconds:'86501',nanos:0}}])assert.equal(validateShelving({...shelf(),...x}),false);
 assert.equal(validateState({...record().state,shelving:shelf(),shelvingActive:true}),true);assert.equal(validateState({...record().state,shelvingActive:'false'}),false);
});
test('shelving submits CAS and CSRF and checks occurrence and duration in response',async()=>{
 let sent;const item=record();item.state.shelving=shelf();item.state.shelvingActive=true;
 const client=createAlarmClient({projectId:'p',csrfToken:'csrf'},async(url,options)=>{assert.equal(url,'/api/v1/alarms/shelve');assert.equal(options.headers['X-CSRF-Token'],'csrf');sent=JSON.parse(options.body);return {ok:true,status:200,json:async()=>({schemaVersion:1,projectId:'p',configRevision:'r',record:item})};});
 await client.shelve('rule','o','id','1',900,'现场检修');assert.equal(sent.expectedRowVersion,'1');assert.equal(sent.durationSeconds,900);
 await assert.rejects(client.shelve('rule','o','id','1',0,'现场检修'),error=>error.status===502);
});
test('current reminder requires consecutive current observations and never treats history as a notification stream',()=>{
 const reminder=createCurrentReminder(),item=record();assert.equal(reminder.observe([item],0).sound,false);assert.equal(reminder.observe([item],5000).sound,true);assert.equal(reminder.observe([item],10000).sound,false);assert.equal(reminder.observe([item],35000).sound,true);
 for(const changed of [{shelvingActive:true},{synchronized:false},{indeterminate:true},{acknowledged:true},{active:false}]){reminder.reset();const suppressed={...item,state:{...item.state,...changed}};assert.equal(reminder.observe([suppressed],0).count,0);assert.equal(reminder.observe([suppressed],5000).sound,false);}
 reminder.reset();reminder.observe([item],0);const other={...item,state:{...item.state,occurrenceId:'new'}};assert.equal(reminder.observe([other],5000).sound,false);
 reminder.reset();assert.equal(reminder.observe([item],10000).sound,false);
 assert.equal(reminder.observe([item],15000).sound,true);assert.equal(reminder.observe([item],10000).sound,false);
 reminder.reset();reminder.observe([item],0);
 assert.equal(reminder.observe([{...item,rule:{...item.rule,projectId:'other'}}],5000).sound,false);
});
test('rule maintenance uses v2, scope identity and current reminder suppression across occurrences',async()=>{
 const item=record();item.state.occurrenceId='new-occurrence';item.state.shelving={...shelf(),scope:'rule',occurrenceId:'rule'};item.state.shelvingActive=true;
 assert.equal(validateShelving(item.state.shelving),true);assert.equal(validateShelving({...item.state.shelving,scope:'global'}),false);
 let sent;const client=createAlarmClient({projectId:'p',csrfToken:'csrf'},async(url,options)=>{assert.equal(url,'/api/v2/alarms/shelve');sent=JSON.parse(options.body);return {ok:true,status:200,json:async()=>({schemaVersion:1,projectId:'p',configRevision:'r',record:item})};});
 await client.shelve('rule','rule','id','1',900,'现场检修',undefined,'rule');assert.equal(sent.schemaVersion,2);assert.equal(sent.scope,'rule');
 const reminder=createCurrentReminder();assert.equal(reminder.observe([item],0).count,0);assert.equal(reminder.observe([item],5000).sound,false);
 item.state.shelvingActive=false;assert.equal(reminder.observe([item],10000).sound,false);assert.equal(reminder.observe([item],15000).sound,true);
 await assert.rejects(client.shelve('rule','occurrence','id','1',900,'现场检修',undefined,'rule'),error=>error.status===400);
});
