import React,{useEffect,useMemo,useState} from 'react';
import {createDataClient} from '../data/client.mjs';
import {channelKeyFor} from '../data/model.mjs';
import {conditionNames} from './model.mjs';
import {alarmConditionSummary} from './summary.mjs';

const emptyLabels={points:new Map(),channels:new Map()};

export function usePublishedRuleLabels({projectId,revisionId,rules,epoch,visible}) {
  const [catalog,setCatalog]=useState(null);
  const key=JSON.stringify([projectId,revisionId,epoch]);
  const targets=useMemo(()=>{
    const points=new Set(),channels=new Set();
    for(const {rule} of rules||[]){
      if(rule.kind==='channelConnectionLost')channels.add(channelKeyFor(rule));
      points.add(rule.pointId);
    }
    return JSON.stringify([[...points].sort(),[...channels].sort()]);
  },[rules]);
  useEffect(()=>{
    if(!visible||!revisionId||!projectId)return;
    const request=new AbortController();
    const client=createDataClient();
    const scope={projectId,expectedActiveRevisionId:revisionId};
    const [pointIds,channelKeys]=JSON.parse(targets).map(values=>new Set(values));
    function showNames(list,names) {
      if(!request.signal.aborted)setCatalog(previous=>({...(previous?.key===key?previous:emptyLabels),key,[list]:names}));
    }
    async function readCatalog(read,list,cursor,nextCursor,size,limit,wanted,id,available) {
      let after=null;
      const names=new Map();
      for(let page=0;wanted.size&&page<limit;page++){
        const result=await read({...scope,limit:size,[cursor]:after},request.signal);
        if(request.signal.aborted)return;
        for(const row of result[list]){
          if(wanted.delete(row[id])&&available(row))names.set(row[id],row);
        }
        after=result[nextCursor];
        if(!after)break;
      }
      showNames(list,names);
    }
    // Label lookup is optional and uses the same permission and revision checks as the point table.
    void readCatalog(client.points,'points','afterPointId','nextAfterPointId',400,10,pointIds,'pointId',
      point=>!point.metadataUnavailable&&point.metadataRevisionId===revisionId).catch(()=>showNames('points',new Map()));
    void readCatalog(client.channels,'channels','afterChannelKey','nextAfterChannelKey',100,3,channelKeys,'channelKey',
      channel=>!channel.archived).catch(()=>showNames('channels',new Map()));
    return ()=>request.abort();
  },[key,projectId,revisionId,targets,visible]);
  return visible&&catalog?.key===key?catalog:emptyLabels;
}

function readableName(entry,id){
  const name=entry?.name?.trim();
  return name&&name!==id?name:'';
}

export function alarmRuleObject(rule,labels=emptyLabels){
  if(rule.kind==='nodeConnectionLost')return '采集节点';
  if(rule.kind==='crossPoint')return '组合点位';
  if(rule.kind==='channelConnectionLost')return readableName(labels.channels.get(channelKeyFor(rule)),rule.channelId)||'采集通道';
  return readableName(labels.points.get(rule.pointId),rule.pointId)||(rule.sourceKind==='calculated'?'计算点位':'监测点位');
}

export function alarmRuleCondition(rule,labels=emptyLabels){
  const point=labels.points.get(rule.pointId);
  const sustained=rule.activationDelayMillis?`，持续 ${rule.activationDelayMillis/1000} 秒`:'';
  switch(rule.kind){
    case 'channelConnectionLost':
    case 'nodeConnectionLost':return `连接中断${sustained}`;
    case 'heartbeatTimeout':return `${rule.activationDelayMillis/1000} 秒未收到心跳`;
    case 'booleanEquals':return `状态为 ${point?.stateSemantics?.[rule.booleanValue?'trueText':'falseText']||Number(rule.booleanValue)}${sustained}`;
    case 'doublePointEquals':return `状态为${rule.doublePointValue===(point?.stateSemantics?.closedValue||'on')?'合位':'分位'}${sustained}`;
    case 'analogHigh':
    case 'integerHigh':return `≥ ${rule.threshold}${point?.unit?` ${point.unit}`:''}${sustained}`;
    case 'analogLow':
    case 'integerLow':return `≤ ${rule.threshold}${point?.unit?` ${point.unit}`:''}${sustained}`;
    case 'compound':
    case 'crossPoint':return `${rule.combination==='all'?'全部条件满足':'任一条件满足'}${sustained}`;
    default:return `${conditionNames[rule.kind]}${sustained}`;
  }
}

export function alarmRuleName(rule,labels){
  return `${alarmRuleObject(rule,labels)} · ${alarmRuleCondition(rule,labels)}`;
}

export function alarmOccurrenceName(rule,labels){
  const source=alarmRuleObject(rule,labels);
  if(['booleanEquals','doublePointEquals'].includes(rule.kind))return source;
  if(['nodeConnectionLost','channelConnectionLost'].includes(rule.kind))return `${source}连接中断`;
  if(rule.kind==='crossPoint')return '跨点组合告警';
  return `${source} · ${conditionNames[rule.kind]}`;
}

export function alarmRuleHealth(state){
  if(!state?.synchronized)return '待同步';
  if(state.indeterminate)return '判定不确定';
  return '';
}

export function RuleDetails({rule,children,label='详情'}){
  return <details className="pc-alarm-row-evidence pc-alarm-rule-details">
    <summary>{label}</summary>
    {children}
    <small>{alarmConditionSummary(rule)}</small>
    <small>规则编号 {rule.ruleId} · 版本 {rule.ruleVersion}</small>
    <small>{rule.kind==='crossPoint'?'查询锚点':'点位编号'} {rule.pointId}</small>
    {rule.sourceKind==='calculated'?<small>中心计算</small>:<small>采集节点 {rule.nodeId} · 通道 {rule.channelId}</small>}
    {rule.guidance&&<small className="pc-alarm-guidance">{rule.guidance}</small>}
  </details>;
}
