// Explicit per-circuit review scenes. New or omitted circuits always remain unchanged.
export const LIGHTING_ACTIONS=[['on','开启'],['off','关闭'],['keep','保持现状']];
export const lightingActionLabel=action=>LIGHTING_ACTIONS.find(([value])=>value===action)?.[1]||'无效动作';

export function createLightingScenes(devices){
 const lights=devices.filter(device=>device.type==='light');
 if(!lights.length)return [];
 return [
  {id:'scene-night-duty',name:'夜间值守',description:'值守回路开启，其余照明关闭。',favorite:true,targets:lights.map(device=>({deviceId:device.id,action:device.dutyLighting?'on':'off'}))},
  {id:'scene-workday',name:'工作照明',description:'控制室、走廊及值守回路开启，其余保持现状。',favorite:true,targets:lights.map(device=>({deviceId:device.id,action:device.dutyLighting||['控制室','走廊'].includes(device.room)?'on':'keep'}))}
 ];
}

export function normalizeLightingScene(record){
 return {id:String(record.id||'').slice(0,100),name:String(record.name||'').slice(0,80),description:String(record.description||'').slice(0,600),favorite:record.favorite===true,edited:record.edited===true,
  targets:Array.isArray(record.targets)&&record.targets.length<=256?record.targets.map(target=>({deviceId:typeof target?.deviceId==='string'?target.deviceId:'',action:typeof target?.action==='string'?target.action:''})):[]};
}

export function validateLightingScene(scene,devices){
 const errors=[],lights=new Map(devices.filter(device=>device.type==='light').map(device=>[device.id,device]));
 if(typeof scene?.id!=='string'||!scene.id.trim()||scene.id.length>=100)errors.push('场景标识无效，请重新创建场景。');
 if(!String(scene?.name||'').trim())errors.push('请填写场景名称。');
 if(String(scene?.description||'').length>600)errors.push('使用说明最多600个字符。');
 if(String(scene?.name||'').length>80)errors.push('场景名称最多80个字符。');
 if(!Array.isArray(scene?.targets)||!scene.targets.length||scene.targets.length>256)return [...errors,'请选择1–256个照明回路并配置动作。'];
 const seen=new Set();
 for(const target of scene.targets){
  if(!target||!lights.has(target.deviceId))errors.push('存在不属于当前站点照明目录的回路，请重新绑定。');
  if(seen.has(target?.deviceId))errors.push('同一回路不能重复配置。');seen.add(target?.deviceId);
  if(!LIGHTING_ACTIONS.some(([value])=>value===target?.action))errors.push('回路动作只能是开启、关闭或保持现状。');
  if(lights.get(target?.deviceId)?.dutyLighting&&target.action==='off')errors.push('值守回路不能加入批量关灯场景，请选择开启或保持现状。');
 }
 if(!scene.targets.some(target=>target&&['on','off'].includes(target.action)))errors.push('请至少为一个回路选择开启或关闭。');
 return [...new Set(errors)];
}

export function lightingSceneSummary(scene){
 const counts={on:0,off:0,keep:0};
 for(const target of scene.targets||[])if(Object.hasOwn(counts,target.action))counts[target.action]++;
 return `${counts.on} 开启 · ${counts.off} 关闭 · ${counts.keep} 保持`;
}

export function planLightingScene(scene,devices,getStatus){
 const errors=validateLightingScene(scene,devices);
 if(errors.length)return {errors,commands:[],kept:[],unavailable:[]};
 const byId=new Map(devices.filter(device=>device.type==='light').map(device=>[device.id,device]));
 const targets=new Map(scene.targets.map(target=>[target.deviceId,target.action])),commands=[],kept=[],unavailable=[];
 for(const device of byId.values()){
  const action=targets.get(device.id)||'keep';
  if(action==='keep'){kept.push(device);continue;}
  if(getStatus(device)!=='normal'||!['开启','关闭'].includes(device.value)){unavailable.push(device);continue;}
  commands.push({device,action});
 }
 return {errors:[],commands,kept,unavailable};
}

export function renderLightingSceneFields(scene,devices,{esc,icon}){
 const lights=devices.filter(device=>device.type==='light').sort((a,b)=>Number(!!b.dutyLighting)-Number(!!a.dutyLighting)||a.floor-b.floor||a.room.localeCompare(b.room,'zh-CN')),targets=new Map((scene.targets||[]).map(target=>[target.deviceId,target.action]));
 return `<div class="cfg-field is-wide"><label for="cfg-name">场景名称</label><input id="cfg-name" name="name" data-review-field="name" maxlength="80" value="${esc(scene.name)}"></div>
  <div class="cfg-field is-wide"><label for="cfg-description">使用说明</label><input id="cfg-description" name="description" data-review-field="description" maxlength="600" value="${esc(scene.description||'')}"></div>
  <div class="cfg-field is-wide"><label class="cfg-check"><input type="checkbox" data-review-field="favorite" ${scene.favorite?'checked':''}>试用时显示为首页常用场景</label></div>
  <div class="cfg-light-scene-intro"><strong>回路动作</strong><span>未指定或新增加的回路保持现状；值守回路保留照明。</span></div>
  <div class="cfg-light-scene-targets">${lights.map(device=>`<div class="cfg-light-scene-target"><span class="cfg-light-scene-icon">${icon('lighting')}</span><div><strong>${esc(device.name)}${device.dutyLighting?'<em>值守</em>':''}</strong><small>${device.floor}F · ${esc(device.room)}</small></div><div class="cfg-scene-action-group" role="group" aria-label="${esc(device.name)}场景动作">${LIGHTING_ACTIONS.map(([value,label])=>`<button type="button" data-scene-device="${esc(device.id)}" data-scene-action="${value}" class="${(targets.get(device.id)||'keep')===value?'active':''}" aria-pressed="${(targets.get(device.id)||'keep')===value}" ${device.dutyLighting&&value==='off'?'disabled title="值守回路不参与批量关灯"':''}>${label}</button>`).join('')}</div></div>`).join('')}</div>`;
}
