import React from 'react';
import './point-file-warnings.css';

// Only combine known messages when their sheet name can be retained exactly.
export function summarizePointFileWarnings(warnings){
  const grouped=new Map(),items=[];
  for(const warning of warnings){
    const pattern=warning.code==='DEVICE_CHANNEL_NOTES_SKIPPED'?/^(.+) 的表头外说明列未生成点位，请核对点名及现场地址。$/:warning.code==='CONTROL_SHEET_SKIPPED'?/^(.+) 未自动生成控制点；控制配置需另行核对。$/:null;
    const match=pattern&&pattern.exec(warning.message||'');
    if(!match){items.push(warning.message);continue;}
    if(!grouped.has(warning.code)){const group={code:warning.code,names:[]};grouped.set(warning.code,group);items.push(group);}
    grouped.get(warning.code).names.push(match[1]);
  }
  return items.map(item=>typeof item==='string'?item:item.code==='DEVICE_CHANNEL_NOTES_SKIPPED'?`${item.names.join('、')}的表头外说明列未生成点位，请核对点名及现场地址。`:`${item.names.join('、')}未自动生成控制点；控制配置需另行核对。`);
}
export function PointFileWarnings({warnings}){
  if(!warnings?.length)return null;
  return <details className="point-file-warnings"><summary>存在待核对项 · 查看详情</summary><ul>{summarizePointFileWarnings(warnings).map((message,index)=><li key={index}>{message}</li>)}</ul></details>;
}
