import test from 'node:test';
import assert from 'node:assert/strict';
import {createHash} from 'node:crypto';
import {readFile} from 'node:fs/promises';
import contract from '../../contracts/equipment/v1/auxiliary-spatial.json' with {type:'json'};
import {spatialOptions,spatialBinding,spatialCurrent,spatialLabel,spatialScene,spatialSceneForModule} from '../features/equipment/auxiliary-spatial.mjs';
import {createDirectory,createEquipment,createStation,validateDirectory} from '../features/equipment/model.mjs';
import {createEquipmentClient} from '../features/equipment/client.mjs';
import {definitionFromEquipment} from '../features/equipment/project-templates.mjs';
import {defaultTemplateMappings,previewTemplateMigration} from '../features/equipment/card-template-migration.mjs';
import {cardTemplateDefinition} from '../features/equipment/card-template-model.mjs';
import {configureCardType} from '../features/auxiliary/device-cards/definitions.mjs';
import {matchAuxiliaryEquipment} from '../features/auxiliary/engineering/point-equipment-matching.mjs';
import {configureMonitoring,createMonitoring,removeMonitoring,validateMonitoringDirectory} from '../features/auxiliary/monitoring.mjs';
import {moduleFor,slotReading,slotRows} from '../features/auxiliary/model.mjs';
import {sectionForModule} from '../features/auxiliary/v2/navigation.mjs';

function fixture(){
  const directory=createDirectory('project');
  directory.stations.push({...createStation(),stationId:'north'},{...createStation(),stationId:'south'});
  const device={...createEquipment('north'),name:'排水泵1号',category:'water'};
  device.auxiliarySpatial=spatialBinding(device,'drain_pump');
  directory.equipment.push(device);
  return {directory,device};
}

const basic=({id,label})=>({id,label});
test('six equipment scenes agree with their shipped manifests and models',async()=>{
  assert.equal(contract.schemaVersion,2);
  assert.deepEqual(contract.scenes.map(scene=>scene.module).sort(),['environment','fire','lighting','monitoring','security','water']);
  assert.equal(new Set(contract.scenes.map(scene=>scene.id)).size,contract.scenes.length);
  assert.equal(spatialSceneForModule('overview'),null);
  for(const scene of contract.scenes){
    const folder=new URL('../features/auxiliary/spatial/'+scene.module+'/',import.meta.url);
    const manifest=JSON.parse(await readFile(new URL('scene.json',folder),'utf8'));
    for(const field of ['id','label','version','sha256'])assert.equal(scene[field],manifest[field]);
    const model=await readFile(new URL('Scene.glb',folder));
    assert.equal(createHash('sha256').update(model).digest('hex'),scene.sha256);
    const excluded=scene.module==='environment'?['cabinet','smoke_detector']:[];
    assert.deepEqual(scene.instances.map(basic),manifest.instances.filter(item=>!excluded.includes(item.id)).map(basic));
    assert.equal(new Set(scene.instances.map(item=>item.id)).size,scene.instances.length);
    assert.deepEqual(spatialSceneForModule(scene.module),scene);
  }
});

test('each declared category and profile resolves to its own business scene with a v1 equipment pin',()=>{
  for(const scene of contract.scenes)for(const instance of scene.instances){
    const devices=[
      ...instance.categories.map(category=>({stationId:'s',category})),
      ...instance.profiles.map(profile=>({stationId:'s',category:'water',auxiliaryMonitoring:createMonitoring(profile)})),
    ];
    assert.ok(devices.length);
    for(const device of devices){
      assert.equal(sectionForModule(moduleFor(device)),scene.module);
      assert.deepEqual(spatialScene(device),scene);
      const allowed=scene.instances.filter(item=>device.auxiliaryMonitoring
        ?item.profiles.includes(device.auxiliaryMonitoring.profileId):item.categories.includes(device.category));
      assert.deepEqual(spatialOptions(device),allowed.map(basic));
      const pin=spatialBinding(device,instance.id);
      assert.deepEqual(pin,{schemaVersion:1,stationId:'s',sceneId:scene.id,sceneVersion:scene.version,
        modelSha256:scene.sha256,instanceId:instance.id});
      assert.equal(spatialCurrent({...device,auxiliarySpatial:pin}),true);
      assert.equal(spatialCurrent({...device,auxiliarySpatial:{...pin,modelSha256:'0'.repeat(64)}}),false);
      assert.equal(spatialLabel(pin.instanceId,pin.sceneId),instance.label);
    }
  }
});

