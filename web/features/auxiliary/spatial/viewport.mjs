import {
  Box3,Color,DirectionalLight,HemisphereLight,Matrix4,PCFSoftShadowMap,PerspectiveCamera,
  Raycaster,Scene,Vector2,Vector3,WebGLRenderer,
} from 'three';
import {OrbitControls} from 'three/addons/controls/OrbitControls.js';
import {stationCutaway} from './station-cutaway.mjs';
import {disposeModel,readModel} from './read-model.mjs';

function indexModel(model,manifest){
  const ids=new Map(),bounds=new Map(),materials=new Map();
  function register(name,id){
    const root=model.getObjectByName(name);
    if(!root)throw Error('Missing model node');
    const box=bounds.get(id)||new Box3();
    bounds.set(id,box.expandByObject(root));
    root.traverse(node=>{
      if(!node.isMesh)return;
      ids.set(node,id);
      const highlight=node.material.clone();
      highlight.emissive=new Color();
      materials.set(node,{normal:node.material,highlight});
    });
  }
  if(manifest.overview){
    // The exported roof is at ground-storey height. The two upper storeys
    // share the building selection. Their number is illustrative only.
    model.getObjectByName('control_roof').position.y=2*manifest.storeyHeight;
    for(const name of ['control_floor_2','control_floor_3','control_roof'])register(name,'controlBuilding');
  }
  for(const item of manifest.instances)register(item.node,item.id);
  bounds.set('',new Box3().setFromObject(model));
  return {ids,bounds,materials};
}

