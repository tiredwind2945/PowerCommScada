import test from 'node:test';
import assert from 'node:assert/strict';
import {readFile} from 'node:fs/promises';
import {webcrypto} from 'node:crypto';
import {convertDwgFile} from '../features/screens/cad-conversion-client.mjs';
import {readSetupFile} from '../features/project/setup-client.mjs';
import {parseCadDxf} from '../features/screens/cad-layout.mjs';
globalThis.crypto ||= webcrypto;
const raw=await readFile(new URL('../../tests/fixtures/cad/simple-floor-2018.dwg',import.meta.url));
const dxf=await readFile(new URL('../../tests/fixtures/cad/simple-floor.dxf',import.meta.url));
const sha=async bytes=>Buffer.from(await crypto.subtle.digest('SHA-256',bytes)).toString('hex');
const file=()=>new File([raw],'floor.dwg');
const context={projectId:'project-1',csrfToken:'csrf'};
const response=async()=>({schemaVersion:'1',projectId:'project-1',sourceSha256:await sha(raw),format:'dxf',sha256:await sha(dxf),contentBase64:dxf.toString('base64')});
test('DWG conversion sends original bytes to the scoped endpoint and verifies output before parsing',async()=>{
  const converted=await convertDwgFile(context,file(),async(url,options)=>{assert.match(url,/cad-convert\?projectId=project-1/);assert.equal(options.headers['X-CSRF-Token'],'csrf');const body=JSON.parse(options.body);assert.equal(body.sourceSha256,await sha(raw));assert.deepEqual(Buffer.from(body.contentBase64,'base64'),raw);return {ok:true,json:response};});
  assert.equal(converted.name,'floor.dxf');const plan=parseCadDxf(await converted.text());assert.ok(plan.segments.length>0);
});
test('DWG upload retains the original format, bytes and digest after derived DXF validation',async()=>{
  let closed=false;
  const input=await readSetupFile(file(),true,{convertDwg:async()=>new File([dxf],'floor.dxf'),cadReaderFactory:()=>({load:async f=>assert.ok(parseCadDxf(await f.text()).segments.length),close:()=>{closed=true;}})});
  assert.equal(input.format,'dwg');assert.equal(input.sha256,await sha(raw));assert.deepEqual(Buffer.from(input.contentBase64,'base64'),raw);assert.ok(closed);
  await assert.rejects(readSetupFile(file(),true),/尚未启用/);
});
test('invalid header, oversize, conversion failure, foreign source and changed output are rejected',async()=>{
  await assert.rejects(convertDwgFile(context,new File([dxf],'renamed.dwg')),/文件头/);
  await assert.rejects(convertDwgFile(context,new File([new Uint8Array(2*1024*1024+1)],'large.dwg')),/2 MiB/);
  await assert.rejects(convertDwgFile(context,file(),async()=>({ok:false,status:503,json:async()=>({message:'服务器尚未启用 DWG 转换'})})),/尚未启用/);
  for(const change of [{sourceSha256:'0'.repeat(64)},{sha256:'0'.repeat(64)},{contentBase64:'!'}])await assert.rejects(convertDwgFile(context,file(),async()=>({ok:true,json:async()=>({...await response(),...change})})),/核验|编码/);
  const abort=new AbortController();abort.abort();await assert.rejects(convertDwgFile({...context,signal:abort.signal},file()),/取消/);
  await assert.rejects(convertDwgFile({...context,isCurrent:()=>false},file()),/取消/);
});
