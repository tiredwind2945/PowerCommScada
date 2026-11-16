'use strict';
const assert = require('node:assert/strict');
const {harness,savedDraft,flush} = require('./test_engineering_flow.js');

async function publication({faults=[], repeatFault, statuses=['completed'], dispatchStatus=202}={}) {
  const {createEngineeringWorkflow} = await import('../../web/features/project/workflow.mjs');
  const reads=[];
  const workflow=context=>{
    const client=createEngineeringWorkflow({...context,fetchImpl:async(url,options)=>{
      const parsed=new URL(url,'http://localhost');
      if(parsed.pathname==='/api/v1/publication-tasks'&&options.method==='GET'&&parsed.searchParams.has('publicationId')) {
        reads.push(parsed.searchParams.get('publicationId'));
        const fault=faults.shift()||repeatFault?.(reads.length);
        if(fault) {
          if(fault.wait) await fault.wait;
          if(fault.error) throw fault.error;
          return new Response(typeof fault.body==='string'?fault.body:JSON.stringify(fault.body||{code:'SERVICE_UNAVAILABLE',message:'暂时无法读取'}),{status:fault.status||503});
        }
      }
      return context.fetchImpl(url,options);
    }});
    return {...client,prepare:fields=>client.prepare({...fields,reviewForwarding:false})};
  };
  const app=await harness(workflow,{drafts:[savedDraft('recovery-draft')],taskStatuses:statuses,dispatchStatus});
  app.evaluate(`callbacks.context.workspaces.push({entryPath:'/ops'});
    update({...callbacks,context:{...callbacks.context,business:'forward'}});
    callbacks.onNavigate=path=>update({...callbacks,workspace:path.slice(1)});
    ui.updateDataBrowser=context=>{window.runtimeContext=context;};`);
  await flush();await app.click('#engineering-start-edit');
  await app.evaluate('publishSimpleConfiguration()');await flush();
  return {app,reads};
}
const delays=app=>[...app.timers.values()].filter(timer=>timer.milliseconds>0).map(timer=>timer.milliseconds);
const assertOneDispatch=app=>{
  assert.equal(app.writes('/api/v1/publication-tasks').length,1);
  assert.equal(app.writes('/api/v1/publication-tasks/dispatch').length,1);
  assert.equal(app.writes('/api/v1/publication-tasks/reconcile').length,0);
};

(async()=>{
  const recovered=await publication({faults:[{status:503},{status:502,body:'upstream unavailable'},{error:Error('network interrupted')}]});
  for(const delay of [1000,2000,5000]) {
    assert.equal(recovered.app.evaluate('state.engineering.flow.phase'),'publishing','a temporary read failure keeps automatic verification active');
    assert.deepEqual(delays(recovered.app),[delay]);
    assert.equal(recovered.app.acquisition.channel.editable,false);
    await recovered.app.poll();
  }
  assert.equal(recovered.app.evaluate('currentPath'),'/ops','the original task completion still opens realtime data');
  assert.equal(new Set(recovered.reads).size,1,'retries query only the original task');
  assertOneDispatch(recovered.app);

  for(const fault of [{status:401},{status:403},{status:404},
    {status:200,body:{schemaVersion:'1',projectId:'project-other'}},{status:200,body:'invalid JSON'}]) {
    const blocked=await publication({faults:[fault]});
    assert.deepEqual(delays(blocked.app),[],'identity, authorization, missing-task and malformed responses never auto-retry');
    assert.notEqual(blocked.app.evaluate('currentPath'),'/ops');
    assertOneDispatch(blocked.app);
  }
  const bounded=await publication({faults:Array.from({length:180},()=>({status:503}))});
  for(let count=1;count<180;count++) await bounded.app.poll();
  assert.equal(bounded.reads.length,180,'consecutive read failures have a bounded retry budget');
  assert.deepEqual(delays(bounded.app),[]);
  assert.equal(bounded.app.evaluate('state.engineering.flow.phase'),'waiting');
  await bounded.app.click('#publication-flow-prepare');
  assert.equal(bounded.app.evaluate('currentPath'),'/ops','manual continuation reads the retained original task');
  assertOneDispatch(bounded.app);

  const total=await publication({repeatFault:count=>count%2?{status:503}:null,statuses:['activating']});
  for(let count=1;count<900;count++) await total.app.poll();
  assert.equal(total.reads.length,900,'the total read budget includes failed requests');
  assert.deepEqual(delays(total.app),[]);
  assertOneDispatch(total.app);

  const unknown=await publication({statuses:['actual_unknown']});
  assert.equal(unknown.app.evaluate('state.engineering.flow.phase'),'unknown');
  assert.deepEqual(delays(unknown.app),[]);
  assertOneDispatch(unknown.app);

  let release;
  const wait=new Promise(resolve=>{release=resolve;});
  // Arrange a late read failure after leaving the workspace, using the real controller lifecycle.
  const late=await publication({statuses:['activating']});
  late.app.evaluate(`state.engineering.flow.client={query:()=>window.lateRead};stopSimplePolling();`);
  late.app.window.lateRead=wait.then(()=>{throw Object.assign(Error('temporarily unavailable'),{status:503,retryable:true});});
  const pending=late.app.evaluate('pollSimplePublication()');
  late.app.evaluate(`update({...callbacks,workspace:'diagnostics'});`);
  release();await pending;await flush();
  assert.deepEqual(delays(late.app),[],'a late failure cannot resume polling after workspace cancellation');
  assertOneDispatch(late.app);
  console.log('PASS: publication read failures recover with bounded backoff, original task identity and cancellation/authorization guards');
})().catch(error=>{console.error(error);process.exitCode=1;});
