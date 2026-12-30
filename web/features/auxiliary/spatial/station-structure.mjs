import {BoxGeometry,InstancedMesh,MeshStandardMaterial,Object3D} from 'three';

// Room furnishings have no device IDs. One batch per finish.
function parts(parent){
  const batches=new Map();
  function block(key,x,y,z,w,h,d){
    if(!batches.has(key))batches.set(key,[]);
    batches.get(key).push([x,y,z,w,h,d]);
  }
  function finish(){
    const dummy=new Object3D();
    for(const [key,list] of batches){
      const geo=new BoxGeometry();
      const mesh=new InstancedMesh(geo,new MeshStandardMaterial({color:key,roughness:.84}),list.length);
      mesh.castShadow=true;mesh.receiveShadow=true;
      list.forEach(([x,y,z,w,h,d],i)=>{
        dummy.position.set(x,y,z);dummy.scale.set(w,h,d);dummy.updateMatrix();
        mesh.setMatrixAt(i,dummy.matrix);
      });
      parent.add(mesh);
    }
  }
  return {block,finish};
}

const white=0xe6eef2,steel=0x506980,trim=0x163e57,brass=0xffb347;

export function furnishFloor(floor,geometry){
  const {block,finish}=parts(floor.group);
  const cases=(x,z,n,w=.57)=>{
    for(let i=0;i<n;i++){
      const u=x+(i-(n-1)/2)*w;
      block(steel,u,.57,z,w-.015,1.14,.52);
      block(0xd6e1e6,u,.59,z+.05,w-.05,1.07,.49);
      block(trim,u,.86,z+.31,w*.65,.22,.05);
      block(0x36aebb,u,.86,z+.34,w*.38,.09,.012);
      block(white,u,1.16,z,w-.015,.05,.57);
    }
  };
  for(const zone of geometry.zones){
    if(zone.void)continue;
    const [left,top,right,bottom]=zone.box;
    const x=floor.x((left+right)/2);
    const w=floor.x(right)-floor.x(left),d=floor.z(bottom)-floor.z(top);
    // Keep illustrative switchgear away from the centre line of each
    // device group. Only scenery moves, never a drawing's device anchors.
    const z=floor.z((top+bottom)/2)+(/主变/.test(zone.name)?d*.14:0);
    if(/主变室$/.test(zone.name)){
      block(trim,x,.12,z,2.42,.24,2.4);
      block(0x678798,x,.93,z,1.86,1.55,1.88);
      block(0x9bbac9,x,1.73,z,2.18,.13,2.02);
      for(let i=-7;i<=7;i++)block(steel,x+i*.136,.94,z+1,.08,1.33,.29);
      for(const dx of [-.65,0,.65]){
        block(0x874b3e,x+dx,2.06,z,.12,.62,.12);
        for(let i=0;i<4;i++)block(0x8e5349,x+dx,1.89+i*.12,z,.23,.045,.23);
        block(brass,x+dx,2.4,z,.12,.12,.12);
      }
    }else if(/散热器室|空调外机室|风机房/.test(zone.name)){
      block(steel,x,.55,z,1.19,1.1,.84);
      for(let i=0;i<8;i++)block(0xd4dee2,x,.18+i*.12,z+.46,1.25,.056,.15);
      block(white,x,1.12,z,1.32,.08,1);
      block(steel,x,1.17,z,.95,.04,.72);
    }else if(/10kV配电/.test(zone.name)){
      if(w>10)for(const u of [-1,1])cases(x+u*w*.305,z,8);
      else cases(x,z-d*.34,6);
    }else if(/二次设备室/.test(zone.name)){
      for(const u of [-1,1])cases(x+u*1.94,z,5);
    }else if(/电容器室|电抗器室|站用变室|电池室|接地电阻室/.test(zone.name)){
      cases(x+(w>3?w*.19:0),z-d*.25,2,.6);
    }else if(/电缆层/.test(zone.name)){
      for(const side of [-1,1]){
        const cx=x+side*w*.28;
        for(const k of [-1,1]){
          block(steel,cx,.25,z+k*.32,9.6,.3,.08);
          for(let i=0;i<3;i++)block(i===0?0x318399:trim,cx,.325,z+k*(.07+i*.095),9.6,.1,.08);
        }
        for(let i=-6;i<=6;i++)block(0x97b9cb,cx+i*.74,.17,z,.12,.33,.72);
      }
    }else if(/消防泵房|消防设备室/.test(zone.name)){
      for(const k of [-1,1])block(0xc85142,x+k*w*.18,.48,z-d*.28,.15,.96,.15);
      block(0xe25b4b,x,.99,z-d*.28,w*.58,.14,.15);
    }else if(/手车放置/.test(zone.name)){
      block(steel,x,.12,z,.82,.24,.76);
      block(white,x,.45,z,.73,.46,.65);
      block(trim,x,.49,z+.34,.52,.18,.06);
    }else if(/楼梯间/.test(zone.name)){
      for(let i=0;i<10;i++){
        const h=.125*(i+1);
        block(0xc9beae,x+(i-4.5)*w*.075,h/2,z,w*.074,h,d*.48);
      }
    }else if(/主变油坑|集水坑/.test(zone.name)){
      block(trim,x,.04,z,w*.74,.06,d*.7);
      for(let i=0;i<10;i++)block(steel,x,.09,z+(i-4.5)*d*.065,w*.7,.035,d*.022);
    }
  }
  finish();
}
