#!/usr/bin/env node
const assert=require('node:assert/strict'),fs=require('node:fs'),path=require('node:path'),os=require('node:os'),http=require('node:http');
const {chromium}=require('playwright');
const root=path.resolve(__dirname,'../..');
const {build}=require(require.resolve('esbuild',{paths:[path.join(root,'web')]}));
(async()=>{
  const dir=fs.mkdtempSync(path.join(os.tmpdir(),'publication-review-'));
  let browser,server;
  try{
    const file=name=>JSON.stringify(path.join(root,'web',name));
    await build({
      stdin:{resolveDir:root,contents:`
        import ${file('app/technology-blue-theme.css')};
        import ${file('workspaces/engineering/engineering.css')};
        import {confirmPublicationImpact} from ${file('features/project/publication-impact.mjs')};
        const shell=document.querySelector('.pc-app-shell');
        shell.dataset.business=new URLSearchParams(location.search).get('business');
        const examples=Array.from({length:6},(_,i)=>({name:'示例 '+i,before:'x'.repeat(180),after:'y'.repeat(180)}));
        const groups=Array.from({length:12},(_,i)=>({section:'acquisition',label:'采集通道 '+i,added:1,changed:6,removed:0,sensitive:6,examples}));
        document.querySelector('button').onclick=async()=>{window.accepted=await confirmPublicationImpact({activeRevisionId:'old',groups},'forwarding',document);};
      `},outfile:path.join(dir,'fixture.js'),bundle:true,logLevel:'silent'
    });
    server=http.createServer((req,res)=>{
      const file=req.url==='/fixture.js'?'fixture.js':req.url==='/fixture.css'?'fixture.css':null;
      res.setHeader('content-type',file?(file.endsWith('.js')?'text/javascript':'text/css'):'text/html; charset=utf-8');
      res.end(file?fs.readFileSync(path.join(dir,file)):'<!doctype html><link rel="stylesheet" href="/fixture.css"><main class="pc-app-shell"><button>保存并生效</button></main><script src="/fixture.js"></script>');
    });
    await new Promise(resolve=>server.listen(0,'127.0.0.1',resolve));
    browser=await chromium.launch({headless:true,executablePath:process.env.CHROME_PATH||'/usr/bin/google-chrome'});
    for(const business of ['auxiliary','central']){
      const page=await browser.newPage({viewport:{width:390,height:600}});
      await page.goto(`http://127.0.0.1:${server.address().port}/?business=${business}`);
      const opener=page.getByRole('button',{name:'保存并生效',exact:true});
      const modal=page.getByRole('dialog',{name:'确认本次发布范围'});
      const cancel=modal.getByRole('button',{name:'返回编辑'});
      const confirm=modal.getByRole('button',{name:'确认并生效'});
      await opener.click();
      await modal.waitFor();
      const measured=await modal.evaluate(d=>{
        const b=d.querySelector('.eg-dialog-body'),rect=d.getBoundingClientRect(),f=d.querySelector('form'),old=f.getBoundingClientRect().y;
        b.scrollTop=b.scrollHeight;
        return {bg:getComputedStyle(d).backgroundColor,scrolled:b.scrollTop>0,fixed:f.getBoundingClientRect().y===old,inside:rect.x>=0&&rect.right<=innerWidth&&rect.y>=0&&rect.bottom<=innerHeight,noHorizontal:b.scrollWidth===b.clientWidth,buttonSizes:[...f.querySelectorAll('button')].map(x=>x.offsetHeight)};
      });
      assert.equal(measured.bg,'rgb(7, 43, 89)');
      assert(measured.scrolled&&measured.fixed&&measured.inside&&measured.noHorizontal,JSON.stringify(measured));
      assert.equal(measured.buttonSizes[0],measured.buttonSizes[1]);
      assert.equal(await cancel.evaluate(d=>document.activeElement===d),true);
      await page.keyboard.press('Enter');
      await page.waitForFunction(()=>window.accepted===false);
      assert.equal(await modal.count(),0);
      assert.equal(await opener.evaluate(d=>document.activeElement===d),true);
      await opener.click();await confirm.click();
      await page.waitForFunction(()=>window.accepted===true);
      assert.equal(await modal.count(),0);
      console.log(`PASS ${business}: theme, narrow viewport, fixed actions, safe default, explicit confirmation`);
      await page.close();
    }
  }finally{
    await browser?.close();
    if(server)await new Promise(resolve=>server.close(resolve));
    fs.rmSync(dir,{recursive:true,force:true});
  }
})().catch(e=>{console.error(e);process.exitCode=1;});
