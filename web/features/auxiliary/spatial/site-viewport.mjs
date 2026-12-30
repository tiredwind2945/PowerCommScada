import {
  Box3,CircleGeometry,Color,DirectionalLight,GridHelper,Group,HemisphereLight,InstancedMesh,LoadingManager,
  Mesh,MeshBasicMaterial,Object3D,PCFSoftShadowMap,PerspectiveCamera,PlaneGeometry,Raycaster,Scene,
  ShadowMaterial,Vector2,Vector3,WebGLRenderer,
} from 'three';
import {GLTFLoader} from 'three/addons/loaders/GLTFLoader.js';
import {OrbitControls} from 'three/addons/controls/OrbitControls.js';
import {validateSiteViewport} from './site-glb.mjs';

const initial=new Vector3(.56,.78,1).normalize();
const colors={normal:0x00b889,danger:0xf52f49,warning:0xff980b,unknown:0x7e899e,reference:0xffdb48};

function release(scene){
  const resources=new Set();
  scene.traverse(node=>{
    if(node.geometry)resources.add(node.geometry);
    if(node.material)for(const material of [node.material].flat())resources.add(material);
    if(node.isInstancedMesh)resources.add(node);
    if(node.shadow)resources.add(node.shadow);
  });
  for(const item of resources)item.dispose();
  scene.clear();
}

async function parseModel(bytes,signal){
  signal.throwIfAborted();
  validateSiteViewport(bytes);
  const manager=new LoadingManager();
  manager.setURLModifier(()=>{throw Error('禁止加载外部资源。');});
  let model;
  try{({scene:model}=await new GLTFLoader(manager).parseAsync(bytes,''));}
  catch{throw Error('无法解析现场模型。');}
  try{
    signal.throwIfAborted();
    const box=modelBounds(model);
    return {model,box};
  }catch(error){release(model);throw error;}
}

function modelBounds(model){
  // Recompute bounds from the vertices. Exporters can omit POSITION min/max
  // or leave them stale. Never change the imported nodes' own transforms.
  const geometries=new Set();
  model.traverse(node=>{
    if(!node.isMesh)return;
    node.castShadow=true;node.receiveShadow=true;
    if(geometries.has(node.geometry))return;
    geometries.add(node.geometry);
    node.geometry.computeBoundingBox();
    node.geometry.computeBoundingSphere();
  });
  model.updateMatrixWorld(true);
  // Reuse each primitive's measured bounds across instanced nodes.
  const box=new Box3().setFromObject(model);
  const size=box.getSize(new Vector3()),span=Math.max(size.x,size.y,size.z);
  if(!Number.isFinite(span)||span<=0||!Number.isFinite(20/span))throw Error('现场模型没有可显示的几何范围。');
  return box;
}

function prepare(scene,model,box){
  const size=box.getSize(new Vector3()),span=Math.max(size.x,size.y,size.z);
  // This wrapper is the sole conversion between GLB scene units and display
  // units. Picking inverts only this transform, retaining all GLB root nodes.
  const frame=new Group();
  frame.scale.setScalar(20/span);
  box.getCenter(frame.position).multiplyScalar(-20/span);
  frame.add(model);scene.add(frame);frame.updateMatrixWorld(true);
  size.multiplyScalar(20/span);
  const key=new DirectionalLight(0xfff6e9,2.15),rim=new DirectionalLight(0xace2ff,1.15);
  key.position.set(-11,23,14);
  rim.position.set(9,12,-18);
  key.castShadow=true;
  Object.assign(key.shadow.camera,{left:-18,right:18,top:18,bottom:-18,near:.1,far:55});
  key.shadow.camera.updateProjectionMatrix();
  key.shadow.mapSize.set(2048,2048);
  key.shadow.normalBias=.016;key.shadow.bias=-.00025;
  scene.add(key,rim,new HemisphereLight(0xf1f9ff,0x99adcc,1.8));
  const grid=new GridHelper(32,32,0x55aac7,0x7194aa);
  grid.position.y=-size.y/2-.016;
  grid.material.transparent=true;grid.material.opacity=.18;grid.material.depthWrite=false;
  const base=new Mesh(new PlaneGeometry(32,32),new ShadowMaterial({color:0x0a1b31,opacity:.24}));
  base.receiveShadow=true;base.rotation.x=-Math.PI/2;base.position.y=grid.position.y+.003;
  scene.add(grid,base);
  return {frame,size};
}

