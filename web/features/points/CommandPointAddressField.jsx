import React from 'react';

export function CommandPointAddressField({label='设备命令点号',value,disabled,onChange}){
  return <label>{label}<input type="number" min="1" max="16777215" step="1" required value={value}
    disabled={disabled} onChange={e=>onChange(e.target.value)} placeholder="按已核对的命令点表填写"/></label>;
}
