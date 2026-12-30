import {Color,Group,InstancedMesh,Matrix4,MeshStandardMaterial} from 'three';
import {readModel,disposeModel} from './read-model.mjs';
import url from './devices.glb?url';
import sceneUrl from './scene-kit.glb?url';

const sha256='cc2a5850946253b0e23e22600404b79ea277537e747e15ce59a40873f1096b49';
const sceneHash='80246c97cccb9147d0c326bafe0aeeca72bc84f72415dad7d2ca1fa429c1e971';

export async function equipmentKit(signal){
  const library=await readModel(url,{sha256},signal);
  const geometries=new Map();
  library.traverse(node=>{
    if(node.isMesh&&node.name.startsWith('kit_'))geometries.set(node.name.slice(4),node.geometry);
  });
  const material=new MeshStandardMaterial({vertexColors:true,roughness:.62,metalness:.14});
  signal.addEventListener('abort',()=>{disposeModel(library);material.dispose();},{once:true});
  return {material,geometries};
}

export async function sceneKit(signal){
  const kit=await equipmentKit(signal);
  signal.throwIfAborted();
  const library=await readModel(sceneUrl,{sha256:sceneHash},signal);
  signal.addEventListener('abort',()=>disposeModel(library),{once:true});
  library.traverse(node=>{
    if(node.isMesh&&node.name.startsWith('kit_'))kit.geometries.set(node.name.slice(4),node.geometry);
  });
  return kit;
}

// Each repeated family costs a single draw call. Instanced indices are local
// to this filtered set of placements, never identifiers in the live catalog.
export function floorEquipment(scene,draw){
  const group=new Group(),matrix=new Matrix4(),white=new Color(),highlight=new Color(1.1,2,2.4);
  let kit,placements=[],signature='',chosen='';
  scene.add(group);
  function clear(){
    for(const child of group.children)child.dispose();
    group.clear();
  }
  function paint(){
    for(const mesh of group.children){
      mesh.userData.hits.forEach(({key},i)=>mesh.setColorAt(i,key===chosen?highlight:white));
      mesh.instanceColor.needsUpdate=true;
    }
    draw();
  }
  function build(){
    clear();
    if(!kit)return;
    const batches=new Map();
    for(const point of placements){
      if(!kit.geometries.has(point.model))continue;
      if(!batches.has(point.model))batches.set(point.model,[]);
      batches.get(point.model).push(point);
    }
    for(const [kind,points] of batches){
      const mesh=new InstancedMesh(kit.geometries.get(kind),kit.material,points.length);
      mesh.userData.hits=points.map(({anchor,equipmentId,roomKey},i)=>{
        const scale=['pump','cooler','lamp','jet'].includes(kind) ? .79 : .54;
        mesh.setMatrixAt(i,matrix.makeScale(scale,scale,scale).setPosition(anchor.x,.025,anchor.z));
        return {type:'device',key:equipmentId,room:roomKey};
      });
      group.add(mesh);
    }
    paint();
  }
  return {
    load(value){kit=value;build();},
    update(next,selected){
      const key=JSON.stringify(next.map(p=>[p.key,p.equipmentId,p.model,p.roomKey,p.anchor.x,p.anchor.z]));
      const change=chosen!==selected;
      chosen=selected;
      if(signature!==key){signature=key;placements=next;build();}
      else if(change)paint();
    },
    hit(ray){
      const target=ray.intersectObjects(group.children,false)[0];
      return target?.object.userData.hits[target.instanceId];
    },
    clear,
  };
}
