const assert=require('node:assert/strict');
const path=require('node:path');
const {chromium}=require('playwright');
(async()=>{
  const {createServer}=await import('../../web/node_modules/vite/dist/node/index.js');
  const server=await createServer({configFile:path.resolve('web/vite.config.mjs'),server:{host:'127.0.0.1',port:0}});let browser;
  try{
    await server.listen();browser=await chromium.launch({headless:true,executablePath:process.env.CHROME_BIN||'/usr/bin/google-chrome',args:['--no-sandbox']});
    const page=await browser.newPage({viewport:{width:1280,height:900}});const errors=[];page.on('pageerror',error=>errors.push(String(error)));
    await page.goto(`http://127.0.0.1:${server.httpServer.address().port}/tests/automatic-identity-review.html`);
    const confirm=page.getByRole('button',{name:'确认全部为同一现场点并保留关联'});
    await confirm.waitFor();assert.equal(await confirm.isDisabled(),true);
    assert.equal(await page.locator('tbody tr').count(),100);
    await page.getByRole('button',{name:'已逐项核对本页'}).click();await page.getByRole('button',{name:'下一页'}).click();
    assert.equal(await confirm.isDisabled(),true);await page.getByRole('button',{name:'已逐项核对本页'}).click();
    await page.getByRole('button',{name:'下一页'}).click();assert.equal(await page.locator('tbody tr').count(),5);
    assert.equal(await confirm.isDisabled(),true);await page.getByRole('button',{name:'已逐项核对本页'}).click();
    assert.equal(await confirm.isEnabled(),true);await confirm.click();assert.match(await page.getByLabel('核对结果').innerText(),/use_source$/);
    await page.reload();await confirm.waitFor();
    const markAll=page.getByRole('button',{name:'全部标记已核对'});
    assert.equal(await confirm.isDisabled(),true);await markAll.click();
    assert.equal(await markAll.isDisabled(),true);assert.equal(await confirm.isEnabled(),true);
    assert.equal(await page.getByText('已核对 3 / 3 页').count(),2);
    assert.equal(await page.getByLabel('核对结果').innerText(),'');
    await confirm.click();assert.match(await page.getByLabel('核对结果').innerText(),/use_source$/);
    assert.deepEqual(errors,[]);console.log('PASS: manual and bulk review require explicit final confirmation');
  }finally{if(browser)await browser.close();await server.close();}
})().catch(error=>{console.error(error);process.exitCode=1;});
