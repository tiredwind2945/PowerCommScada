import {
  Box3,BoxGeometry,Color,CylinderGeometry,DirectionalLight,DoubleSide,Group,HemisphereLight,InstancedMesh,
  Mesh,MeshBasicMaterial,MeshStandardMaterial,Object3D,OrthographicCamera,PCFSoftShadowMap,Raycaster,
  Scene,Shape,ShapeGeometry,SphereGeometry,TorusGeometry,Vector2,Vector3,WebGLRenderer,
} from 'three';
import {OrbitControls} from 'three/addons/controls/OrbitControls.js';

const elevation=1.55,wallWidth=.135;
const colors={normal:0x00865d,alarm:0xeb3046,warning:0xec890c,offline:0x737e96};
const initial=new Vector3(.30,1.42,1).normalize(),exploded=new Vector3(.46,.66,1).normalize();

function release(root){
  const resources=new Set();
  root.traverse(object=>{
    if(!object.isMesh)return;
    if(object.isInstancedMesh)object.dispose();
    resources.add(object.geometry);resources.add(object.material);
  });
  for(const resource of resources)resource.dispose();
  root.clear();
}

function floorModel({geometry,screenId,label},selected,stacked){
  const {walls,doors,windows,bounds,zones}=geometry;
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
  const base=new Mesh(box,new MeshStandardMaterial({color:selected?0xc0d2df:0x91a7b9}));
  base.scale.set(width,.23,depth);
  base.position.y=-.12;
  base.receiveShadow=true;
  base.userData.hit={type:'floor',key:screenId};
  group.add(base);
  if(stacked)hits.push(base);
  piece(selected?0x00a7cd:0x526f8a,0,-.28,0,width+.045,.09,depth+.045);
  piece(0x324d67,0,-.39,0,width-.08,.15,depth-.08);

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
    mesh.castShadow=!stacked;
    for(const [i,[px,py,pz,w,h,d,angle]] of instances.entries()){
      dummy.position.set(px,py,pz);dummy.rotation.y=angle;dummy.scale.set(w,h,d);dummy.updateMatrix();
      mesh.setMatrixAt(i,dummy.matrix);
    }
    group.add(mesh);
  }
  return {group,rooms,hits,x,z,label,screenId,width,depth};
}

function markerLayer(floor,count){
  const layer=new Group(),data=[],dummy=new Object3D(),color=new Color();
  const make=(geometry,material)=>new InstancedMesh(geometry,material,count);
  const posts=make(new CylinderGeometry(.025,.036,1,6),new MeshBasicMaterial({color:0x40546b}));
  const rings=make(new TorusGeometry(.95,.21,6,18),new MeshBasicMaterial());
  const pins=make(new SphereGeometry(.78,14,9),new MeshBasicMaterial());
  layer.add(posts,rings,pins);
  let dirty=true,lastZoom=0;
  function update(items,selected){
    let changed=false;
    for(const [i,item] of items.entries()){
      const chosen=item.equipmentId===selected,prev=data[i];
      const {x,y,tone,provisional,equipmentId}=item;
      if(prev&&prev.hit.key===equipmentId&&prev.x===x&&prev.y===y&&prev.chosen===chosen
        &&prev.provisional===provisional&&prev.tone===tone)continue;
      const anchor=new Vector3(floor.x(x),chosen?2.19:1.83,floor.z(y));
      dummy.position.copy(anchor);dummy.position.y/=2;
      dummy.rotation.set(0,0,0);dummy.scale.set(1,anchor.y,1);dummy.updateMatrix();
      posts.setMatrixAt(i,dummy.matrix);
      rings.setColorAt(i,color.setHex(chosen?0x11e6ff:provisional?0xffb324:0xffffff));
      pins.setColorAt(i,color.setHex(colors[tone]||colors.offline));
      data[i]={x,y,chosen,tone,provisional,anchor,hit:{type:'device',key:equipmentId}};
      changed=true;
    }
    if(changed){
      posts.instanceMatrix.needsUpdate=true;posts.boundingSphere=null;
      pins.instanceColor.needsUpdate=true;rings.instanceColor.needsUpdate=true;
      dirty=true;
    }
    return changed;
  }
  // Keep the picking area legible in a whole-floor view. Measurement updates
  // reuse the instanced meshes, even while rotating or changing selection.
  function face(camera){
    if(!dirty&&lastZoom===camera.zoom&&dummy.quaternion.equals(camera.quaternion))return;
    lastZoom=camera.zoom;dirty=false;
    const radius=Math.min(.48,Math.max(.12,5.6/camera.zoom));
    dummy.quaternion.copy(camera.quaternion);
    for(const [i,{anchor,chosen}] of data.entries()){
      dummy.position.copy(anchor);dummy.scale.setScalar(chosen?radius*1.4:radius);dummy.updateMatrix();
      rings.setMatrixAt(i,dummy.matrix);pins.setMatrixAt(i,dummy.matrix);
    }
    for(const mesh of [rings,pins]){mesh.instanceMatrix.needsUpdate=true;mesh.boundingSphere=null;}
  }
  return {layer,targets:[rings,pins],data,update,face};
}

