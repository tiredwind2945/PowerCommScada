'use strict';
// Test-only navigation through the shipped workspace chooser. A full page
// navigation deliberately cannot preserve the shell's workspace selection.
const assert=require('node:assert/strict');
const {setTimeout:delay}=require('node:timers/promises');
async function poll(read,predicate,label,timeout=20000){const end=Date.now()+timeout;while(Date.now()<end){const value=await read();if(predicate(value))return value;await delay(150);}throw Error(label+' timed out');}
async function openEngineering({page,origin,projectId,wait=poll}){
  let workspaceSelectionUsed=false,revalidationCount=0;
  await page.goto(origin+'/engineering');
  await wait(async()=>{
    if(new URL(page.url()).pathname==='/workspaces'){
      const engineering=page.locator('#workspace-list a[href="/engineering"]');
      if(await engineering.count()===1){await engineering.click();workspaceSelectionUsed=true;}
      return false;
    }
    const revalidate=page.getByRole('button',{name:'重新核验并读取',exact:true});
    if(await revalidate.isVisible()){await revalidate.click();revalidationCount++;return false;}
    return new URL(page.url()).pathname==='/engineering'&&await page.locator('#project-select').isVisible();
  },Boolean,'the explicitly selected engineering workspace');
  const project=page.locator('#project-select');
  if(await project.inputValue()!==projectId)await project.selectOption(projectId);
  await wait(()=>project.inputValue(),value=>value===projectId,'the original monitoring engineering project');
  const start=page.locator('#engineering-start-edit');
  await wait(async()=>await start.isVisible()&&await start.isEnabled(),Boolean,'current engineering start-edit action');
  assert.equal(new URL(page.url()).pathname,'/engineering');
  return {workspaceSelectionUsed,revalidationCount,workspaceId:'engineering',projectId};
}
async function openSetupSources({page,sourceCount,wait=poll}){
  assert.ok(Number.isInteger(sourceCount)&&sourceCount>0,'The original setup must declare its source count');
  await page.locator('#engineering-nav-setup').click();
  const setup=page.locator('#engineering-setup-root'),sources=setup.locator('form .ps-source');
  const back=setup.getByRole('button',{name:'返回资料配置',exact:true});
  const generate=setup.getByRole('button',{name:'检查并生成工程',exact:true});
  let returnedFromPreview=false;
  // ProjectSetup loads asynchronously and opens an already-generated draft in
  // preview. An immediate count() can precede that preview's return button.
  await wait(async()=>{
    if(await sources.count()===sourceCount&&await sources.first().isVisible()&&await generate.isEnabled())return true;
    if(!returnedFromPreview&&await back.isVisible()&&await back.isEnabled()){
      await back.click();returnedFromPreview=true;
    }
    return false;
  },Boolean,'the original '+sourceCount+'-source setup form after asynchronous draft loading');
  assert.equal(await sources.count(),sourceCount);
  return {setup,returnedFromPreview,sourceCount};
}
module.exports={openEngineering,openSetupSources};
