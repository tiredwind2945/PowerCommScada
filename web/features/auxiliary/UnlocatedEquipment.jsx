import React from 'react';

export function UnlocatedEquipment({devices,models,screenId,onOpenPlacement}){
  if(!devices.length)return null;
  function open(device,index){
    const placementQueue=[...devices.slice(index),...devices.slice(0,index)].map(item=>item.equipmentId);
    onOpenPlacement({equipmentId:device.equipmentId,equipmentName:device.name,screenId,placementQueue});
  }
  return <details className="aux-directory-room">
    <summary>未定位设备 <span>{devices.length} 台</span></summary>
    {devices.map((device,index)=><button type="button" className="device-side-item" key={device.equipmentId} disabled={!onOpenPlacement}
      title={onOpenPlacement?'在设备位置中调整':'需要设备编辑权限'} onClick={()=>open(device,index)}>
      <span className="device-side-copy"><strong>{models.get(device.equipmentId)?.displayName||device.name}</strong></span>
    </button>)}
  </details>;
}
