import fs from 'node:fs';
import {fileURLToPath} from 'node:url';
import {validateScene} from '../../../web/features/screens/model.mjs';

// Convert the repository's fixed prototype SVG geometry to native Scene v1.
// This preserves the original source assets and avoids a second floor plan.
function floorElements(floor){
  const svg=fs.readFileSync(fileURLToPath(new URL(`../../../web/prototypes/aux-control-review/assets/station-floor-${floor}.svg`,import.meta.url)),'utf8');
  let n=0;const elements=[];
  const element=(kind,x,y,width,height,extra={})=>({id:'floor-'+(++n),kind,x,y,width:Math.max(1,width),height:Math.max(1,height),rotation:0,layer:0,templateVersion:1,stroke:'#a8b8c9',fill:'none',strokeWidth:2,text:'',...extra});
  for(const match of svg.matchAll(/<rect\b([^>]+)\/>/g)){
    const attrs=Object.fromEntries([...match[1].matchAll(/([\w-]+)="([^"]*)"/g)].map(m=>[m[1],m[2]]));
    elements.push(element('rectangle',Number(attrs.x||0),Number(attrs.y||0),Number(attrs.width),Number(attrs.height),{fill:attrs.fill||'#ffffff',stroke:'none',strokeWidth:0}));
  }
  for(const match of svg.matchAll(/<path\b([^>]+)\/>/g)){
    const a=Object.fromEntries([...match[1].matchAll(/([\w-]+)="([^"]*)"/g)].map(m=>[m[1],m[2]]));
    if(!a.class&&!a.stroke)continue; // north arrow is inside an SVG transform.
    const tokens=a.d.match(/[A-Za-z]|-?\d+(?:\.\d+)?/g);let i=0,x=0,y=0,start=null,points=[];
    function flush(){if(points.length>1){const xs=points.map(p=>p.x),ys=points.map(p=>p.y),left=Math.min(...xs),top=Math.min(...ys);elements.push(element('wire',left,top,Math.max(...xs)-left,Math.max(...ys)-top,{points:points.map(p=>({x:p.x-left,y:p.y-top})),stroke:a.stroke|| (a.class==='window'?'#c2d5e3':'#a8b8c9'),strokeWidth:a['stroke-width']?Number(a['stroke-width']):a.class?.includes('outer')?6:a.class?.includes('wall')?5:2}));}points=[];}
    while(i<tokens.length){const cmd=tokens[i++];
      if(cmd==='M'){flush();x=Number(tokens[i++]);y=Number(tokens[i++]);start={x,y};points.push({x,y});}
      else if(cmd==='H'){x=Number(tokens[i++]);points.push({x,y});}
      else if(cmd==='V'){y=Number(tokens[i++]);points.push({x,y});}
      else if(cmd==='L'){x=Number(tokens[i++]);y=Number(tokens[i++]);points.push({x,y});}
      else if(cmd==='A'){
        const rx=Number(tokens[i++]),ry=Number(tokens[i++]);i+=2;const sweep=Number(tokens[i++]),ex=Number(tokens[i++]),ey=Number(tokens[i++]);
        // The supplied floor plans contain only circular quarter-door arcs.
        const cx=ex,cy=y,startAngle=Math.atan2(y-cy,x-cx);let delta=Math.atan2(ey-cy,ex-cx)-startAngle;
        while(sweep&&delta<0)delta+=2*Math.PI;while(!sweep&&delta>0)delta-=2*Math.PI;
        for(let k=1;k<=12;k++){const t=startAngle+delta*k/12;points.push({x:cx+rx*Math.cos(t),y:cy+ry*Math.sin(t)});}x=ex;y=ey;
      } else if(cmd==='Z'){points.push(start);flush();}else throw Error('Unsupported prototype path token '+cmd);
    }flush();
  }
  for(const match of svg.matchAll(/<text class="label" x="([\d.]+)" y="([\d.]+)"[^>]*>([^<]+)<\/text>/g)){
    elements.push(element('text',Number(match[1])-70,Number(match[2])-15,140,25,{text:match[3],stroke:'#617487',strokeWidth:0}));
  }
  for(const e of elements)for(const key of ['stroke','fill'])if(/^#[a-f0-9]{3}$/i.test(e[key]))e[key]='#'+[...e[key].slice(1)].map(c=>c+c).join('');
  return elements;
}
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
