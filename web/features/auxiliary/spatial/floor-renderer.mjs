import {
  Box3,BoxGeometry,DirectionalLight,DoubleSide,Group,HemisphereLight,InstancedMesh,
  Mesh,MeshStandardMaterial,Object3D,OrthographicCamera,PCFSoftShadowMap,Raycaster,
  Scene,Shape,ShapeGeometry,Vector2,Vector3,WebGLRenderer,
} from 'three';
import {equipmentKit,floorEquipment} from './equipment-kit.mjs';
import {furnishFloor} from './station-structure.mjs';
import {OrbitControls} from 'three/addons/controls/OrbitControls.js';

const elevation=1.55,wallWidth=.135;
const initial=new Vector3(.30,1.42,1).normalize(),exploded=new Vector3(.46,.66,1).normalize();

export function release(root){
  const resources=new Set();
  root.traverse(object=>{
    if(!object.isMesh)return;
    if(object.isInstancedMesh)object.dispose();
    resources.add(object.geometry);resources.add(object.material);
  });
  for(const resource of resources)resource.dispose();
  root.clear();
}

export function floorModel({geometry,screenId,label},selected,stacked){
  const {walls,doors,windows,bounds,zones,cutaway}=geometry;
  const [left,top,right,bottom]=bounds;
  const scale=28/Math.max(right-left,bottom-top);
  const x=value=>(value-(left+right)/2)*scale,z=value=>(value-(top+bottom)/2)*scale;
  const width=(right-left)*scale+.8,depth=(bottom-top)*scale+.8;
  const group=new Group(),rooms=new Map(),hits=[],boxes=new Map();
  const box=new BoxGeometry(1,1,1);
  // Batch elements by finish. Long drawings still use one draw call for
  // each finish, regardless of the number of PDF line segments.
  function piece(color,px,py,pz,w,h,d,angle=0){
    if(!boxes.has(color))boxes.set(color,[]);
    boxes.get(color).push([px,py,pz,w,h,d,angle]);
  }
  function line(segment,color,y,h,thickness){
    const {a,b}=segment,dx=(b[0]-a[0])*scale,dz=(b[1]-a[1])*scale;
    const length=Math.hypot(dx,dz);
    if(length<.008)return;
    piece(color,x((a[0]+b[0])/2),y,z((a[1]+b[1])/2),length+Math.min(thickness*.42,.05),h,thickness,-Math.atan2(dz,dx));
  }
  // A common diagram frame avoids implying surveyed slab contours or height.
  function slab(l,t,r,b){
    const w=r-l,d=b-t,u=(l+r)/2,v=(t+b)/2;
    const base=new Mesh(box,new MeshStandardMaterial({color:selected?0xc0d2df:0x91a7b9}));
    base.scale.set(w,.23,d);
    base.position.set(u,-.12,v);
    base.receiveShadow=true;
    base.userData.hit={type:'floor',key:screenId};
    group.add(base);
    if(stacked)hits.push(base);
    piece(selected||cutaway?0x00a7cd:0x526f8a,u,-.28,v,w+.045,.09,d+.045);
    piece(0x324d67,u,-.39,v,w-.08,.15,d-.08);
  }
  // On 2F leave the double-height bays open, including the narrow radiator
  // rooms along the back wall. Support their upper walls on perimeter beams.
  const voids=cutaway?zones.filter(zone=>zone.void):[];
  const front=voids.find(zone=>zone.name.includes('主变室'));
  const east=voids.find(zone=>zone.name.includes('110kV'));
  if(front&&east){
    const gap=z(east.box[1]);
    let start=-width/2;
    for(const {box} of voids.filter(zone=>zone.name.includes('电抗器')).sort((a,b)=>a.box[0]-b.box[0])){
      slab(start,-depth/2,x(box[0]),gap);
      start=x(box[2]);
    }
    slab(start,-depth/2,width/2,gap);
    slab(-width/2,gap,x(east.box[0]),z(front.box[1]));
    for(const segment of [...walls,...windows]){
      line(segment,0x69849c,-.26,.53,.22);
      line(segment,0x3282a4,-.08,.08,.24);
    }
  }else slab(-width/2,-depth/2,width/2,depth/2);

  for(const zone of zones){
    if(zone.void||zone.points.length<3)continue;
    const shape=new Shape(zone.points.map(([u,v])=>new Vector2(x(u),-z(v))));
    const fill=/走廊|楼梯|门厅/.test(zone.name)?0xe2d4b7:0xdce8ed;
    const mesh=new Mesh(new ShapeGeometry(shape),new MeshStandardMaterial({color:fill,side:DoubleSide}));
    mesh.rotation.x=-Math.PI/2;
    mesh.position.y=.008;
    mesh.receiveShadow=true;
    mesh.userData.hit={type:'room',key:zone.key};
    group.add(mesh);
    const [l,t,r,b]=zone.box;
    const [u,v]=zone.anchor||[(l+r)/2,(t+b)/2];
    rooms.set(zone.key,{mesh,fill,anchor:new Vector3(x(u),.45,z(v)),
      box:new Box3(new Vector3(x(l),0,z(t)),new Vector3(x(r),elevation,z(b)))});
    if(!stacked)hits.push(mesh);
  }
  for(const segment of walls){
    line(segment,0xb1c3d1,elevation/2,elevation,wallWidth);
    line(segment,0xf5faff,elevation+.025,.05,wallWidth+.025);
    line(segment,0x627e98,.094,.17,wallWidth+.025);
  }
  for(const segment of windows){
    line(segment,0x789ab3,.29,.58,.095);
    line(segment,0x59c9e9,.94,.72,.042);
    line(segment,0x237da1,1.32,.045,.095);
  }
  // The original door layer contains leaf edges AND swing arcs. Keep short
  // arc segments on the floor instead of extruding them into curved walls.
  for(const segment of doors){
    const {a,b}=segment;
    const length=scale*Math.hypot(b[0]-a[0],b[1]-a[1]);
    if(length<.34)line(segment,0xa57440,.035,.03,.035);
    else{
      line(segment,0xbb8b57,.53,1.06,.059);
      line(segment,0xe9c589,1.08,.045,.072);
    }
  }
  const dummy=new Object3D();
  for(const [color,instances] of boxes){
    const mesh=new InstancedMesh(box,new MeshStandardMaterial({color,roughness:.83}),instances.length);
    mesh.receiveShadow=true;
    mesh.castShadow=!stacked||cutaway;
    for(const [i,[px,py,pz,w,h,d,angle]] of instances.entries()){
      dummy.position.set(px,py,pz);dummy.rotation.y=angle;dummy.scale.set(w,h,d);dummy.updateMatrix();
      mesh.setMatrixAt(i,dummy.matrix);
    }
    group.add(mesh);
  }
  const floor={group,rooms,hits,x,z,label,screenId,width,depth};
  if(cutaway)furnishFloor(floor,geometry);
  return floor;
}