const palette={normal:0x049877,danger:0xeb3028,warning:0xff9700,unknown:0x8393a3};
export async function mountSpatial(host,{manifest,url,signal,onSelect,onProject,fail,stationCamera,deviceScene}){
  const canvas=document.createElement('canvas');
  const context=canvas.getContext('webgl2',{antialias:true,alpha:true});
  if(!context){fail('当前环境不支持 WebGL 2，已返回常规视图。');return;}
  canvas.setAttribute('aria-label',manifest.label+'示意。拖动旋转，滚轮缩放，单击选择。');
  const renderer=new WebGLRenderer({canvas,context,antialias:true,alpha:true});
  const scene=new Scene(),camera=new PerspectiveCamera(manifest.fieldOfView,1,.01,1200);
  host.appendChild(canvas);
  const controls=new OrbitControls(camera,canvas);
  const light=new DirectionalLight(0xfff6e6,2.15);
  const radius=manifest.overview?55:5.6;
  let model,index,frame=0,hoverFrame=0,observer,building,room,fitted=false;
  function dispose(){
    if(stationCamera&&index&&fitted)stationCamera.current=building?.original||pose();
    building?.dispose();building=null;
    observer?.disconnect();
    cancelAnimationFrame(frame);
    cancelAnimationFrame(hoverFrame);
    controls.dispose();
    light.shadow.dispose();
    if(index)for(const [node,{normal,highlight}] of index.materials){
      node.material=normal;
      highlight.dispose();
    }
    if(model)disposeModel(model);
    renderer.dispose();
    if(!context.isContextLost())renderer.forceContextLoss();
    canvas.remove();
  }
  signal.addEventListener('abort',dispose,{once:true});
  canvas.addEventListener('webglcontextlost',event=>{
    event.preventDefault();
    fail('三维显示中断，已返回常规视图。');
  },{signal});
  model=await readModel(url,manifest,signal);
  if(signal.aborted){disposeModel(model);return;}
  index=indexModel(model,manifest);
  if(deviceScene){
    const {roomEquipment}=await import('./room-equipment.mjs');
    signal.throwIfAborted();
    room=await roomEquipment(deviceScene,model,manifest,signal);
    signal.throwIfAborted();
    scene.add(room.root);
  }
  model.traverse(node=>{if(node.isMesh){node.castShadow=true;node.receiveShadow=true;}});
  scene.add(model,light,new HemisphereLight(0xf1f8ff,0xb5c7db,1.92));
  light.position.set(-.56,1,.64).multiplyScalar(radius*1.6);
  light.castShadow=true;
  Object.assign(light.shadow.camera,{left:-radius,right:radius,top:radius,bottom:-radius,near:.1,far:radius*4});
  light.shadow.camera.updateProjectionMatrix();
  light.shadow.mapSize.set(2048,2048);
  light.shadow.normalBias=radius*.001;
  light.shadow.bias=-.00025;
  renderer.shadowMap.enabled=true;
  renderer.shadowMap.type=PCFSoftShadowMap;
  renderer.shadowMap.autoUpdate=false;
  renderer.shadowMap.needsUpdate=true;
  renderer.setPixelRatio(Math.min(window.devicePixelRatio||1,2));
  controls.enablePan=false;
  controls.minPolarAngle=.05;
  controls.maxPolarAngle=Math.PI*.482;
  controls.minDistance=radius*.06;
  controls.maxDistance=radius*20;

  const anchor=new Vector3(),clip=new Matrix4(),body=new Box3();
  const boundsFor=id=>room?.bounds.get(id)||index.bounds.get(id);
  function project(){
    if(building){building.project();return;}
    const points=[];
    if(room?.active)clip.multiplyMatrices(camera.projectionMatrix,camera.matrixWorldInverse);
    for(const id of Object.keys(tones)){
      const box=boundsFor(id);
      if(!box)continue;
      box.getCenter(anchor);
      anchor.y=box.max.y;
      anchor.project(camera);
      if(Math.abs(anchor.z)>1||Math.abs(anchor.x)>1||Math.abs(anchor.y)>1)continue;
      const point={id,x:(anchor.x+1)/2,y:(1-anchor.y)/2};
      if(room?.active){
        body.copy(box).applyMatrix4(clip);
        point.rect={left:(1+body.min.x)/2,right:(1+body.max.x)/2,top:(1-body.max.y)/2,bottom:(1-body.min.y)/2};
      }
      points.push(point);
    }
    onProject(points);
  }
  function draw(){
    if(frame||signal.aborted)return;
    frame=requestAnimationFrame(()=>{
      frame=0;
      try{renderer.render(scene,camera);project();}
      catch{fail('三维渲染失败，已返回常规视图。');}
    });
  }
  controls.addEventListener('change',draw);
  const forward=deviceScene?new Vector3(.28,.73,1).normalize():new Vector3().fromArray(manifest.direction).normalize();
  function fitPose(box,direction,padding){
    const right=new Vector3().crossVectors(camera.up,direction).normalize();
    const up=new Vector3().crossVectors(direction,right);
    const half=box.getSize(new Vector3()).multiplyScalar(.5);
    const extent=v=>Math.abs(v.x)*half.x+Math.abs(v.y)*half.y+Math.abs(v.z)*half.z;
    const tan=Math.tan(camera.fov*Math.PI/360);
    const distance=extent(direction)+Math.max(extent(up),extent(right)/camera.aspect)*padding/tan;
    const target=box.getCenter(new Vector3());
    return {target,position:target.clone().addScaledVector(direction,distance)};
  }
  function pose(){
    return {target:controls.target.clone(),position:camera.position.clone()};
  }
  function apply(view){
    controls.target.copy(view.target);
    camera.position.copy(view.position);
    controls.update();
    draw();
  }
  function fit(id){
    if(building){building.fit();return;}
    const box=boundsFor(id);
    if(!box)return;
    const direction=id&&!room?.active?new Vector3().fromArray(manifest.instances.find(item=>item.id===id).direction).normalize():forward;
    apply(fitPose(box,direction,id?1.35:deviceScene ? .94 : 1.04));
  }
  function reveal(id){
    const box=boundsFor(id);
    if(!box)return;
    camera.updateMatrixWorld();
    const target=box.getCenter(new Vector3());
    const point=target.clone().project(camera);
    if(Math.abs(point.x)<=1&&Math.abs(point.y)<=1&&Math.abs(point.z)<=1)return;
    apply({target,position:camera.position.clone().sub(controls.target).add(target)});
  }
  function zoom(ratio){
    if(!controls.enabled)return;
    const distance=Math.max(controls.minDistance,Math.min(controls.maxDistance,controls.getDistance()*ratio));
    camera.position.sub(controls.target).setLength(distance).add(controls.target);
    controls.update();
  }
  let selected='',hover='',tones={};
  function paint(){
    room?.paint(selected,hover,tones,palette);
    for(const [mesh,{normal,highlight}] of index.materials){
      const id=index.ids.get(mesh);
      // The station shell is a navigation aid. Its labels carry aggregate
      // alarms, not the condition of the building, wall or transformer itself.
      const tone=manifest.overview?'':tones[id],color=palette[tone]||0x117af5;
      mesh.material=!building&&(tone||id===selected||id===hover)?highlight:normal;
      if(mesh.material===normal)continue;
      highlight.color.copy(normal.color);
      highlight.emissive.setHex(color);
      if(tone)highlight.color.lerp(highlight.emissive,tone==='unknown' ? .9 : .6);
      highlight.emissiveIntensity=id===selected ? .72 : id===hover ? .43 : .23;
    }
    draw();
  }
  function setDisplay(id,nextTones,placements){
    try{
      if(room?.setGroup(placements)){
        hover='';canvas.removeAttribute('data-pick');renderer.shadowMap.needsUpdate=true;
      }
    }catch{fail('场景设备加载失败，已返回设备列表。');return;}
    selected=boundsFor(id)?id:'';
    tones=nextTones;
    paint();
  }
  function showFloors(layers,onProject,onPick,kit){
    const box=index.bounds.get('controlBuilding');
    if(!box||building||signal.aborted)throw Error('无法展开控制楼');
    enter('');
    const view=stationCutaway({layers,box,scene,camera,controls,draw,pose,apply,fitPose,onProject,onPick,kit});
    building=view;
    // The campus stays visible for orientation. GLB meshes can share finishes,
    // so dim each original colour once and restore it exactly on collapse.
    const colors=new Map();
    model.traverse(mesh=>{
      if(!mesh.isMesh)return;
      for(const material of [index.materials.get(mesh)?.normal||mesh.material].flat()){
        const color=material.color;
        if(!color||colors.has(color))continue;
        colors.set(color,color.clone());
        color.multiplyScalar(.28);
      }
    });
    function shell(visible){
      for(const [mesh,key] of index.ids)if(key==='controlBuilding')mesh.visible=visible;
      renderer.shadowMap.needsUpdate=true;
      paint();
    }
    shell(false);
    return ()=>{
      if(building!==view)return;
      enter('');
      building=null;
      view.dispose();
      for(const [color,original] of colors)color.copy(original);
      shell(true);
      apply(view.original);
    };
  }
  const pointer=new Vector2(),ray=new Raycaster();
  function pick(event,select=false){
    const rect=canvas.getBoundingClientRect();
    pointer.set((event.clientX-rect.left)*2/rect.width-1,1-(event.clientY-rect.top)*2/rect.height);
    ray.setFromCamera(pointer,camera);
    if(building)return building.hit(ray,select);
    if(room?.active){
      const hit=ray.intersectObject(room.root,true)[0];
      return room.ids.get(hit?.object)||'';
    }
    const hit=ray.intersectObject(model,true)[0];
    return index.ids.get(hit?.object)||'';
  }
  let press=null;
  function enter(id){
    cancelAnimationFrame(hoverFrame);hoverFrame=0;
    if(hover===id)return;
    hover=id;canvas.toggleAttribute('data-pick',!!hover);
    if(building)building.highlight(id);
    else paint();
  }
  canvas.addEventListener('pointerdown',e=>{
    press=e.isPrimary&&e.button===0?{id:e.pointerId,x:e.clientX,y:e.clientY}:null;
    enter('');
  },{signal});
  canvas.addEventListener('pointermove',e=>{
    if(press&&Math.hypot(e.clientX-press.x,e.clientY-press.y)>4)press=null;
    if(!e.buttons&&e.pointerType==='mouse'&&!hoverFrame)hoverFrame=requestAnimationFrame(()=>enter(pick(e)));
  },{signal});
  canvas.addEventListener('pointerup',e=>{
    if(press?.id===e.pointerId){
      const id=pick(e,true);
      if(!building||!id)onSelect(id);
    }
    press=null;
  },{signal});
  canvas.addEventListener('pointercancel',()=>{press=null;},{signal});
  canvas.addEventListener('pointerleave',()=>enter(''),{signal});
  function resize(){
    const {clientWidth:w,clientHeight:h}=host;
    if(!w||!h)return;
    renderer.setSize(w,h,false);
    camera.aspect=w/h;camera.updateProjectionMatrix();
    if(!fitted){
      if(stationCamera?.current)apply(stationCamera.current);
      else fit('');
      fitted=true;
    }
    draw();
  }
  observer=new ResizeObserver(resize);
  observer.observe(host);resize();
  return {setDisplay,fit,reveal,zoom,showFloors,highlightFloor:enter,openFloor:id=>building?.enter(id)};
}