test('only declared water categories can bind compatible instances',()=>{
  const {device}=fixture();
  const {instances}=spatialSceneForModule('water');
  assert.equal(instances.length,5);
  assert.deepEqual(spatialOptions(device),instances.map(basic));
  for(const {id,label} of instances){
    assert.equal(spatialLabel(id),label);
    assert.equal(spatialCurrent({...device,auxiliarySpatial:spatialBinding(device,id)}),true);
  }
  assert.equal(spatialLabel('unknown'),'');
  for(const version of [1,2])for(const type of ['pump','level','levelMm']){
    const item={...device,category:`aux.${type}.v${version}`};
    const instance=type==='pump'?'drain_pump':'level_transmitter';
    assert.deepEqual(spatialOptions(item).map(entry=>entry.id),[instance]);
    assert.equal(spatialBinding(item,'water_meter'),null);
    assert.equal(spatialCurrent({...item,auxiliarySpatial:spatialBinding(item,instance)}),true);
  }
  for(const patch of [{category:'aux.pump.v3'},{category:'general'},
    {auxiliaryMonitoring:createMonitoring('breaker')},{auxiliaryMonitoring:null}]){
    const item={...device,...patch};
    assert.equal(spatialScene(item),null);
    assert.deepEqual(spatialOptions(item),[]);
    assert.equal(spatialBinding(item,'drain_pump'),null);
    assert.equal(spatialCurrent(item),false);
  }
  assert.equal(spatialBinding({...device,stationId:''},'drain_pump'),null);
});

test('browse-only room objects cannot inherit bindings from the fire scene',()=>{
  const {device}=fixture();
  const leak={...device,category:'aux.water.v1'};
  assert.equal(spatialScene(leak).module,'environment');
  assert.deepEqual(spatialOptions(leak).map(item=>item.id),['water_leak_monitor','water_leak_sensing_cable','contact_probe']);
  assert.equal(spatialCurrent(leak),false);
  const room={...device,category:'environment'};
  for(const instance of ['cabinet','smoke_detector','drain_pump']){
    assert.equal(spatialBinding(room,instance),null);
    assert.equal(spatialLabel(instance,spatialScene(room).id),'');
  }
  const fire={...device,category:'aux.smoke.v1'};
  assert.ok(spatialBinding(fire,'smoke_detector'));
  assert.equal(spatialBinding(fire,'fire_pump_a'),null);
});

test('a monitoring profile overrides its base category and only retains compatible pins',()=>{
  const {directory,device}=fixture();
  device.auxiliaryMonitoring=createMonitoring('camera');
  assert.equal(spatialScene(device).module,'security');
  assert.deepEqual(spatialOptions(device).map(item=>item.id),['video_intercom']);
  assert.equal(spatialBinding(device,'drain_pump'),null);
  assert.equal(spatialCurrent(device),false);
  device.auxiliarySpatial=spatialBinding(device,'video_intercom');
  assert.deepEqual(validateDirectory(directory),[]);
  assert.equal(spatialCurrent(configureMonitoring(device,'access')),true);
  assert.throws(()=>configureMonitoring(device,'intrusion'),/解除三维关联/);
  assert.throws(()=>removeMonitoring(device),/解除三维关联/);
  assert.equal(spatialCurrent(removeMonitoring({...device,category:'security'})),true);
  device.auxiliaryMonitoring=createMonitoring('intrusion');
  assert.match(validateDirectory(directory).join(),/三维/);
});

test('legacy directories and old model pins stay readable without silently rebinding',()=>{
  const {directory,device}=fixture();
  const current=device.auxiliarySpatial;
  for(const change of [{sceneVersion:'0.1.0'},{modelSha256:'0'.repeat(64)}]){
    device.auxiliarySpatial={...current,...change};
    assert.deepEqual(validateDirectory(directory),[]);
    assert.equal(spatialCurrent(device),false);
    assert.deepEqual(spatialBinding(device,'drain_pump'),current);
    assert.deepEqual(device.auxiliarySpatial,{...current,...change});
  }
  delete device.auxiliarySpatial;
  assert.deepEqual(validateDirectory(directory),[]);
  assert.equal(spatialCurrent(device),false);
});

test('station, version, schema, category and instance checks fail closed',()=>{
  const {directory,device}=fixture();
  const pin=device.auxiliarySpatial;
  for(const patch of [{stationId:'south'},{sceneVersion:'1.2'},{sceneVersion:'1000000.2.3'},
    {sceneVersion:'1.2.3\n'},{modelSha256:'A'.repeat(64)},{modelSha256:'0'.repeat(63)},
    {sceneId:'graph_studio.auxiliary.overview'},{instanceId:'drain_pump_assembly'},
    {schemaVersion:'1'},{modelUrl:'custom.glb'},{instanceId:undefined}]){
    device.auxiliarySpatial={...pin,...patch};
    assert.equal(spatialCurrent(device),false);
    assert.match(validateDirectory(directory).join(),/三维/);
  }
  for(const patch of [{auxiliarySpatial:null},{auxiliarySpatial:[]},{category:'aux.level.v1'},
    {auxiliaryMonitoring:createMonitoring('camera')}]){
    directory.equipment=[{...device,auxiliarySpatial:pin,...patch}];
    assert.match(validateDirectory(directory).join(),/三维/);
  }
});

