const {build}=require('/home/epacs/Code/powercommscada/web/node_modules/esbuild');
const {chromium}=require('/home/epacs/.cache/codex-runtimes/codex-primary-runtime/dependencies/node/node_modules/playwright');
const fs=require('fs');
(async()=>{
 await build({entryPoints:['/tmp/powercomm-reuse-browser/entry.jsx'],outfile:'/tmp/powercomm-reuse-browser/entry.js',bundle:true,platform:'browser',format:'iife',nodePaths:['/home/epacs/Code/powercommscada/web/node_modules'],loader:{'.css':'empty','.svg':'dataurl','.png':'dataurl'}});
 fs.writeFileSync('/tmp/powercomm-reuse-browser/index.html','<html><body><div id="app"></div><script src="entry.js"></script></body></html>');
 const browser=await chromium.launch({headless:true,executablePath:'/usr/bin/google-chrome',args:['--no-sandbox','--disable-dev-shm-usage']});
 try {
  for(const [business,width] of [['auxiliary',1366],['central',390]]){
   const page=await browser.newPage({viewport:{width,height:900}});page.on('pageerror',error=>console.error('pageerror',error));await page.goto(`file:///tmp/powercomm-reuse-browser/index.html?business=${business}`);await page.getByRole('button',{name:'导出上送目标转发点表'}).click();await page.waitForFunction(()=>window.written.includes('测试开关'));const result=await page.evaluate(()=>({csv:window.written,calls:window.calls,text:document.body.innerText}));if(!result.csv.includes('"42"')||!result.csv.includes('"201"')||!result.csv.includes('"装置一"')||!result.text.includes('已导出保存的转发草稿点表'))throw Error('导出结果或页面提示不匹配');console.log(JSON.stringify({business,width,passed:true,csvRows:result.csv.split('\r\n').length}));await page.close();
  }
  const rangePage=await browser.newPage();await rangePage.goto('file:///tmp/powercomm-reuse-browser/index.html?business=auxiliary&range=1');await rangePage.getByRole('button',{name:'导出上送目标转发点表'}).click();await rangePage.waitForFunction(()=>window.written.includes('测试开关'));const rangeResult=await rangePage.evaluate(()=>({csv:window.written,text:document.body.innerText}));if(rangeResult.csv.split('\r\n').length!==3||!rangeResult.csv.includes('\"102\"')||!rangeResult.text.includes('区间仅展开当前匹配的采集点'))throw Error('区间点表或提示不匹配');console.log(JSON.stringify({rangeExpanded:true}));await rangePage.close();const page=await browser.newPage();await page.goto('file:///tmp/powercomm-reuse-browser/index.html?business=auxiliary&race=1');await page.getByRole('button',{name:'导出上送目标转发点表'}).click();await page.getByText('转发草稿已变化，请刷新后重试。').waitFor();if(await page.evaluate(()=>window.written!==''))throw Error('版本变更时仍写文件');console.log(JSON.stringify({versionChangeRejected:true}));
 }finally{await browser.close();}
})().catch(error=>{console.error(error);process.exitCode=1;});
