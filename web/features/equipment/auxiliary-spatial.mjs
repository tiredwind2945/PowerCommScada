import catalog from '../../../contracts/equipment/v1/auxiliary-spatial.json' with {type:'json'};

// The catalog groups scenes in v2. Equipment still carries the original v1 pin.
const pinVersion=1;
const fields=['schemaVersion','stationId','sceneId','sceneVersion','modelSha256','instanceId'];
const stationId=value=>typeof value==='string'&&/^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$/.test(value);
const byCategory=new Map(),byProfile=new Map();
for(const scene of catalog.scenes){
  for(const {id,label,categories,profiles} of scene.instances){
    const option=Object.freeze({id,label});
    for(const [rules,index] of [[categories,byCategory],[profiles,byProfile]]){
      for(const rule of rules){
        if(!index.has(rule))index.set(rule,{scene,options:[]});
        const entry=index.get(rule);
        if(entry.scene!==scene)throw Error('同一设备类型不能对应多个三维场景。');
        entry.options.push(option);
      }
    }
  }
}
for(const index of [byCategory,byProfile])for(const entry of index.values())Object.freeze(entry.options);

function choices(device){
  if(!device)return null;
  return Object.hasOwn(device,'auxiliaryMonitoring')
    ?byProfile.get(device.auxiliaryMonitoring?.profileId):byCategory.get(device.category);
}
export const spatialScene=device=>choices(device)?.scene??null;
export const spatialSceneForModule=kind=>catalog.scenes.find(scene=>scene.module===kind)??null;
export const spatialOptions=device=>choices(device)?.options??[];

export function spatialLabel(instanceId,sceneId){
  const matches=catalog.scenes.filter(scene=>sceneId===undefined||scene.id===sceneId)
    .flatMap(scene=>scene.instances.filter(item=>item.id===instanceId));
  return matches.length===1?matches[0].label:'';
}

export function spatialBinding(device,instanceId){
  const scene=spatialScene(device);
  if(!scene||!stationId(device.stationId)||!spatialOptions(device).some(item=>item.id===instanceId))return null;
  return {schemaVersion:pinVersion,stationId:device.stationId,sceneId:scene.id,sceneVersion:scene.version,
    modelSha256:scene.sha256,instanceId};
}

export function spatialCompatibilityError(device){
  const pin=device.auxiliarySpatial;
  if(!pin||spatialScene(device)?.id===pin.sceneId&&spatialOptions(device).some(item=>item.id===pin.instanceId))return '';
  return '新设备类型与现有模型对象不兼容，请先解除三维关联。';
}
export function spatialCategoryError(device,category){
  return spatialCompatibilityError({...device,category});
}

// A replaced model must leave the stored association available for manual review.
function validAssociation(device,link){
  return !!link&&typeof link==='object'&&!Array.isArray(link)&&Object.keys(link).length===fields.length
    &&fields.every(key=>Object.hasOwn(link,key))&&link.schemaVersion===pinVersion
    &&stationId(link.stationId)&&link.stationId===device.stationId
    &&typeof link.sceneVersion==='string'&&/^[0-9]{1,6}\.[0-9]{1,6}\.[0-9]{1,6}$/.test(link.sceneVersion)
    &&typeof link.modelSha256==='string'&&/^[a-f0-9]{64}$/.test(link.modelSha256)
    &&!spatialCompatibilityError(device);
}

export function spatialCurrent(device){
  const link=device?.auxiliarySpatial,scene=spatialScene(device);
  return !!scene&&validAssociation(device,link)&&link.sceneVersion===scene.version&&link.modelSha256===scene.sha256;
}

export function spatialDirectoryErrors(equipment){
  const used=new Set(),errors=new Set();
  for(const device of equipment){
    if(!Object.hasOwn(device,'auxiliarySpatial'))continue;
    const link=device.auxiliarySpatial;
    if(!validAssociation(device,link)){
      errors.add('三维关联无效，请核对设备站点、类型和模型对象，或解除原关联。');
      continue;
    }
    const key=`${link.stationId}/${link.sceneId}/${link.instanceId}`;
    if(used.has(key))errors.add('同站同场景的三维实例不能重复关联。');
    used.add(key);
  }
  return [...errors];
}