export function mountFloorViewport(host,{signal,onProject,onSelect,onFail}){
  const canvas=document.createElement('canvas');
  const context=canvas.getContext('webgl2',{antialias:true,alpha:true});
  if(!context)throw Error('WebGL 2 unavailable');
  const renderer=new WebGLRenderer({canvas,context,alpha:true,antialias:true});
  const scene=new Scene(),camera=new OrthographicCamera(-1,1,1,-1,.1,420);
  const controls=new OrbitControls(camera,canvas);
  const building=new Group(),light=new DirectionalLight(0xfff7e9,2.08);
  const pointer=new Vector2(),ray=new Raycaster();
  let floors=[],active,markers=[],frame=0,hoverFrame=0,press,fitBox,spacing=10;
  const observer=new ResizeObserver(resize);
  const equipment=floorEquipment(scene,draw);
  let requested=false;
  signal.addEventListener('abort',()=>{
    observer.disconnect();cancelAnimationFrame(frame);cancelAnimationFrame(hoverFrame);
    controls.dispose();equipment.clear();release(building);light.shadow.dispose();renderer.dispose();
    if(!context.isContextLost())renderer.forceContextLoss();
    canvas.remove();
  },{once:true});
  canvas.addEventListener('webglcontextlost',event=>{event.preventDefault();onFail();},{signal});
  canvas.setAttribute('aria-label','三维楼层。拖动旋转，滚轮缩放，右键平移，单击选择。');
  host.appendChild(canvas);
  // Overlay buttons share the viewport's wheel zoom. Leave the chooser scrollable.
  host.parentElement.addEventListener('wheel',event=>{
    if(event.target.closest('.floor3d-labels>button')){
      event.preventDefault();
      canvas.dispatchEvent(new WheelEvent('wheel',event));
    }
  },{signal,passive:false});
  renderer.setPixelRatio(Math.min(window.devicePixelRatio||1,2));
  renderer.shadowMap.enabled=true;
  renderer.shadowMap.type=PCFSoftShadowMap;
  renderer.shadowMap.autoUpdate=false;
  light.position.set(-9,25,11);light.castShadow=true;
  Object.assign(light.shadow.camera,{left:-23,right:23,top:23,bottom:-23,near:.1,far:64});
  light.shadow.camera.updateProjectionMatrix();
  light.shadow.mapSize.set(2048,2048);
  light.shadow.normalBias=.017;light.shadow.bias=-.0004;
  scene.add(building,light,new HemisphereLight(0xf0f9ff,0x94aaca,1.85));
  controls.maxPolarAngle=Math.PI*.478;
  controls.minPolarAngle=.035;
  controls.screenSpacePanning=true;
  controls.addEventListener('change',draw);

  function draw(){
    if(frame||signal.aborted)return;
    frame=requestAnimationFrame(()=>{
      frame=0;
      try{
        if(!active)return;
        renderer.render(scene,camera);
        const points=new Map();
        function project(key,anchor){
          const p=anchor.clone().project(camera);
          if(Math.abs(p.x)<=1&&Math.abs(p.y)<=1&&Math.abs(p.z)<=1)
            points.set(key,{x:(p.x+1)*canvas.clientWidth/2,y:(1-p.y)*canvas.clientHeight/2});
        }
        if(floors.length>1){
          for(const floor of floors)project('floor:'+floor.screenId,new Vector3(-floor.width/2,floor.group.position.y+.7,floor.depth/2));
        }else{
          for(const [key,{anchor}] of active.rooms)project('room:'+key,anchor);
          for(const marker of markers)project('device:'+marker.key,marker.anchor);
        }
        onProject(points,camera.zoom*28/Math.max(1,canvas.clientWidth));
      }catch{onFail();}
    });
  }
  function frameBox(box,resetAngle=false){
    if(!box||!canvas.clientWidth||!canvas.clientHeight)return;
    fitBox=box;
    const direction=resetAngle?(floors.length>1?exploded:initial):camera.position.clone().sub(controls.target).normalize();
    box.getCenter(controls.target);
    camera.position.copy(controls.target).addScaledVector(direction,170);
    camera.lookAt(controls.target);
    camera.updateMatrixWorld();
    const view=box.clone().applyMatrix4(camera.matrixWorldInverse),size=view.getSize(new Vector3());
    const zoom=Math.min(canvas.clientWidth/Math.max(3,size.x),canvas.clientHeight/Math.max(3,size.y));
    camera.zoom=zoom*(floors.length>1 ? .86 : .92);
    controls.minZoom=Math.max(.25,zoom*.22);controls.maxZoom=Math.max(zoom*4,canvas.clientWidth/4);
    camera.updateProjectionMatrix();controls.update();draw();
  }
  function reset(){
    if(!floors.length)return;
    const box=new Box3();
    for(const floor of floors){
      const y=floor.group.position.y;
      box.expandByPoint(new Vector3(-floor.width/2,y-.48,-floor.depth/2));
      box.expandByPoint(new Vector3(floor.width/2,y+2.35,floor.depth/2));
    }
    frameBox(box,true);
  }
  function resize(){
    const {clientWidth:w,clientHeight:h}=host;
    // A hidden tab has no usable viewport. On reveal, fit the entire floor
    // to its new dimensions instead of applying the previous room's bounds.
    if(!w||!h){fitBox=null;return;}
    renderer.setSize(w,h,false);
    Object.assign(camera,{left:-w/2,right:w/2,top:h/2,bottom:-h/2});
    if(fitBox)frameBox(fitBox);else reset();
  }
  function separate(distance){
    spacing=distance;
    floors.forEach((floor,index)=>{floor.group.position.y=(index-(floors.length-1)/2)*spacing;});
    reset();
  }
  function build(layers,current){
    release(building);markers=[];equipment.update([]);fitBox=null;
    floors=layers.map(layer=>{
      const floor=floorModel(layer,layer.screenId===current,layers.length>1);
      building.add(floor.group);
      return floor;
    });
    active=floors.find(floor=>floor.screenId===current);
    if(!active)throw Error('Missing active drawing');
    light.castShadow=floors.length===1;
    renderer.shadowMap.needsUpdate=true;
    separate(spacing);
  }
  function update(devices,rooms,roomKey,selectedId,onlyIssues){
    if(!active||floors.length!==1)return;
    // Keep a separate projected anchor per placement, even for a repeated device.
    markers=devices.map(({key,equipmentId,roomKey,x,y,model,priority})=>({key,equipmentId,roomKey,model,priority,
      anchor:new Vector3(active.x(x),model ? .76 : .12,active.z(y))}));
    if(!requested&&markers.some(m=>m.model)){
      requested=true;
      // Missing artwork does not invalidate published coordinates or labels.
      equipmentKit(signal).then(kit=>{if(!signal.aborted)equipment.load(kit);}).catch(()=>{});
    }
    equipment.update(onlyIssues?markers.filter(m=>m.priority<3):markers,selectedId);
    for(const [key,{mesh,fill}] of active.rooms){
      const room=rooms.get(key);
      mesh.material.color.setHex(room?.alarms?0xffc4bd:key===roomKey?0x9edfed:fill);
    }
    draw();
  }
  function focus(roomKey,id){
    const room=active?.rooms.get(roomKey);
    const members=markers.filter(item=>item.roomKey===roomKey);
    const point=id&&(members.find(item=>item.equipmentId===id)||markers.find(item=>item.equipmentId===id));
    if(point){
      const projected=point.anchor.clone().project(camera);
      if(Math.abs(projected.x)<=1&&Math.abs(projected.y)<=1&&Math.abs(projected.z)<=1)return;
      // Reveal off-screen equipment by translating the current orbit, without
      // replacing the operator's tilt or zoom with a new room fit.
      camera.position.add(point.anchor).sub(controls.target);
      controls.target.copy(point.anchor);
      controls.update();draw();return;
    }

    if(room){
      // Keep neighbouring devices in view when switching between readings.
      const box=room.box.clone();
      if(members.length>1){
        const area=new Box3().setFromPoints(members.map(item=>item.anchor)).expandByVector(new Vector3(1.65,1.5,1.25));
        if(area.intersectsBox(box))box.intersect(area);
      }
      for(const item of members)box.expandByPoint(item.anchor);
      frameBox(box);
    }else reset();
  }
  function hit(event){
    const rect=canvas.getBoundingClientRect();
    pointer.set((event.clientX-rect.left)*2/rect.width-1,1-(event.clientY-rect.top)*2/rect.height);
    ray.setFromCamera(pointer,camera);
    return equipment.hit(ray)??ray.intersectObjects(floors.flatMap(floor=>floor.hits),false)[0]?.object.userData.hit;
  }
  canvas.addEventListener('pointerdown',event=>{
    press=event.button===0&&event.isPrimary?{id:event.pointerId,x:event.clientX,y:event.clientY}:null;
  },{signal});
  canvas.addEventListener('pointermove',event=>{
    if(press&&Math.hypot(event.clientX-press.x,event.clientY-press.y)>4)press=null;
    if(!event.buttons&&event.pointerType==='mouse'&&!hoverFrame)hoverFrame=requestAnimationFrame(()=>{
      hoverFrame=0;
      const target=hit(event);
      canvas.toggleAttribute('data-pick',!!target);
    });
  },{signal});
  canvas.addEventListener('pointerup',event=>{
    if(press?.id===event.pointerId)onSelect(hit(event));
    press=null;
  },{signal});
  canvas.addEventListener('pointercancel',()=>{press=null;},{signal});
  observer.observe(host);resize();
  return {build,update,separate,reset,focus,zoom(factor){
    camera.zoom=Math.min(controls.maxZoom,Math.max(controls.minZoom,camera.zoom*factor));
    camera.updateProjectionMatrix();draw();
  }};
}