export function mountFloorViewport(host,{signal,onProject,onSelect,onFail,onHover}){
  const canvas=document.createElement('canvas');
  const context=canvas.getContext('webgl2',{antialias:true,alpha:true});
  if(!context)throw Error('WebGL 2 unavailable');
  const renderer=new WebGLRenderer({canvas,context,alpha:true,antialias:true});
  const scene=new Scene(),camera=new OrthographicCamera(-1,1,1,-1,.1,420);
  const controls=new OrbitControls(camera,canvas);
  const building=new Group(),light=new DirectionalLight(0xfff7e9,2.08);
  const pointer=new Vector2(),ray=new Raycaster();
  let floors=[],active,markers,frame=0,hoverFrame=0,press,fitBox,spacing=10;
  const observer=new ResizeObserver(resize);
  signal.addEventListener('abort',()=>{
    observer.disconnect();cancelAnimationFrame(frame);cancelAnimationFrame(hoverFrame);
    controls.dispose();release(building);light.shadow.dispose();renderer.dispose();
    if(!context.isContextLost())renderer.forceContextLoss();
    canvas.remove();
  },{once:true});
  canvas.addEventListener('webglcontextlost',event=>{event.preventDefault();onFail();},{signal});
  canvas.setAttribute('aria-label','三维楼层。拖动旋转，滚轮缩放，右键平移，单击选择。');
  host.appendChild(canvas);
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
        markers?.face(camera);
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
          for(const {anchor,hit} of markers?.data||[])project('device:'+hit.key,anchor);
        }
        onProject(points);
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
    if(!w||!h)return;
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
    release(building);markers=null;fitBox=null;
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
  function update(devices,selected,rooms,roomKey){
    if(!active||floors.length!==1)return;
    if(markers&&markers.data.length!==devices.length){
      building.remove(markers.layer);release(markers.layer);markers=null;
    }
    if(devices.length&&!markers){
      markers=markerLayer(active,devices.length);
      building.add(markers.layer);
    }
    markers?.update(devices,selected);
    for(const [key,{mesh,fill}] of active.rooms){
      const room=rooms.get(key);
      mesh.material.color.setHex(key===roomKey?0x74d8ec:room?.alarms?0xffb9b2:fill);
    }
    draw();
  }
  function focus(roomKey,id){
    const point=id&&markers?.data.find(item=>item.hit.key===id);
    if(point)frameBox(new Box3().setFromCenterAndSize(point.anchor,new Vector3(8,6,7)));
    else if(roomKey&&active?.rooms.has(roomKey))frameBox(active.rooms.get(roomKey).box);
    else reset();
  }
  function hit(event){
    const rect=canvas.getBoundingClientRect();
    pointer.set((event.clientX-rect.left)*2/rect.width-1,1-(event.clientY-rect.top)*2/rect.height);
    ray.setFromCamera(pointer,camera);
    if(markers){
      const marker=ray.intersectObjects(markers.targets,false)[0];
      if(marker)return markers.data[marker.instanceId].hit;
    }
    return ray.intersectObjects(floors.flatMap(floor=>floor.hits),false)[0]?.object.userData.hit;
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
      onHover(target?.type==='device'?target.key:'');
    });
  },{signal});
  canvas.addEventListener('pointerup',event=>{
    if(press?.id===event.pointerId)onSelect(hit(event));
    press=null;
  },{signal});
  canvas.addEventListener('pointercancel',()=>{press=null;},{signal});
  canvas.addEventListener('pointerleave',()=>onHover(''),{signal});
  observer.observe(host);resize();
  return {build,update,separate,reset,focus,redraw:draw,zoom(factor){
    camera.zoom=Math.min(controls.maxZoom,Math.max(controls.minZoom,camera.zoom*factor));
    camera.updateProjectionMatrix();draw();
  }};
}
