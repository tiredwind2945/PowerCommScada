import {locationDevicePresentation} from '../location-presentation.mjs';
import {locationPriority} from '../module-location-rooms.mjs';
import {compactSignalLabel} from '../summary-presentation.mjs';

export function describeDevice(device){
  const view=locationDevicePresentation(device,{fieldLimit:2});
  const priority=locationPriority(device),tone=['alarm','warning','offline','normal'][priority];
  const unknown=device.status==='offline'||device.card.sample.unknown;
  const condition=device.activeCondition;
  const row=condition&&device.readings.find(item=>item.pointId===condition.pointId);
  const cause=condition?[row&&compactSignalLabel(device.name,row.label),condition.label||'活动告警'].filter(Boolean).join(' '):device.statusLabel;
  const quality=unknown?(device.statusLabel.includes('离线')?'设备离线':'数据未知'):'';
  const status=[cause,quality&&cause!==quality?quality:''].filter(Boolean).join(' · ');
  const reading=unknown?'':row?row.current?row.value+(row.unit||''):'':view.summary;
  const short=device.card.type.short||'';
  const code=short.match(/(?:^|[^a-zA-Z0-9])([a-zA-Z]{1,3}\d{1,5})$/)?.[1]
    ||short.match(/(?:传感器|探测器|监测|风机|空调|温湿度)[#_ -]*(\d{1,5})$/)?.[1]
    ||(short&&short.length<=6?short:view.code);
  return {device,view,code,priority,tone,status,cause,reading,quality,clock:row?.sourceTime||device.sourceTime};
}

export function floorSymbols(markers,models,rooms){
  const assignments=new Map(),byId=new Map();
  for(const room of rooms)for(const {marker} of room.members){
    if(marker)assignments.set(marker.key,room.key);
  }
  return markers.map(marker=>{
    const id=marker.equipmentId;
    if(!byId.has(id))byId.set(id,describeDevice(models.get(id)));
    return {...marker,...byId.get(id),roomKey:assignments.get(marker.key),provisional:marker.placementStatus==='provisional'};
  });
}

const close=(a,b,w,h)=>Math.abs(a.x-b.x)<w&&Math.abs(a.y-b.y)<h;
const textWidth=text=>Array.from(text).reduce((n,c)=>n+(/[ -~]/.test(c)?7.5:13),0);
const clamp=(x,w,max)=>Math.max(w/2+5,Math.min(max-w/2-5,x));

// All distances are CSS pixels. Moving a label never modifies the saved anchor.
export function layoutFloor({points,scale,width,height},rooms,symbols,selected,focused,showNames,onlyIssues,previous){
  const groups=new Map(),labels=[],dense=new Set(),visible=[];
  for(const item of symbols){
    if(onlyIssues&&item.priority===3)continue;
    const point=points.get('device:'+item.key);
    const key=item.roomKey;
    if(!groups.has(key))groups.set(key,[]);
    groups.get(key).push({item,point});
  }
  for(const room of rooms){
    const point=points.get('room:'+room.key);
    if(!point)continue;
    const group=groups.get(room.key)||[],active=room.key===focused;
    const unique=[...new Map(group.map(({item})=>[item.equipmentId,item])).values()].sort((a,b)=>a.priority-b.priority);
    const n=unique.length,first=unique[0],priority=first?.priority??(room.alarms?0:4);
    const wasDense=previous.has(room.key),gap=wasDense?44:36;
    const collapse=n>1&&!active&&!unique.some(item=>item.equipmentId===selected)&&scale<(wasDense?1.75:1.55)
      &&(n>=4&&scale<(wasDense?1.3:1.15)||group.some(({point:p},i)=>p&&group.slice(0,i).some(q=>q.point&&close(q.point,p,gap,gap))));
    if(collapse){
      dense.add(room.key);
      const types=new Map();
      for(const {view} of unique){
        const key=view.visualId+'-'+view.icon;
        if(!types.has(key))types.set(key,{key,view,count:0});
        types.get(key).count++;
      }
      const compact=n<=3&&types.size===1&&priority===3;
      const w=compact?Math.max(54,showNames?Math.min(180,textWidth(room.name)+18):54):Math.min(216,Math.max(164,textWidth(room.name)+75,types.size*65));
      labels.push({key:'card:'+room.key,room,point,priority,first,types:[...types.values()],n,compact,
        issues:unique.filter(item=>item.priority<3).length,provisional:unique.some(item=>item.provisional),
        w,h:compact?(showNames?51:32):(showNames?59:54)+(priority<3?27:0)});
    }else if(showNames&&(!onlyIssues||group.length||room.alarms)){
      labels.push({key:'room:'+room.key,room,point,priority:room.alarms?0:active?3:5,
        w:Math.min(200,textWidth(room.name)+(room.alarms?47:20)),h:25});
    }
  }
  for(const [key,group] of groups){
    if(dense.has(key))continue;
    const pins=[];
    for(const {item,point} of group){
      if(!point)continue;
      const chosen=item.equipmentId===selected;
      const detail=chosen||!!key&&key===focused||scale>=1.55;
      // Co-located symbols open a chooser. Never merge across a wall.
      const near=pins.find(pin=>key?close(pin.point,point,detail?18:32,detail?16:32):item.x===pin.first.x&&item.y===pin.first.y);
      if(near){
        near.items.push(item);
        if(chosen||!near.chosen&&item.priority<near.first.priority)Object.assign(near,{first:item,point,chosen});
      }else pins.push({key:'pin:'+item.key,point,items:[item],first:item,chosen,detail});
    }
    for(const pin of pins){
      const {first,chosen,items,detail}=pin;
      const count=new Set(items.map(item=>item.equipmentId)).size;
      const worst=items.reduce((a,b)=>a.priority<=b.priority?a:b);
      const alert=!detail&&count===1&&first.tone==='alarm';
      visible.push({...pin,count,worst,alert,priority:chosen?-1:worst.priority,
        w:(alert?143:detail?Math.max(62,Math.min(98,textWidth(first.code)+39)):32)+(worst.priority<3?17:0)+(count>1?21:0),h:32});
    }
  }
  const placed=[];
  for(const label of [...visible,...labels].sort((a,b)=>a.priority-b.priority)){
    const {point,w,h}=label,dx=w+5,dy=h+5;
    const offsets=[[0,0],[0,dy],[0,-dy],[dx,0],[-dx,0],[dx,dy],[-dx,dy],[dx,-dy],[-dx,-dy]];
    let best,cost=Infinity;
    for(const [u,v] of offsets){
      const x=clamp(point.x+u,w,width),y=clamp(point.y+v,h,height);
      let overlap=0;
      for(const other of placed){
        const a=(w+other.w)/2+4-Math.abs(x-other.x),b=(h+other.h)/2+4-Math.abs(y-other.y);
        if(a>0&&b>0)overlap+=a*b;
      }
      if(overlap<cost){best={x,y};cost=overlap;}
      if(!cost)break;
    }
    if(!cost||label.first||label.priority<3)placed.push({...label,...best});
  }
  return {placed,dense};
}