// A fixed pixel radius keeps the marked point precise at either end of the
// zoom range. The same screen coordinates drive pointer hits and DOM labels.
function indicators(scene){
  const geometry=new CircleGeometry(1,28),dummy=new Object3D(),color=new Color();
  const layers=[0,1,2].map(i=>{
    const material=new MeshBasicMaterial({transparent:true,depthTest:false,depthWrite:false});
    const mesh=new InstancedMesh(geometry,material,514); // 512 devices and two survey points
    mesh.frustumCulled=false;mesh.renderOrder=10+i;mesh.count=0;
    scene.add(mesh);
    return mesh;
  });
  return (items,camera,width,height)=>{
    const points=[],p=new Vector3();
    const unit=2*Math.tan(camera.fov*Math.PI/360)/height;
    dummy.quaternion.copy(camera.quaternion);
    for(const {id,position,tone,selected} of items){
      p.copy(position).applyMatrix4(camera.matrixWorldInverse);
      const scale=-p.z*unit;
      p.applyMatrix4(camera.projectionMatrix);
      if(scale<=0||Math.abs(p.z)>1||Math.abs(p.x)>1||Math.abs(p.y)>1)continue;
      const radius=selected?10:tone==='reference'?8:7;
      dummy.position.copy(position);
      const fills=[0x09223a,selected?0x22eaff:0xffffff,colors[tone]??colors.unknown];
      for(let i=0;i<layers.length;i++){
        dummy.scale.setScalar(scale*(radius-i*1.45));dummy.updateMatrix();
        layers[i].setMatrixAt(points.length,dummy.matrix);
        layers[i].setColorAt(points.length,color.setHex(fills[i]));
      }
      points.push({id,x:(p.x+1)/2,y:(1-p.y)/2});
    }
    for(const mesh of layers){
      mesh.count=points.length;mesh.instanceMatrix.needsUpdate=true;
      if(mesh.instanceColor)mesh.instanceColor.needsUpdate=true;
    }
    return points;
  };
}

