const digits='一二三四五六七八九';

export function locationDrawingFloor(label){
 const name=label.normalize('NFKC').trim().replace(/^(?:控制楼|主控通信楼|主控楼)\s*(?:[·:]\s*)?/u,'');
 const match=name.match(/^(B\s*[1-9]\d?|(?:地下|负)\s*(?:[1-9]\d?|[一二三四五六七八九十]{1,3})\s*[F层楼]?|[-−]\s*[1-9]\d?\s*[F层楼]?|[1-9]\d?\s*[F层楼]|[一二三四五六七八九十]{1,3}[层楼]|屋面|屋顶)(?=$|[\s·:（(—-]|平面|布置|分布|设备|照明|消防)/iu);
 if(!match)return null;
 const floor=match[1].replace(/\s/gu,'').toUpperCase();
 if(floor==='屋面'||floor==='屋顶')return {label:'屋面',level:null};
 const prefix=/^(?:地下|负|B|[-−])/u;
 const underground=prefix.test(floor);
 const raw=floor.replace(prefix,'').replace(/[F层楼]$/u,''),[tens,ones]=raw.split('十');
 const level=/^\d+$/u.test(raw)?Number(raw):ones===undefined?digits.indexOf(raw)+1:
  (tens?digits.indexOf(tens)+1:1)*10+(ones?digits.indexOf(ones)+1:0);
 return level>0?underground?{label:'B'+level,level:-level}:{label:level+'F',level}:null;
}

export function controlBuildingFloorName(level){
 if(level===null)return '控制楼 · 屋面';
 const absolute=Math.abs(level),tens=Math.floor(absolute/10),units=absolute%10;
 const number=(tens?`${tens===1?'':digits[tens-1]}十`:'')+(units?digits[units-1]:'');
 return `控制楼 · ${level<0?'地下':''}${number}层`;
}

export function locationFloorTitle(label,floor){
 if(!floor)return label;
 const name=controlBuildingFloorName(floor.level);
 return label===floor.label||label===name?name:`${name}（${label}）`;
}
