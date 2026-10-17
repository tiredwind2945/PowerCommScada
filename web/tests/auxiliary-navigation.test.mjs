import test from 'node:test';
import assert from 'node:assert/strict';
import {auxiliarySections,sectionDevices,sectionForDevice} from '../features/auxiliary/navigation.mjs';

test('fixed sections retain every enabled device exactly once, with level monitoring under environment',()=>{
 const modules=['fire','security','environment','lighting','monitoring','power','water','general'];
 const devices=modules.map(module=>({id:module,module,card:{type:{id:'generic'}}}));
 devices.push({id:'level',module:'water',card:{type:{id:'generic',visual:{id:'level'}}}});
 devices.push({id:'pump',module:'water',card:{type:{id:'pump',visual:{id:'pump'}}}});
 const original=JSON.stringify(devices),groups=auxiliarySections.map(section=>sectionDevices(devices,section.id,modules));
 assert.equal(auxiliarySections.length,6);
 assert.deepEqual(groups.flat().map(device=>device.id).sort(),devices.map(device=>device.id).sort());
 assert.deepEqual(groups[2].map(device=>device.id),['environment','level']);
 assert.deepEqual(groups[4].map(device=>device.id),['monitoring','power','water','general','pump']);
 assert.deepEqual(groups[5],[]);
 assert.equal(JSON.stringify(devices),original);
});

test('presentation grouping respects the engineering module inventory and does not infer pump behavior from its associated level',()=>{
 const pump={id:'p',module:'water',card:{type:{id:'pump',visual:{id:'pump'}}},readings:[{label:'关联水位'}]};
 assert.equal(sectionForDevice(pump),'equipment');
 assert.deepEqual(sectionDevices([pump],'equipment',[]),[]);
 assert.deepEqual(sectionDevices([pump],'equipment',['water']),[pump]);
 assert.deepEqual(sectionDevices([{id:'x',module:'general'}],'environment',['general']),[]);
});
