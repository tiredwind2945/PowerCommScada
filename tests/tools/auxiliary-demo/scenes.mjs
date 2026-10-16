import fs from 'node:fs';
import {fileURLToPath} from 'node:url';
import {floorElementsFromSvg} from '../../../web/features/auxiliary/floor-geometry.mjs';
import {validateScene} from '../../../web/features/screens/model.mjs';

// Convert the repository's fixed prototype SVG geometry to native Scene v1.
// This preserves the original source assets and avoids a second floor plan.
function floorElements(floor){return floorElementsFromSvg(fs.readFileSync(fileURLToPath(new URL(`../../../web/prototypes/aux-control-review/assets/station-floor-${floor}.svg`,import.meta.url)),'utf8'));}
export function locationScenes(manifest,directory,pointMap){
  const output=[];
  for(const [module,label] of Object.entries(manifest.modules))for(const floor of [1,2]){
    const placed=manifest.devices.filter(d=>d.module===module&&d.floor===floor);if(!placed.length)continue;
    const scene={schemaVersion:1,projectId:manifest.projectId,screenId:`aux-${module}-floor${floor}`,name:`${label} · ${floor===1?'一层':'二层'}`,width:960,height:560,background:'#ffffff',gridSize:10,elements:floorElements(floor),resources:[]};
    for(const d of placed){const device=directory.equipment.find(e=>e.code===`aux-${module}:${d.id}`);if(!device)throw Error('Missing device '+d.id);
      const p=pointMap.get(d.id+'.'+d.slots[0].key),x=9.6*d.x,y=5.6*d.y;
      const base={x:x-7,y:y-7,width:14,height:14,rotation:0,layer:1,templateVersion:1,stroke:'#2284a8',fill:'#e0f2fe',strokeWidth:2,text:'',equipmentId:device.equipmentId,groupId:'device-'+d.id};
      scene.elements.push({...base,id:'marker-'+d.id,kind:'ellipse'});
      scene.elements.push({...base,id:'label-'+d.id,kind:'text',x:x+10,y:y-20,width:110,height:18,fill:'none',stroke:'#33465f',strokeWidth:0,text:d.name});
      scene.elements.push({...base,id:'value-'+d.id,kind:'value',x:x+10,y:y-2,width:90,height:18,fill:'none',stroke:'#2284a8',strokeWidth:0,text:d.slots[0].label,binding:{pointId:p.pointId,nodeId:manifest.nodeId,property:'value',unit:p.unit,decimals:2,states:p.type==='single_point'?[{value:'false',label:'0 / 否',color:'#33465f'},{value:'true',label:'1 / 是',color:'#2284a8'}]:[]}});
    }
    const errors=validateScene(scene);if(errors.length)throw Error(errors.join('\n'));output.push(scene);
  }
  return output;
}
