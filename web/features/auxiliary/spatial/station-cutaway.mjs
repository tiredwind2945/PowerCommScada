import {Box3,BoxGeometry,Group,Mesh,MeshStandardMaterial,Spherical,Vector3} from 'three';
import {floorModel,release} from './floor-renderer.mjs';
import {floorEquipment} from './equipment-kit.mjs';

// The diagram occupies the footprint of the bundled building. Each drawing
// retains its own aspect ratio. Height and spacing are deliberately schematic.
export function stationCutaway({layers,box,scene,camera,controls,draw,pose,apply,fitPose,onProject,onPick,kit}){
  const original=pose(),root=new Group(),center=box.getCenter(new Vector3()),size=box.getSize(new Vector3());
  const floors=[],byMesh=new Map(),equipment=[];
  const gap=7.5;
  root.position.set(center.x,box.min.y+.85,center.z);
  function releaseFloors(){
    for(const group of equipment)group.clear();
    release(root);
  }
  try{
    for(const layer of layers){
      const floor=floorModel(layer,false,true);
      floor.group.scale.setScalar(Math.min(size.x/floor.width,size.z/floor.depth));
      floor.group.position.y=floors.length*gap;
      root.add(floor.group);
      for(const mesh of floor.group.children)byMesh.set(mesh,floor.screenId);
      if(kit&&layer.markers?.length){
        const devices=floorEquipment(floor.group,draw);
        equipment.push(devices);
        devices.load(kit);
        devices.update(layer.markers.map(marker=>({...marker,
          anchor:new Vector3(floor.x(marker.x),0,floor.z(marker.y))})));
        floor.group.traverse(mesh=>{if(mesh.userData.hits)byMesh.set(mesh,floor.screenId);});
      }
      const rim=new Mesh(new BoxGeometry(floor.width+.32,.2,floor.depth+.32),new MeshStandardMaterial({color:0,emissive:0x00d6ff}));
      rim.position.y=-.18;
      rim.visible=false;
      floor.group.add(rim);
      floor.rim=rim;
      floors.push(floor);
    }
  }catch(error){releaseFloors();throw error;}
  const bounds=new Box3().setFromObject(root);
  const front=new Vector3(.27,.47,1).normalize();
  const overview=()=>fitPose(bounds,front,1.14);
  const anchor=new Vector3();
  let animation=0,entering=false,hover='';
  function project(){
    const points=[];
    for(const {screenId:id,group,width,depth} of floors){
      // Attach each tag to the front corner of its own slab.
      anchor.set(-width*.46,.4,depth*.46).applyMatrix4(group.matrixWorld).project(camera);
      if(Math.abs(anchor.z)<=1&&Math.abs(anchor.x)<=1&&Math.abs(anchor.y)<=1)
        points.push({id,x:(anchor.x+1)/2,y:(1-anchor.y)/2});
    }
    onProject(points);
  }
  function animate(target,duration,move,complete){
    cancelAnimationFrame(animation);
    controls.enabled=false;
    const start=performance.now(),from=pose();
    const a=new Spherical().setFromVector3(from.position.clone().sub(from.target));
    const b=new Spherical().setFromVector3(target.position.clone().sub(target.target));
    const delta=Math.atan2(Math.sin(b.theta-a.theta),Math.cos(b.theta-a.theta));
    if(window.matchMedia('(prefers-reduced-motion: reduce)').matches)duration=0;
    function step(now){
      const t=duration?Math.min(1,Math.max(0,(now-start)/duration)):1;
      const k=t*t*(3-2*t);
      const point=from.target.clone().lerp(target.target,k);
      const position=new Vector3().setFromSphericalCoords(a.radius+(b.radius-a.radius)*k,
        a.phi+(b.phi-a.phi)*k,a.theta+delta*k).add(point);
      move(k);
      apply({target:point,position});
      if(t<1)animation=requestAnimationFrame(step);
      else{animation=0;controls.enabled=true;complete?.();}
    }
    step(start);
  }
  function spread(k){
    floors.forEach(({group},i)=>{group.position.y=i*(1.7+(gap-1.7)*k);});
  }
  function highlight(id){
    if(id===hover)return;
    hover=id;
    for(const floor of floors)floor.rim.visible=floor.screenId===id;
    for(const [mesh,key] of byMesh){
      if(mesh.userData.hits)continue;
      mesh.material.emissive.setHex(id===key?0x007ba4:0);
      mesh.material.emissiveIntensity=.75;
    }
    draw();
  }
  function enter(id,equipmentId){
    const index=floors.findIndex(item=>item.screenId===id);
    if(index<0||entering)return;
    entering=true;
    highlight(id);
    const target=new Box3().setFromObject(floors[index].group);
    const positions=floors.map(({group})=>group.position.y);
    animate(fitPose(target,new Vector3(.3,1.42,1).normalize(),1.06),280,k=>{
      floors.forEach(({group},i)=>{group.position.y=positions[i]+Math.sign(i-index)*k*24;});
    },()=>onPick(id,equipmentId));
  }
  scene.add(root);
  animate(overview(),480,spread);
  return {
    original,project,enter,highlight,
    fit(){if(!entering){cancelAnimationFrame(animation);controls.enabled=true;spread(1);apply(overview());}},
    hit(ray,select){
      const hit=ray.intersectObject(root,true).find(item=>byMesh.has(item.object));
      const id=byMesh.get(hit?.object);
      if(select&&id)enter(id,hit.object.userData.hits?.[hit.instanceId]?.key);
      return id||'';
    },
    dispose(){
      cancelAnimationFrame(animation);
      controls.enabled=true;
      scene.remove(root);
      releaseFloors();
    },
  };
}
