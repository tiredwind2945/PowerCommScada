#!/usr/bin/env node
// Isolated legacy auxiliary wizard; no project is saved or published.
const assert=require('node:assert/strict'),fs=require('node:fs'),path=require('node:path');
const {build}=require(require.resolve('esbuild',{paths:[path.resolve(__dirname,'../../web')]}));
const {chromium}=require(require.resolve('playwright',{paths:[__dirname]}));
(async()=>{
 const root=path.resolve(__dirname,'../../web'),out='/tmp/powercomm-auxiliary-warning';fs.mkdirSync(out,{recursive:true});
 await build({stdin:{resolveDir:root,loader:'jsx',contents:`import React from 'react';import {createRoot} from 'react-dom/client';import {NewProjectWizard} from './features/auxiliary/engineering/NewProjectWizard.jsx';
 const service={checkFile:async (source,file)=>({files:[],issueCount:file.name==='bad.xlsx'?1:0,issues:file.name==='bad.xlsx'?[{code:'SHEET_REQUIRED',message:'请选择工作表',fileId:file.id}]:[],warnings:file.name==='warn.xlsx'?[{code:'SHEET_SKIPPED',message:'其他工作表未处理'}]:[]})};
 createRoot(document.getElementById('root')).render(<NewProjectWizard service={service} onBack={()=>{}}/>);`},bundle:true,outfile:path.join(out,'fixture.js'),format:'esm',loader:{'.svg':'dataurl'},logLevel:'silent'});
 let browser;try{
  browser=await chromium.launch({headless:true,executablePath:process.env.CHROME_PATH||'/usr/bin/google-chrome'});const page=await browser.newPage({viewport:{width:390,height:844}});page.setDefaultTimeout(10000);
  await page.route('**/*',route=>{let p=new URL(route.request().url()).pathname;if(p==='/')return route.fulfill({contentType:'text/html',body:'<!doctype html><meta name="viewport" content="width=device-width,initial-scale=1"><link rel="stylesheet" href="/fixture.css"><div id="root"></div><script type="module" src="/fixture.js"></script>'});if(['/fixture.js','/fixture.css'].includes(p))return route.fulfill({contentType:p.endsWith('.css')?'text/css':'text/javascript',body:fs.readFileSync(path.join(out,p))});return route.abort();});
  await page.goto('http://localhost/');const upload=page.getByLabel('选择 采集来源 1 的点表');
  await upload.setInputFiles({name:'warn.xlsx',mimeType:'application/vnd.openxmlformats-officedocument.spreadsheetml.sheet',buffer:Buffer.from('warn')});
  const warning=page.locator('.np-file').filter({hasText:'warn.xlsx'}).locator('.point-file-warnings');await warning.locator('summary').click();await warning.getByText('其他工作表未处理').waitFor();assert.equal(await page.getByRole('dialog',{name:'点表检查提示'}).count(),0);
  await page.getByRole('button',{name:'移除 warn.xlsx'}).click();assert.equal(await page.locator('.point-file-warnings').count(),0);
  await upload.setInputFiles({name:'bad.xlsx',mimeType:'application/vnd.openxmlformats-officedocument.spreadsheetml.sheet',buffer:Buffer.from('bad')});await page.getByRole('dialog',{name:'点表检查未通过'}).getByText('请选择工作表').waitFor();
  console.log('PASS auxiliary wizard: nonmodal warning, removal and blocking error');
 }finally{await browser?.close();}
})().catch(error=>{console.error(error);process.exitCode=1;});
