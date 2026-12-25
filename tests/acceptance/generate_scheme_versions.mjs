import assert from 'node:assert/strict';
import {writeFileSync} from 'node:fs';
import {validateDirectory} from '../../web/features/equipment/model.mjs';
import {createScene,validateScene} from '../../web/features/screens/model.mjs';
import {buildScheme,suggestScheme} from '../../web/features/screens/scheme-compiler.mjs';
import {editScheme,schemeDevices} from '../../web/features/screens/scheme-versions.mjs';
import {previewScheme} from '../../web/features/screens/scheme-review.mjs';

const [path,templateId]=process.argv.slice(2);
const projectId=templateId+'-wiring-project',stationId='qx';
const spec={stationId,templateId,voltageV:110000,mediumV:35000,lowV:10000,transformer:'threeWindingTransformer',
  incoming:true,pt:true,earth:true,feeders:[1,0]};
// Provision all catalogue entries up front. The joint transaction must only
// change wiring and graphics, including when v2 adds a line-side isolator.
const equipment=schemeDevices(buildScheme({...spec,version:2})).map(({code,kind:category})=>({
  equipmentId:code,stationId,areaId:'',name:code,code,category,description:'',
  configurationStatus:'pending',attributeDefinitions:[],attributeValues:[],slots:[],pointBindings:[]
}));
const original={schemaVersion:1,projectId,stations:[{stationId,name:'青溪站',code:'QX',description:''}],areas:[],equipment};
const base=createScene(projectId,'main','标准方案版本升级');
assert.deepEqual(validateDirectory(original),[]);

function generate(prior,scene,draft,previous) {
  const result=previewScheme({directory:prior,stationId,scene,draft:suggestScheme(prior,draft),previous});
  const {candidate:directory,scheme}=result;
  assert.equal(result.joint,true);
  assert.equal(result.changed,true);
  assert.deepEqual(directory.equipment,equipment);
  assert.deepEqual(validateDirectory(directory),[]);
  assert.deepEqual(validateScene(result.scene),[]);
  assert.equal(result.connected,directory.primaryWiring.devices.flatMap(d=>d.terminals).length);
  return {directory,scheme,scene:result.scene};
}
const first=generate(original,base,buildScheme({...spec,version:1}));
const feeder=first.scheme.bays.find(b=>b.kind==='feeder');
const upgrade=editScheme(first.directory,first.scheme,{upgradeIds:new Set([feeder.bayId])});
const second=generate(first.directory,first.scene,upgrade,first.scheme);
assert.equal(second.scheme.instanceId,first.scheme.instanceId);
assert.equal(second.scheme.bays.find(b=>b.bayId===feeder.bayId).version,2);
assert.equal(second.directory.primaryWiring.devices.length,first.directory.primaryWiring.devices.length+1);
assert.equal(second.directory.primaryWiring.nodes.length,first.directory.primaryWiring.nodes.length+1);
assert.ok(second.directory.primaryWiring.devices.some(d=>d.equipmentId==='QS101L'));
writeFileSync(path,JSON.stringify({
  original,base,first:first.directory,generated:first.scene,second:second.directory,expanded:second.scene
}),{flag:'wx'});
