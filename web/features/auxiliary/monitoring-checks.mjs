import {monitoringProfile,compatibleMonitoringSlot} from './monitoring.mjs';
import {enabledModulesFor} from './model.mjs';
import {validateClient} from '@powercomm/channel-ui/model';

// Checks describe the local draft against version-bound catalog evidence. They
// never assign business semantics, rewrite a binding or attest interoperability.
export function monitoringDirectoryChecks(directory,{points=[],channels=[],pointsComplete=false,channelsComplete=false}={}){
  const devices=new Map(directory.equipment.map(e=>[e.equipmentId,e])),areas=new Map(directory.areas.map(a=>[a.areaId,a]));
  const pointMap=new Map(points.map(p=>[p.id,p])),channelMap=new Map(channels.map(c=>[c.id,c])),enabled=new Set(enabledModulesFor(directory));
  return directory.equipment.filter(e=>e.auxiliaryMonitoring).map(device=>{
    const m=device.auxiliaryMonitoring,profile=monitoringProfile(m.profileId),issues=[];
    const add=(code,message,level='missing')=>issues.push({code,message,level});
    if(!profile){add('profile','专用类型或版本不可识别');return {device,profile:null,roles:[],issues,status:'missing'};}
    if(!enabled.has(profile.module))add('module','对应业务模块未启用','attention');
    if(m.zoneAreaId){if(areas.get(m.zoneAreaId)?.stationId!==device.stationId)add('zone','业务区域缺失或跨站');}
    else if(['fireDevice','security'].includes(profile.topology))add('zone','尚未配置防火区域 / 安防防区');
    if(profile.topology==='fireDevice'){
      const controller=devices.get(m.controllerEquipmentId);
      if(!controller||controller===device||controller.stationId!==device.stationId||controller.auxiliaryMonitoring?.profileId!=='fireController')add('controller','消防主机未配置、缺失、跨站或类型不符');
      else if(controller.configurationStatus!=='ready')add('controllerPending','关联消防主机仍待组态','attention');
      if(!m.circuit?.trim())add('circuit','尚未配置消防回路');
    }
    if(!!m.externalSystemId!==!!m.externalObjectId)add('external','外部系统与对象目录 ID 未成对填写');
    const seen=new Set();
    for(const targetId of m.relatedEquipmentIds){
      const target=devices.get(targetId),targetProfile=monitoringProfile(target?.auxiliaryMonitoring?.profileId);
      if(seen.has(targetId)||!target||target===device||target.stationId!==device.stationId||!['camera','patrol'].includes(targetProfile?.id)||['camera','patrol'].includes(profile.id))add('related',`关联视频 / 巡视设备无效：${targetId}`);
      else if(!enabled.has(targetProfile.module))add('relatedModule',`关联设备的业务模块未启用：${targetId}`,'attention');
      seen.add(targetId);
    }
    if(!m.signals.length)add('signals','尚未配置任何监视角色');
    const roleSlots=new Map();for(const s of m.signals)roleSlots.set(s.slotId,(roleSlots.get(s.slotId)||0)+1);
    const roles=profile.roles.map(role=>{
      const matches=m.signals.filter(s=>s.role===role.id),signal=matches[0],slot=signal&&device.slots.find(s=>s.slotId===signal.slotId);
      const bindings=signal?device.pointBindings.filter(b=>b.slotId===signal.slotId):[],binding=bindings[0],point=pointMap.get(binding?.pointId);
      const findings=[],find=(code,message,level='missing')=>findings.push({code,message,level});
      if(!signal){if(role.required)find('role','缺少必需角色');return {...role,configured:false,slotId:'',pointId:'',point:null,source:null,findings,status:role.required?'missing':'optional'};}
      if(matches.length!==1||roleSlots.get(signal.slotId)!==1)find('duplicate','角色或角色槽重复');
      if(!compatibleMonitoringSlot(role,slot))find('slot','角色槽缺失或类型 / 单位不符');
      const bit=role.types.includes('single_point');
      if(bit&&typeof signal.activeValue!=='boolean')find('polarity','单点极性尚未明确确认');
      if(!bit&&Object.hasOwn(signal,'activeValue'))find('polarity','非单点角色不能使用布尔极性');
      if(bindings.length!==1)find('binding',bindings.length?'角色槽绑定重复':'角色槽未绑定逻辑点');
      else if(!point)find('point',pointsComplete?'未在完整可读草稿点表中找到绑定点':'绑定点尚未读取核验',pointsComplete?'missing':'unverified');
      else if(!role.types.includes(point.type)||!slot?.allowedPointTypes.includes(point.type)||point.unit!==slot.unit)find('pointType','绑定点类型 / 单位与角色槽不符');
      const inputs=point?.inputs||[],active=inputs.filter(input=>input.enabled),input=active.length===1?active[0]:null,channel=channelMap.get(input?.channelId);
      let source=null;
      if(point){
        if(active.length!==1)find('source',active.length?'存在多个启用来源，需核对唯一采集归属':'尚无启用的 IEC 104 输入；其他协议来源需另行核验',active.length?'missing':'unverified');
        else{
          source={...input,nodeId:channel?.nodeId||''};
          if(!channel)find('channel',channelsComplete?'未在完整可读草稿通道表中找到来源通道':'来源通道尚未读取核验',channelsComplete?'missing':'unverified');
          else if(channel.protocol!=='iec104')find('protocol','当前检查仅核验 IEC 104 来源，其他协议待核验','unverified');
          else if(!channel.enabled||!['采集','双向'].includes(channel.roleLabel)||channel.nodeId==='unassigned'||!channel.settings||validateClient(channel.settings))find('channelConfig','来源通道未启用、未分配节点、非采集角色或参数无效');
        }
      }
      const status=findings.some(f=>f.level==='missing')?'missing':findings.length?'unverified':'checked';
      return {...role,configured:true,slotId:signal.slotId,pointId:binding?.pointId||'',point,source,activeValue:signal.activeValue,findings,status};
    });
    for(const signal of m.signals)if(!profile.roles.some(r=>r.id===signal.role))add('unknownRole',`未知角色：${signal.role}`);
    const missing=issues.some(i=>i.level==='missing')||roles.some(r=>r.status==='missing'),unverified=roles.some(r=>r.status==='unverified');
    const status=missing?'missing':unverified?'unverified':issues.length?'attention':'checked';
    return {device,profile,roles,issues,status};
  });
}
export const monitoringCheckLabels=Object.freeze({missing:'发现缺项',unverified:'待核验',attention:'需确认',checked:'配置已核对',optional:'选配未配置'});
