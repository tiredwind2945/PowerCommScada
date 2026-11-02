import test from 'node:test';
import assert from 'node:assert/strict';
import {completeAddressSamples,sequentialAddressFiles} from '../workspaces/engineering/quick-forward-address-review.mjs';

const setup={sources:[{channelId:'c1',files:[{fileId:'f1',ioaStart:1},{fileId:'explicit'}]},{channelId:'c2',files:[{fileId:'f2',ioaStart:10}]}]};
const sample={plannedIoa:1,resultIoa:1};
const plan={ready:true,files:[{fileId:'f1',channelId:'c1',sheetName:'遥信',sampleRows:[sample]},{fileId:'f1',channelId:'c1',sheetName:'遥测',sampleRows:[sample]},{fileId:'f2',channelId:'c2',sampleRows:[sample]}]};

test('顺序编号的每个来源及工作表都需要完整的生成地址样例',()=>{
  assert.equal(sequentialAddressFiles(setup).length,2);
  assert.equal(completeAddressSamples(plan,setup),true);
  assert.equal(completeAddressSamples({...plan,ready:false},setup),false);
  assert.equal(completeAddressSamples({...plan,files:plan.files.slice(0,2)},setup),false);
  assert.equal(completeAddressSamples({...plan,files:plan.files.map((file,index)=>index===1?{...file,sampleRows:[{plannedIoa:1}]}:file)},setup),false);
  assert.equal(completeAddressSamples({...plan,files:plan.files.map((file,index)=>index===2?{...file,channelId:'other'}:file)},setup),false);
});
