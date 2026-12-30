import {DirectionalLight,HemisphereLight,Mesh,OrthographicCamera,Scene,WebGLRenderer} from 'three';
import {OrbitControls} from 'three/addons/controls/OrbitControls.js';
import {equipmentKit} from './equipment-kit.mjs';

// A single WebGL context renders independent model samples. Grid cells are
// UI slots, not a pseudo-floor and not anchors in the published site.
export async function mountModelGrid(canvas,signal,onFailure){
  signal.throwIfAborted();
  const {geometries,material}=await equipmentKit(signal);
  signal.throwIfAborted();
  const renderer=new WebGLRenderer({canvas,alpha:true,antialias:true});
  const scene=new Scene(),camera=new OrthographicCamera(-1,1,1,-1,.01,24);
  const controls=new OrbitControls(camera,canvas);
  const light=new DirectionalLight(0xfff7ec,2.5);
  light.position.set(2,4,3);
  scene.add(light,new HemisphereLight(0xf0f9ff,0x9db7d7,1.9));
  controls.enablePan=false;controls.minZoom=.6;controls.maxZoom=4;
  controls.target.set(0,0,0);
  camera.position.set(1.65,1.1,4);
  controls.update();controls.saveState();
  renderer.setPixelRatio(Math.min(devicePixelRatio,2));
  renderer.setScissorTest(true);
  let models=[],frame=0;
  function draw(){
    if(signal.aborted||frame)return;
    frame=requestAnimationFrame(()=>{
      frame=0;
      const {clientWidth:w,clientHeight:h}=canvas;
      if(!w||!h)return;
      renderer.setViewport(0,0,w,h);renderer.setScissor(0,0,w,h);
      renderer.clear();
      const cols=Math.min(models.length,3),rows=models.length<=3?1:2;
      const width=w/cols,height=h/rows-56;
      if(width<=0||height<=0)return;
      const scale=1.52/Math.min(width,height);
      Object.assign(camera,{left:-width*scale/2,right:width*scale/2,top:height*scale/2,bottom:-height*scale/2});
      camera.updateProjectionMatrix();
      models.forEach((mesh,i)=>{
        if(!mesh)return;
        const x=i%cols*width,y=h-(Math.floor(i/cols)+1)*h/rows+56;
        renderer.setScissor(x,y,width,height);renderer.setViewport(x,y,width,height);
        scene.add(mesh);renderer.render(scene,camera);scene.remove(mesh);
      });
    });
  }
  canvas.addEventListener('webglcontextlost',onFailure,{signal});
  controls.addEventListener('change',draw);
  const observer=new ResizeObserver(()=>{
    renderer.setSize(canvas.clientWidth,canvas.clientHeight,false);draw();
  });
  observer.observe(canvas);
  signal.addEventListener('abort',()=>{
    observer.disconnect();cancelAnimationFrame(frame);controls.dispose();renderer.dispose();renderer.forceContextLoss();
  },{once:true});
  function update(kinds){
    models=kinds.map(kind=>{
      const geometry=geometries.get(kind);
      if(!geometry)return null;
      const mesh=new Mesh(geometry,material);
      if(!geometry.boundingBox)geometry.computeBoundingBox();
      geometry.boundingBox.getCenter(mesh.position).negate();
      return mesh;
    });
    draw();
  }
  return {reset:()=>controls.reset(),update};
}
