import {Box3,Group,Mesh,Vector3} from 'three';
import {sceneKit} from './equipment-kit.mjs';

// Metres in the six bundled demonstration rooms, never site coordinates.
// Keep the existing furniture, conduits and enclosures clear of the instruments.
const sizes={indoor:1.33,cooler:1.85,blower:1,axial:.93,jet:1.12,weather:1.65,gasPanel:.84,
  fence:1.68,beam:1.12,fencePanel:1.08,relay:.84,pump:1.35,sump:1.04,level:1.21,core:.9,smoke:.71};
const standing=new Set(['blower','axial','cooler','weather','fencePanel','beam','pump','sump','level']);
function slot(kind,model,i,count){
  const cols=count>3?Math.ceil(count/2):count;
  const row=Math.floor(i/cols);
  const n=row?count-cols:cols;
  const x=(i%cols-(n-1)/2);
  const size=sizes[model]||.68;
  if(kind==='lighting'){
    const lamp=model==='lamp';
    return [x*(n===2?2.86:2.04),2.87-(lamp ? .21 : .54),count>3&&!row?-1.07:.88,lamp?1.78:.77];
  }
  if(kind==='fire'&&model==='smoke')return [count===1?-2.03:x*2.03,2.43,count>3&&!row?-.92:1.12,size];
  if(kind==='environment'){
    if(count<4)return [x*1.98,0,1.7,size];
    return row?[x*1.94,0,2.1,size]:[x*1.94,0,-.64,size];
  }
  if(kind==='security'){
    if(count<4)return [x*2.24,0,2.06,size];
    return row?[x*2.24,0,2.12,size]:[x*1.26+1.12,0,-1.12,Math.min(size,1.06)];
  }
  if(kind==='monitoring')return [x*2.04,0,count>3?row?2.07:.05:1.28,size];
  if(kind==='water')return [x*1.86+.17,0,count>3?row?2.05:.31:1.94,size];
  return [x*1.65,0,row?2.08:.84,size];
}

// Each visible device owns a distinct pick target and highlight material.
// Shared geometry lives for one viewport; changing group never reloads the GLB.
export async function roomEquipment(kind,room,manifest,signal){
  const kit=await sceneKit(signal);
  signal.throwIfAborted();
  const root=new Group(),ids=new Map(),bounds=new Map(),bodies=new Map();
  const hidden=new Set(manifest.instances.map(item=>item.node));
  if(kind==='environment'){
    hidden.delete('aux_control_cabinet_assembly');
    for(const key of ['probe_cord','leak_test_pan'])hidden.add(key);
  }
  if(kind==='monitoring'){
    hidden.delete('transformer');hidden.delete('gas_insulated_bay');
  }
  const scenery=new Map();
  for(const name of hidden){
    const node=room.getObjectByName(name);
    if(node)scenery.set(node,node.visible);
  }
  const desk=kind==='environment'?room.getObjectByName('operator_station'):null;
  const original=desk?.position.clone();
  let previous='',active=false;
  function clear(){
    for(const mesh of bodies.values())mesh.material.dispose();
    ids.clear();bounds.clear();bodies.clear();root.clear();
  }
  signal.addEventListener('abort',clear,{once:true});
  function setGroup(placements){
    const signature=JSON.stringify(placements);
    if(previous===signature)return false;
    previous=signature;active=!!placements;
    clear();
    for(const [node,visible] of scenery)node.visible=!active&&visible;
    if(desk){
      desk.position.copy(original);
      if(active)desk.position.add(new Vector3(-.81,0,-1.41));
    }
    if(!active)return true;
    for(const [i,{instanceId,model}] of placements.entries()){
      const geo=kit.geometries.get(model);
      if(!geo)throw Error('缺少场景设备外形');
      const [x,y,z,size]=slot(kind,model,i,placements.length);
      const stand=!y&&!standing.has(model);
      let height=y+.015;
      if(stand){
        const support=new Mesh(kit.geometries.get('support'),kit.material);
        support.scale.setScalar(model==='fence'?1.03:.83);
        support.position.set(x,height,z);
        support.castShadow=true;support.receiveShadow=true;
        height+=support.scale.y;
        root.add(support);ids.set(support,instanceId);
      }
      const body=new Mesh(geo,kit.material.clone());
      body.scale.setScalar(size);
      body.position.set(x,height,z);
      if(model==='jet')body.rotation.y=Math.PI/2;
      body.name=instanceId;
      body.castShadow=true;body.receiveShadow=true;
      root.add(body);ids.set(body,instanceId);bodies.set(instanceId,body);
      bounds.set(instanceId,new Box3().setFromObject(body));
    }
    return true;
  }
  function paint(selected,hover,tones,palette){
    for(const [id,mesh] of bodies){
      const emphasis=id===selected||id===hover;
      const color=emphasis?0x00b9ff:palette[tones[id]];
      mesh.material.emissive.setHex(color||0);
      mesh.material.emissiveIntensity=id===selected ? .37 : id===hover ? .21 : tones[id]==='normal' ? .025 : .26;
    }
  }
  return {root,ids,bounds,setGroup,paint,get active(){return active;}};
}
