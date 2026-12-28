import {createScene,createElement,validateScene,collectBindings,moveElements} from '../model.mjs';
import {fitCadTransform} from '../cad-background.mjs';
import {convertDwgFile} from '../cad-conversion-client.mjs';
export function makeCadScene({projectId,file,plan,stationId,areaId='',name,existing,width=1600,height=1000,unitsConfirmed=false}) {
  if(!unitsConfirmed)throw Error('请先核对并确认原图单位、范围、比例和原点。');
  const scene=existing?structuredClone(existing):createScene(projectId,`cad-${file.fileId}`,(name||file.name.replace(/\.(dxf|dwg)$/i,'')).slice(0,128),'blank');
  if(!existing){scene.width=width;scene.height=height;scene.elements=[];}
  scene.cadBackground={schemaVersion:1,sourceFileId:file.fileId,sourceSha256:file.sha256,sourceName:file.name,stationId,areaId,unitsConfirmed:true,
    transform:existing?.cadBackground?.transform||fitCadTransform(plan.bounds,width,height),plan:structuredClone(plan)};
  if(name?.trim())scene.name=name.trim().slice(0,128);
  const errors=validateScene(scene);if(errors.length)throw Error(errors[0]);return scene;
}
export function placeCadEquipment(scene,device,points,position) {
  if(scene.elements.some(e=>e.equipmentId===device.equipmentId))throw Error('此设备已在当前画面定位，请选择已有设备调整位置。');
  const next=structuredClone(scene),groupId=`loc-${crypto.randomUUID()}`;
  const add=(kind,x,y,width,height,text,binding)=>{const e={...createElement(kind,x,y),width,height,text,groupId,equipmentId:device.equipmentId,placementStatus:'manual'};if(binding)e.binding=binding;next.elements.push(e);};
  add('roundRectangle',position.x,position.y,210,38,'');next.elements.at(-1).fill='#ffffff';
  add('text',position.x+5,position.y+3,200,32,device.name);
  let row=0;for(const slot of device.slots){const binding=device.pointBindings.find(b=>b.slotId===slot.slotId);if(!binding)continue;const p=points.find(p=>p.pointId===binding.pointId);
    if(!p||p.nodes.length!==1)throw Error('设备点位缺少唯一采集节点，请先核对点位输入绑定。');
    const states=[['false','0'],['true','1'],['off','off'],['on','on'],['intermediate','中间态'],['indeterminate','不确定']].map(([value,label])=>({value,label,color:'#33465f'}));
    add('value',position.x,position.y+44+row++*34,210,30,slot.name,{pointId:p.pointId,nodeId:p.nodes[0],property:'value',unit:p.unit||'',decimals:2,states});
  }
  if(collectBindings(next).length>32)throw Error('当前画面最多显示 32 个来源点，请拆分楼层或区域画面。');
  const errors=validateScene(next);if(errors.length)throw Error(errors[0]);return next;
}
export function removeCadEquipment(scene,equipmentId){return {...scene,elements:scene.elements.filter(e=>e.equipmentId!==equipmentId)};}
export function confirmCadEquipmentPosition(scene,equipmentId){
  return {...scene,elements:scene.elements.map(element=>
    element.equipmentId===equipmentId&&element.placementStatus==='provisional'
      ? {...element,placementStatus:'manual'} : element)};
}
// Auxiliary location markers reference the existing device. Its bound points
// stay in the device directory; do not create a second binding/value grid.
export const auxiliaryMarkerSize=22;
export function placeAuxiliaryEquipment(scene,device,position){
  if(scene.cadBackground?.stationId!==device.stationId)throw Error('设备与位置图不属于同一站点。');
  if(scene.elements.some(e=>e.equipmentId===device.equipmentId))throw Error('此设备已在当前图定位。');
  const marker={...createElement('ellipse',position.x,position.y),width:auxiliaryMarkerSize,height:auxiliaryMarkerSize,
    equipmentId:device.equipmentId,placementStatus:'manual',text:'',fill:'#eaf3ff',stroke:'#1768e8',strokeWidth:2};
  const next={...scene,elements:[...scene.elements,marker]},errors=validateScene(next);if(errors.length)throw Error(errors[0]);return next;
}
export function moveCadEquipment(scene,equipmentId,dx,dy){
  const ids=scene.elements.filter(e=>e.equipmentId===equipmentId).map(e=>e.id),moved=moveElements(scene,ids,dx,dy,false);
  return {...moved,elements:moved.elements.map(e=>e.equipmentId===equipmentId?{...e,placementStatus:'manual'}:e)};
}
export async function fetchEngineeringDrawing({projectId,revisionId,file,signal,csrfToken},fetcher=fetch) {
  const response=await fetcher('/api/v1/engineering/file?'+new URLSearchParams({projectId,revisionId,fileId:file.fileId}),{credentials:'same-origin',cache:'no-store',signal});
  if(!response.ok){let body;try{body=await response.json();}catch{}const e=Error(body?.message||'原图读取失败，请检查工程导出权限。');e.status=response.status;throw e;}
  const bytes=await response.arrayBuffer();if(!bytes.byteLength||bytes.byteLength>2*1024*1024)throw Error('工程 CAD 原件超过 2 MiB。');
  const digest=Array.from(new Uint8Array(await crypto.subtle.digest('SHA-256',bytes)),b=>b.toString(16).padStart(2,'0')).join('');
  if(digest!==file.sha256)throw Error('原图摘要发生变化，请重新读取工程资料。');
  const original=new File([bytes],file.name,{type:file.format==='dwg'?'application/acad':'application/dxf'});
  return file.format==='dwg'?convertDwgFile({projectId,csrfToken,signal},original,fetcher):original;
}
