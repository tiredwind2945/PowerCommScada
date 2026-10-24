'use strict';
const test=require('node:test'),assert=require('node:assert/strict');
const {openEngineering,openSetupSources}=require('./browser-navigation.cjs');
const origin='https://127.0.0.1',projectId='original-specialized';
const wait=async(read,predicate)=>{for(let index=0;index<5;index++){const value=await read();if(predicate(value))return value;}throw Error('workspace did not become available');};
function fixture({redirect=true,choice=true,revalidate=false,selected=projectId}={}){
  let pathname='/ops',choices=0,revalidations=0,selections=0;const navigations=[];
  const page={goto:async url=>{navigations.push(url);pathname=redirect?'/workspaces':'/engineering';},url:()=>origin+pathname,
    locator:selector=>{
      if(selector==='#workspace-list a[href="/engineering"]')return {count:async()=>choice?1:0,click:async()=>{choices++;pathname='/engineering';}};
      if(selector==='#project-select')return {isVisible:async()=>pathname==='/engineering',inputValue:async()=>selected,selectOption:async value=>{assert.equal(value,projectId);selected=value;selections++;}};
      if(selector==='#engineering-start-edit')return {isVisible:async()=>pathname==='/engineering'&&!revalidate,isEnabled:async()=>!revalidate};
      throw Error('unexpected selector '+selector);
    },getByRole:(role,options)=>{assert.equal(role,'button');assert.equal(options.name,'重新核验并读取');return {isVisible:async()=>revalidate,click:async()=>{revalidate=false;revalidations++;}};}};
  return {page,counts:()=>({choices,revalidations,selections,navigations})};
}
test('full navigation redirect enters engineering using its real workspace chooser',async()=>{
  const state=fixture();const result=await openEngineering({page:state.page,origin,projectId,wait});
  assert.deepEqual(state.counts(),{choices:1,revalidations:0,selections:0,navigations:[origin+'/engineering']});
  assert.deepEqual(result,{workspaceSelectionUsed:true,revalidationCount:0,workspaceId:'engineering',projectId});
});
test('single-workspace entry revalidates visibly and selects the exact existing project',async()=>{
  const state=fixture({redirect:false,revalidate:true,selected:'another-project'});const result=await openEngineering({page:state.page,origin,projectId,wait});
  assert.equal(result.workspaceSelectionUsed,false);assert.equal(result.revalidationCount,1);assert.equal(state.counts().selections,1);
});
test('missing engineering workspace fails without bypassing the chooser or fabricating a selection',async()=>{
  const state=fixture({choice:false});await assert.rejects(openEngineering({page:state.page,origin,projectId,wait}),/workspace did not become available/);
  assert.deepEqual(state.counts(),{choices:0,revalidations:0,selections:0,navigations:[origin+'/engineering']});
});
function setupFixture({preview=true,loadingPolls=0,disabledPreviewPolls=0,sourceCount=3,disabledForm=false}={}){
  let polls=0,returns=0,navigations=0;
  const inForm=()=>polls>loadingPolls&&(!preview||returns>0);
  const back={isVisible:async()=>polls>loadingPolls&&preview&&returns===0,
    isEnabled:async()=>polls>loadingPolls+disabledPreviewPolls,
    click:async()=>{assert.equal(await back.isEnabled(),true,'Never click the loading preview');returns++;}};
  const sources={count:async()=>{polls++;return inForm()?sourceCount:0;},first:()=>({isVisible:async()=>inForm()})};
  const setup={locator:selector=>{assert.equal(selector,'form .ps-source');return sources;},
    getByRole:(role,options)=>{assert.equal(role,'button');assert.equal(options.exact,true);
      if(options.name==='返回资料配置')return back;
      assert.equal(options.name,'检查并生成工程');return {isEnabled:async()=>inForm()&&!disabledForm};}};
  const page={locator:selector=>{
    if(selector==='#engineering-nav-setup')return {click:async()=>{navigations++;}};
    assert.equal(selector,'#engineering-setup-root');return setup;}};
  return {page,setup,counts:()=>({polls,returns,navigations})};
}
test('saved setup waits for the delayed generated preview before returning to all three original sources',async()=>{
  const state=setupFixture({loadingPolls:2});const result=await openSetupSources({page:state.page,sourceCount:3,wait});
  assert.equal(result.setup,state.setup);assert.equal(result.returnedFromPreview,true);assert.equal(result.sourceCount,3);
  assert.equal(state.counts().returns,1);assert.equal(state.counts().navigations,1);assert.ok(state.counts().polls>=4);
});
test('setup navigation waits until the loaded preview action is enabled and never repeats it',async()=>{
  const state=setupFixture({loadingPolls:1,disabledPreviewPolls:2});await openSetupSources({page:state.page,sourceCount:3,wait});
  assert.equal(state.counts().returns,1);assert.ok(state.counts().polls>=5);
});
test('an already open source form needs no preview action',async()=>{
  const state=setupFixture({preview:false});const result=await openSetupSources({page:state.page,sourceCount:3,wait});
  assert.equal(result.returnedFromPreview,false);assert.equal(state.counts().returns,0);
});
test('wrong source count or a locked setup form cannot pass readiness',async()=>{
  for(const options of [{preview:false,sourceCount:2},{preview:false,disabledForm:true}]){
    const state=setupFixture(options);await assert.rejects(openSetupSources({page:state.page,sourceCount:3,wait}),/workspace did not become available/);
    assert.equal(state.counts().returns,0);
  }
});
