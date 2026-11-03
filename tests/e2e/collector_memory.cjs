'use strict';
// Isolated development sample only. This diagnoses retained browser memory;
// forced GC samples are not used for real-chain latency/capacity acceptance.
const {chromium}=require('playwright');
const fs=require('node:fs');
const {setTimeout:delay}=require('node:timers/promises');
(async()=>{
 const browser=await chromium.launch({headless:true,executablePath:process.env.POWERCOMMSCADA_TEST_BROWSER||undefined});
 try{
  const context=await browser.newContext();const page=await context.newPage();
  await page.goto('http://127.0.0.1:5189/collector/');
  await page.getByRole('button',{name:'A01',exact:true}).click();
  await page.locator('.collector-reading [data-invalid="false"]').first().waitFor();
  const cdp=await context.newCDPSession(page),samples=[];
  await delay(10000);
  for(let i=0;i<=10;i++){
   if(i)await delay(30000);
   const before=await cdp.send('Runtime.getHeapUsage');
   await cdp.send('HeapProfiler.collectGarbage');
   const after=await cdp.send('Runtime.getHeapUsage');
   const dom=await cdp.send('Memory.getDOMCounters');
   samples.push({seconds:i*30,before,after,dom});
   fs.writeFileSync('.build/collector-evidence/memory-diagnostic.json',JSON.stringify({source:'development mock at 5Hz; forced GC diagnostic, not real-chain acceptance',samples},null,2));
   console.log(JSON.stringify(samples.at(-1)));
  }
 }finally{await browser.close();}
})().catch(error=>{console.error(error);process.exitCode=1;});
