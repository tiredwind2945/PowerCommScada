import {readPointPaste} from './point-paste.mjs';

const decimal=/^-?(?:0|[1-9]\d*)(?:\.\d+)?$/;
export function controlPasteFields(text,analog){
  return readPointPaste(text,{columns:analog?7:3}).map(({line,name,fields})=>{
    const ioa=fields[1];
    if(!/^[0-9]{1,8}$/.test(ioa)||Number(ioa)<1||Number(ioa)>0xffffff)
      throw Error(`第 ${line} 行：请填写从设备命令点表核实的命令点号（1～16777215）。`);
    if(analog){
      const [, ,feedbackName,minimum,maximum,step,tolerance]=fields;
      if(!feedbackName||feedbackName.length>200||/[\u0000-\u001f\u007f]/.test(feedbackName)
        ||[minimum,maximum,step,tolerance].some(value=>!decimal.test(value)||value.length>32)
        ||Number(minimum)>Number(maximum)||Number(step)<=0||Number(tolerance)<0)
        throw Error(`第 ${line} 行：请填写独立反馈点名、有效上下限、正步长和非负允许偏差。`);
      return {line,name,ioa,action:'setpoint',feedbackName,minimum,maximum,step,tolerance};
    }
    const action=fields[2]==='分闸'?'open':fields[2]==='合闸'?'close':null;
    if(!action)throw Error(`第 ${line} 行：动作必须是“分闸”或“合闸”。`);
    return {line,name,ioa,action};
  });
}
export const controlPastePrompt=analog=>analog
  ?'按列粘贴：关联遥测点名、设备命令点号、独立反馈遥测点名、最小值、最大值、步长、反馈允许偏差。命令点号须已核对；不修改原点或自动转发。'
  :'按列粘贴：关联单点遥信名、设备命令点号、动作（分闸或合闸）。命令点号须已核对；不修改原点或自动转发。';
export function checkPasteConflict(existing,target,ioa,line){
  if(existing.some(row=>(row.pointId===target.pointId&&row.action===target.action)||
    ((row.action==='setpoint')===(target.action==='setpoint')&&ioa(row)===ioa(target)&&
      (row.pointId!==target.pointId||row.equipmentId!==target.equipmentId||row.action===target.action))))
    throw Error(`第 ${line} 行：同点动作已存在，或命令点号与现有/本次新增点冲突。`);
}
