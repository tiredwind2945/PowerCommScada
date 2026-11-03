import test from 'node:test';
import assert from 'node:assert/strict';
import {validateSetupFiles,setupInputLimits} from '../features/project/setup-client.mjs';
const setup=()=>({scheme:'central',drawings:[],sources:Array.from({length:80},()=>({files:[{format:'csv',size:40000}]}))});
test('80-source retained inputs stay separate from generation and other business budgets',()=>{
  const input=setup();assert.doesNotThrow(()=>validateSetupFiles(input));
  for(const scheme of ['forward','auxiliary'])assert.throws(()=>validateSetupFiles({...input,scheme}));
  assert.throws(()=>validateSetupFiles({...input,sources:[...input.sources,input.sources[0]]}));
  input.sources.forEach(s=>s.files.push({format:'csv',size:1}));assert.doesNotThrow(()=>validateSetupFiles(input));
  input.sources[0].files.push({format:'csv',size:1});assert.throws(()=>validateSetupFiles(input));
  assert.equal(setupInputLimits('central').files,160);
});
test('file replacement and added files use the same per-source and byte budgets',()=>{
  const input=setup();input.sources[0].files=Array.from({length:33},()=>({format:'csv',size:1}));
  assert.throws(()=>validateSetupFiles(input),/每个通道/);
  input.sources=[{files:[{format:'csv',size:8*1024*1024}]}];assert.doesNotThrow(()=>validateSetupFiles(input));
  input.sources[0].files.push({format:'csv',contentBase64:'YQ=='});assert.throws(()=>validateSetupFiles(input),/8 MiB/);
  input.sources[0].files[0].size--;assert.doesNotThrow(()=>validateSetupFiles(input));
});