export async function mountSiteViewport(host,{bytes,signal,loadSignal=signal,onPick,onSelect,onProject,onFail,onDistance}){
  signal.throwIfAborted();
  let {model,box}=await parseModel(bytes,loadSignal);
  if(signal.aborted||loadSignal.aborted){release(model);signal.throwIfAborted();loadSignal.throwIfAborted();}
  const scene=new Scene(),canvas=document.createElement('canvas');
  scene.add(model);
  const lifetime=new AbortController(),options={signal:lifetime.signal};
  let renderer,controls,observer,request=0;
  function dispose(){
    if(lifetime.signal.aborted)return;
    lifetime.abort();signal.removeEventListener('abort',dispose);
    cancelAnimationFrame(request);observer?.disconnect();controls?.dispose();release(scene);
    renderer?.dispose();
    if(renderer&&!renderer.getContext().isContextLost())renderer.forceContextLoss();
    canvas.remove();
  }
  function fail(message){
    if(lifetime.signal.aborted)return;
    dispose();onFail(message);
  }
  signal.addEventListener('abort',dispose,{once:true});
  try{
    const {frame,size}=prepare(scene,model,box);
    const context=canvas.getContext('webgl2',{alpha:true,antialias:true});
    if(!context)throw Error('当前环境不支持 WebGL 2，无法显示现场模型。');
    renderer=new WebGLRenderer({canvas,context,alpha:true,antialias:true});
    renderer.setPixelRatio(Math.min(window.devicePixelRatio||1,2));
    renderer.shadowMap.enabled=true;renderer.shadowMap.type=PCFSoftShadowMap;
    renderer.shadowMap.autoUpdate=false;renderer.shadowMap.needsUpdate=true;
    canvas.setAttribute('aria-label','现场模型。拖动旋转，右键平移，滚轮缩放，单击选择。');
    canvas.style.cssText='display:block;width:100%;height:100%;touch-action:none;cursor:grab';
    canvas.addEventListener('webglcontextlost',event=>{
      event.preventDefault();fail('现场模型显示中断，请重新打开。');
    },options);
    host.appendChild(canvas);
    const camera=new PerspectiveCamera(32,1,.005,2000);
    controls=new OrbitControls(camera,canvas);
    controls.minDistance=.08;controls.maxDistance=900;
    controls.minPolarAngle=.02;controls.maxPolarAngle=Math.PI*.498;
    controls.screenSpacePanning=true;
    const project=indicators(scene);
    let items=[],points=[],home=0,atHome=true;
    function draw(){
      if(request||lifetime.signal.aborted)return;
      request=requestAnimationFrame(()=>{
        request=0;
        if(!canvas.clientWidth||!canvas.clientHeight)return;
        try{
          camera.updateMatrixWorld();
          points=project(items,camera,canvas.clientWidth,canvas.clientHeight);
          renderer.render(scene,camera);onProject?.(points);
          if(home>0)onDistance?.(controls.getDistance()/home);
        }catch{fail('现场模型渲染失败，请检查模型或图形环境。');}
      });
    }
    controls.addEventListener('change',draw);
    controls.addEventListener('start',()=>{atHome=false;});
    function reset(){
      atHome=true;
      controls.target.set(0,0,0);camera.position.copy(initial).multiplyScalar(home);
      controls.update();draw();
    }
    function resize(){
      const {clientWidth:w,clientHeight:h}=host;
      if(!w||!h)return;
      renderer.setSize(w,h,false);camera.aspect=w/h;camera.updateProjectionMatrix();
      const right=new Vector3().crossVectors(camera.up,initial).normalize(),up=new Vector3().crossVectors(initial,right);
      const radius=v=>(Math.abs(v.x)*size.x+Math.abs(v.y)*size.y+Math.abs(v.z)*size.z)/2;
      home=radius(initial)+1.12*Math.max(radius(up),radius(right)/camera.aspect)/Math.tan(camera.fov*Math.PI/360);
      if(atHome)reset();else draw();
    }
    function zoom(factor){
      atHome=false;
      const distance=Math.max(controls.minDistance,Math.min(controls.maxDistance,controls.getDistance()/factor));
      camera.position.sub(controls.target).setLength(distance).add(controls.target);
      controls.update();draw();
    }
    function focus(id,onlyOutside=false){
      const item=items.find(marker=>marker.id===id);
      if(!item)return;
      if(onlyOutside){
        camera.updateMatrixWorld();
        const p=item.position.clone().project(camera);
        if(Math.abs(p.x)<=1&&Math.abs(p.y)<=1&&Math.abs(p.z)<=1)return;
      }
      atHome=false;
      const direction=camera.position.clone().sub(controls.target).normalize();
      const distance=controls.getDistance();
      controls.target.copy(item.position);
      camera.position.copy(item.position).addScaledVector(direction,onlyOutside?distance:home*.28);
      controls.update();draw();
    }
    function update(markers,selectedId){
      items=markers.map(({id,point,tone})=>({id,tone,selected:id===selectedId,
        position:frame.localToWorld(new Vector3().fromArray(point))}));
      items.sort((a,b)=>Number(a.selected)-Number(b.selected));
      draw();
    }
    // Both levels use the same survey frame. Only replace the GLB subtree,
    // preserving the camera, pan target, selection and world-space markers.
    async function replace(nextBytes,requestSignal){
      const {model:next}=await parseModel(nextBytes,requestSignal);
      if(requestSignal.aborted||lifetime.signal.aborted){
        release(next);requestSignal.throwIfAborted();lifetime.signal.throwIfAborted();
      }
      frame.remove(model);release(model);
      model=next;frame.add(model);frame.updateMatrixWorld(true);
      renderer.shadowMap.needsUpdate=true;
      draw();
    }
    const ray=new Raycaster(),pointer=new Vector2();
    let press;
    function markerAt(event){
      const rect=canvas.getBoundingClientRect(),x=event.clientX-rect.left,y=event.clientY-rect.top;
      pointer.set(x/rect.width*2-1,1-y/rect.height*2);
      return points.findLast(p=>Math.hypot(x-p.x*rect.width,y-p.y*rect.height)<=10);
    }
    const moved=e=>Math.hypot(e.clientX-press.x,e.clientY-press.y)>4;
    canvas.addEventListener('pointerdown',e=>{
      press=e.isPrimary&&e.button===0?{id:e.pointerId,x:e.clientX,y:e.clientY}:null;
    },options);
    canvas.addEventListener('pointermove',e=>{
      if(press&&moved(e))press=null;
      canvas.style.cursor=e.buttons?'grabbing':markerAt(e)?'pointer':onPick?'crosshair':'grab';
    },options);
    canvas.addEventListener('pointercancel',()=>{press=null;},options);
    canvas.addEventListener('pointerup',e=>{
      const click=press?.id===e.pointerId&&!moved(e);press=null;
      if(!click)return;
      const marker=markerAt(e);
      if(marker){onSelect?.(marker.id);return;}
      if(!onPick)return;
      camera.updateMatrixWorld();ray.setFromCamera(pointer,camera);
      const hit=ray.intersectObject(model,true)[0];
      if(hit)onPick(frame.worldToLocal(hit.point).toArray());
    },options);
    observer=new ResizeObserver(resize);observer.observe(host);resize();
    return {reset,zoom,focus,update,replace};
  }catch(error){dispose();throw error;}
}
