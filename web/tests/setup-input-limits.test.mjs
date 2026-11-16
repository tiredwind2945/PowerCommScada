import test from 'node:test';
import assert from 'node:assert/strict';
import {validateSetupFiles,setupInputLimits} from '../features/project/setup-client.mjs';
const setup=()=>({scheme:'central',drawings:[],sources:Array.from({length:100},()=>({files:[{format:'csv',size:40000}]}))});
test('100-source inputs are available to forward and central, but not auxiliary',()=>{
  const input=setup();assert.doesNotThrow(()=>validateSetupFiles(input));
  assert.doesNotThrow(()=>validateSetupFiles({...input,scheme:'forward'}));
  assert.throws(()=>validateSetupFiles({...input,scheme:'auxiliary'}));
  assert.throws(()=>validateSetupFiles({...input,sources:[...input.sources,input.sources[0]]}));
  input.sources.forEach(s=>s.files.push({format:'csv',size:1}));assert.doesNotThrow(()=>validateSetupFiles(input));
  input.sources[0].files.push({format:'csv',size:1});assert.throws(()=>validateSetupFiles(input));
  assert.equal(setupInputLimits('central').files,200);
  assert.equal(setupInputLimits('forward').files,200);
});
test('forward acquisition devices keep exactly one point table',()=>{
  const input={scheme:'forward',drawings:[],sources:[{files:[{format:'csv',size:1}]},{files:[{format:'csv',size:1}]}]};
  assert.doesNotThrow(()=>validateSetupFiles(input));
  input.sources[0].files.push({format:'csv',size:1});
  assert.throws(()=>validateSetupFiles(input),/一个采集装置只能使用一个点表/);
  assert.doesNotThrow(()=>validateSetupFiles({...input,scheme:'central'}));
});

test('file replacement and added files use the same per-source and byte budgets',()=>{
  const input=setup();input.sources[0].files=Array.from({length:33},()=>({format:'csv',size:1}));
  assert.throws(()=>validateSetupFiles(input),/每个通道/);
  input.sources=[{files:[{format:'csv',size:8*1024*1024}]}];assert.doesNotThrow(()=>validateSetupFiles(input));
  input.sources[0].files.push({format:'csv',contentBase64:'YQ=='});assert.throws(()=>validateSetupFiles(input),/8 MiB/);
  input.sources[0].files[0].size--;assert.doesNotThrow(()=>validateSetupFiles(input));
});

test('forward accepts twenty full-size point tables within its own raw byte budget',()=>{
  const forward={scheme:'forward',drawings:[],sources:Array.from({length:20},()=>({files:[{format:'csv',size:2*1024*1024}]}))};
  assert.doesNotThrow(()=>validateSetupFiles(forward));
  forward.sources.push({files:[{format:'csv',size:1}]});
  assert.throws(()=>validateSetupFiles(forward),/40 MiB/);
  assert.throws(()=>validateSetupFiles({...forward,scheme:'central'}),/8 MiB/);
});
