'use strict';
const assert=require('node:assert/strict');
const {chromium}=require('playwright');

(async()=>{
 const browser=await chromium.launch({headless:true,executablePath:process.env.CHROME_BIN||'/opt/google/chrome/chrome'});
 try{
  for(const business of ['central','auxiliary']){
   const page=await browser.newPage({viewport:{width:1440,height:900}});
   await page.route('**/api/**',route=>route.fulfill({json:{schemaVersion:1,projectId:'collector-ui',revisionId:'draft',revisionRowVersion:'1',screens:[]}}));
   await page.goto((process.env.TEST_ORIGIN||'http://127.0.0.1:5190')+'/tests/collector-editor.html?business='+business);
   if(business==='central')await page.getByText('其他创建方式').click();
   await page.getByRole('button',{name:'生成 2.5D 子页面',exact:true}).click();
   const dialog=page.locator('.sc-layout25d-modal');
   if(business==='central'){
    assert.equal(await dialog.getByText(/\bCAD\b|DXF|DWG/).count(),0);
    const input=dialog.getByLabel('导入布局 JSON');assert.equal(await input.getAttribute('accept'),'.json');
    await input.setInputFiles({name:'test.dxf',mimeType:'application/dxf',buffer:Buffer.from('not a layout')});
    await dialog.getByRole('alert').filter({hasText:'请选择布局 JSON 文件'}).waitFor();
    await dialog.getByRole('button',{name:'生成可编辑画面'}).click();
    await page.getByLabel('导入场景').setInputFiles({name:'scene.json',mimeType:'application/json',buffer:Buffer.from('{"cadBackground":{}}')});
    await page.getByRole('alert').filter({hasText:'集控不支持导入带 CAD 底图的场景'}).waitFor();
    assert.equal(await page.getByRole('button',{name:'导入图片生成'}).count(),1);
   }else{
    const input=dialog.getByLabel('导入 ASCII DXF、DWG 或布局 JSON');
    assert.equal(await input.getAttribute('accept'),'.dxf,.dwg,.json');
    assert.ok(await dialog.getByText(/CAD/).count()>0);
   }
   await page.close();
  }
  console.log('PASS: central hides and rejects CAD inputs; auxiliary CAD and central image entry remain available');
 }finally{await browser.close();}
})().catch(error=>{console.error(error);process.exitCode=1;});