test('the same instance stays reserved across model upgrades within one station',()=>{
  const {directory,device}=fixture();
  const copy={...structuredClone(device),equipmentId:'second'};
  copy.auxiliarySpatial.sceneVersion='0.9.0';
  directory.equipment.push(copy);
  assert.match(validateDirectory(directory).join(),/重复关联/);
  copy.stationId=copy.auxiliarySpatial.stationId='south';
  assert.deepEqual(validateDirectory(directory),[]);
  copy.stationId=copy.auxiliarySpatial.stationId='north';
  copy.auxiliarySpatial.instanceId='water_meter';
  assert.deepEqual(validateDirectory(directory),[]);
});

test('template reuse omits the pin and type changes preserve compatible associations only',()=>{
  const {directory,device}=fixture();
  assert.equal(Object.hasOwn(definitionFromEquipment(device),'auxiliarySpatial'),false);
  assert.equal(spatialCurrent(configureCardType(device,'pump')),true);
  assert.throws(()=>configureCardType(device,'level'),/解除三维关联/);
  assert.throws(()=>previewTemplateMigration(device,'fan',1,{},'scope'),/解除三维关联/);
  assert.throws(()=>configureMonitoring(device,'camera'),/解除三维关联/);
  device.auxiliarySpatial=spatialBinding(device,'water_meter');
  assert.match(matchAuxiliaryEquipment(directory,[],{complete:true}).unmatched[0].reason,/解除三维关联/);
  const light=configureCardType(createEquipment('north'),'light');
  light.auxiliarySpatial=spatialBinding(light,'light_3');
  const mappings=defaultTemplateMappings(light,cardTemplateDefinition('light',2));
  const migrated=previewTemplateMigration(light,'light',2,mappings,'scope').candidate;
  assert.deepEqual(migrated.auxiliarySpatial,light.auxiliarySpatial);
  assert.equal(spatialCurrent(migrated),true);
  assert.throws(()=>configureCardType(light,'smoke'),/解除三维关联/);
});

test('spatial associations count toward the existing equipment relationship budget',()=>{
  const {directory,device}=fixture();
  directory.equipment.push(...Array.from({length:100},()=>({...createEquipment('north'),slots:Array(100)})));
  assert.match(validateMonitoringDirectory(directory).join(),/超限/);
  delete device.auxiliarySpatial;
  assert.deepEqual(validateMonitoringDirectory(directory),[]);
});

test('published reads honor scope changes, and model presence grants no point access',async()=>{
  const {directory,device}=fixture();
  device.slots=[{slotId:'running',name:'运行反馈',allowedPointTypes:['single_point'],unit:'',required:false}];
  device.pointBindings=[{slotId:'running',bindingId:'binding',pointId:'point'}];
  const page={schemaVersion:1,projectId:'project',revisionId:'live',rowVersion:'7',revisionRowVersion:'9',directory};
  let status=200;
  const client=createEquipmentClient({projectId:'project'},async()=>new Response(JSON.stringify(page),{status}));
  const [visible]=(await client.published()).directory.equipment;
  assert.equal(spatialCurrent(visible),true);
  const value=slotReading(slotRows(visible)[0],[{pointId:'point',canReadRealtime:false}],{});
  assert.equal(value.state,null);
  assert.equal(value.status,'无点值读取权限');
  page.directory={...directory,equipment:[]};
  assert.deepEqual((await client.published()).directory.equipment,[]);
  status=403;
  await assert.rejects(client.published(),{status:403});
});

test('draft writes carry the exact pin and reject duplicate instances before sending',async()=>{
  const {directory,device}=fixture(),context={projectId:'project',revisionId:'draft'};
  const camera={...createEquipment('north'),auxiliaryMonitoring:createMonitoring('camera')};
  camera.auxiliarySpatial=spatialBinding(camera,'video_intercom');
  directory.equipment.push(camera);
  const calls=[];
  const client=createEquipmentClient(context,async(url,options)=>{
    calls.push(JSON.parse(options.body));
    return new Response(JSON.stringify({...context,schemaVersion:1,operationId:'save',directoryRowVersion:'4',
      revisionRowVersion:'8',contentSha256:'a'.repeat(64),replayed:false}));
  });
  await client.save(directory,'3','7','save');
  assert.deepEqual(calls[0].directory,directory);
  directory.equipment.push({...device,equipmentId:'duplicate'});
  await assert.rejects(client.save(directory,'4','8','save_again'),{status:400});
  assert.equal(calls.length,1);
});
