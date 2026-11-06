import {sortDraftPointRows} from '../points/quick-forward-browse-model.mjs';
import {createScadaChannelClient} from '../channels/scada-client.mjs';
import {createForwardingClient} from './client.mjs';
import {sendModeLabels} from './model.mjs';

const configurationIssue = message => Object.assign(new Error(message), {configurationIssue:true});

export async function readMappingReview(context, revisionRowVersion, signal, fetcher) {
  const client = createForwardingClient(context, fetcher);
  const saved = await client.draft(signal);
  if (saved.revisionRowVersion !== revisionRowVersion) throw configurationIssue('映射与当前草稿版本不一致，请重新检查。');
  const channels=[];let channelCursor='';const channelClient=createScadaChannelClient(context,fetcher);
  do {
    const page=await channelClient.list(context.revisionId,channelCursor,signal);
    if(page.revisionRowVersion!==revisionRowVersion)throw configurationIssue('采集通道版本已变化，请重新检查。');
    channels.push(...page.channels);if(channels.length>256)throw configurationIssue('通道超过完整核对上限。');channelCursor=page.nextAfterChannelId;
  }while(channelCursor);
  let cursor = ''; const points = [];
  do {
    const page = await client.sources({afterPointId: cursor, limit: 128}, signal);
    if (page.revisionRowVersion !== revisionRowVersion) throw configurationIssue('读取期间配置已变化，请重新检查。');
    points.push(...page.points);
    if (points.length > 40000) throw configurationIssue('完整映射核对超过 40000 点上限。');
    cursor = page.nextAfterPointId;
  } while (cursor);
  let published=null,comparisonAvailable=true;
  try{published=await client.published(signal);}catch(error){if(error.status===401||signal?.aborted)throw error;if(error.status!==404)comparisonAvailable=false;}
  // Re-read the CAS at the end: never combine pages from an earlier draft with a newer mapping.
  const latest = await client.draft(signal);
  if (latest.revisionRowVersion !== revisionRowVersion || latest.contentSha256 !== saved.contentSha256) throw configurationIssue('读取期间映射已变化，请重新检查。');
  return {projectId: context.projectId, revisionId: context.revisionId, revisionRowVersion,
    configurationRowVersion: saved.configurationRowVersion, contentSha256: saved.contentSha256,
    published,comparisonAvailable,configuration: saved.configuration, points: sortDraftPointRows(points.map(point=>({point}))).map(row=>row.point), channels};
}
export const mappingColumns = ['点名', '逻辑点 ID', '采集地址 / 公共地址 / IOA / 类型', '接收目标', '接收地址', '接收端索引 / 地址', '转换', '发送策略', '状态'];
export const visibleMappingColumns = mappingColumns.filter((_, index) => index !== 1);
export function visibleMappingRows(review) {return mappingRows(review).map(row=>row.filter((_,index)=>index!==1));}
export function mappingRows(review) {
  const config = review.configuration, destinations = new Map(config.destinations.map(d => [d.destinationId, d]));
  const rows = [];
  for (const point of review.points) {
    const input = point.sourceKind === 'calculated' ? '计算点' : point.inputs.map(i => (()=>{const channel=review.channels?.find(c=>c.id===i.channelId),c=channel?.settings;return `${c?`${c.remoteAddress}:${c.port} / CA ${c.commonAddress}`:i.channelId} / IOA ${i.ioa} / 类型 ${i.typeId}${i.enabled&&channel?.enabled!==false?'':'（停用）'}`;})()).join('；') || '未绑定';
    const mappings = config.mappings.filter(m => m.sourcePointId === point.id);
    for (const m of mappings.length ? mappings : [null]) {
      const d = destinations.get(m?.destinationId), p = d?.[d.protocol];
      const address = m?.udpAddress ? `${d?.udpSender?.stationId!==undefined?`站号 ${d.udpSender.stationId} / `:''}${m.udpAddress.monitorIndex ?? m.udpAddress.key}` : m?.iec104Address ? `IOA ${m.iec104Address.ioa} / 类型 ${m.iec104Address.typeId}` : m?.modbusAddress ? `${m.modbusAddress.unitId}/${m.modbusAddress.table}/${m.modbusAddress.offset}` : '—';
      rows.push([point.name, point.id, input, d?.name || '未转发', p ? `${p.remoteAddress ?? p.listenAddress}:${p.remotePort ?? p.port}${d?.iec104Server ? ` / 公共地址 ${p.commonAddress}` : ''}` : '—', address,
        m ? m.operation==='direct'&&m.scale===1&&m.offset===0?'原值转发':`${m.operation} × ${m.scale} + ${m.offset}` : '—', d ? `${sendModeLabels[d.sendPolicy.mode]}${['periodic','changeOrPeriodic'].includes(d.sendPolicy.mode) ? ` / ${d.sendPolicy.intervalMs}ms` : ''}` : '—',
        !m ? '未配置映射' : !d ? '接收目标缺失' : !m.enabled || !d.enabled ? '停用' : point.sourceStatus !== 'active' ? '来源待核验' : point.sourceKind!=='calculated'&&(!point.inputs.length||point.inputs.some(i=>!i.enabled||!review.channels?.some(c=>c.id===i.channelId&&c.enabled))) ? '采集来源缺失或停用' : '配置启用']);
    }
  }
  const known = new Set(review.points.map(p => p.id));
  for (const m of config.mappings) if (!known.has(m.sourcePointId)) rows.push(['来源缺失', m.sourcePointId, '无法核验', destinations.get(m.destinationId)?.name || m.destinationId, '—', '—', '—', '—', '来源缺失']);
  return rows;
}
export function mappingCsv(review) {
  // Prevent spreadsheet formula execution, including imported point names.
  const cell = value => '"' + (/^[=+\-@\t\r]/.test(String(value)) ? "'" : '') + String(value).replaceAll('"', '""') + '"';
  return '\uFEFF' + [['工程',review.projectId,'修订',review.revisionId,'版本',review.revisionRowVersion],mappingColumns,...mappingRows(review)].map(r => r.map(cell).join(',')).join('\r\n');
}
export function downloadMapping(review) {
  const url = URL.createObjectURL(new Blob([mappingCsv(review)], {type:'text/csv;charset=utf-8'}));
  const a = document.createElement('a'); a.href = url; a.download = `映射核对-${review.revisionId}.csv`; a.click(); setTimeout(() => URL.revokeObjectURL(url), 1000);
}
export const mappingFilters=[['all','全部'],['attention','需关注'],['unmapped','未映射'],['disabled','停用'],['source','来源异常'],['changed','转发新增 / 调整']];
export function mappingReviewRecords(review) {
  const rows=mappingRows(review),previous=review.published?.configuration;
  const oldMappings=new Map(previous?.mappings.map(m=>[m.mappingId,m])||[]),oldDestinations=new Map(previous?.destinations.map(d=>[d.destinationId,d])||[]);
  const destinations=new Map(review.configuration.destinations.map(d=>[d.destinationId,d]));
  const ordered=[];
  for(const point of review.points){const ms=review.configuration.mappings.filter(m=>m.sourcePointId===point.id);ordered.push(...(ms.length?ms:[null]));}
  const ids=new Set(review.points.map(p=>p.id));ordered.push(...review.configuration.mappings.filter(m=>!ids.has(m.sourcePointId)));
  return rows.map((row,index)=>{
    const m=ordered[index],old=m&&oldMappings.get(m.mappingId),flags=[];
    if(row[8]==='未配置映射')flags.push('unmapped');else if(row[8]==='停用')flags.push('disabled');else if(row[8]!=='配置启用')flags.push('source');
    const change=review.comparisonAvailable!==true||!m?'unknown':!old?'added':JSON.stringify(old)!==JSON.stringify(m)||JSON.stringify(oldDestinations.get(m.destinationId))!==JSON.stringify(destinations.get(m.destinationId))?'modified':'unchanged';
    return {row,flags,change,search:row.filter((_,i)=>i!==1).join(' ').toLocaleLowerCase()};
  });
}
export function filterMappingRecords(records,{query='',filter='all'}={}) {
  const q=query.trim().toLocaleLowerCase();
  return records.filter(r=>(!q||q.split(/\s+/).every(t=>r.search.includes(t)))&&(filter==='all'||filter==='attention'&&r.flags.length||filter==='changed'&&['added','modified'].includes(r.change)||r.flags.includes(filter)))
    .sort((a,b)=>Number(!!b.flags.length)-Number(!!a.flags.length)||Number(['added','modified'].includes(b.change))-Number(['added','modified'].includes(a.change)));
}
export function renderMappingReview(element, review) {
  element.replaceChildren();element.classList.add('pc-mapping-review');
  const records=mappingReviewRecords(review),attention=records.filter(r=>r.flags.length).length;
  const title=document.createElement('p');title.textContent=`完整映射核对 · ${review.points.length} 点 · ${review.configuration.mappings.length} 条映射 · ${attention} 条需关注 · 草稿版本 ${review.revisionRowVersion}`;
  const tools=document.createElement('div');tools.className='pc-mapping-tools';
  const searchLabel=document.createElement('label');searchLabel.textContent='查找映射';const search=document.createElement('input');search.type='search';search.placeholder='点名、IOA、接收索引或地址';search.setAttribute('aria-label','搜索完整映射');searchLabel.append(search);
  const filterLabel=document.createElement('label');filterLabel.textContent='状态';const filter=document.createElement('select');filter.setAttribute('aria-label','映射状态筛选');
  for(const [value,label] of mappingFilters){const option=document.createElement('option');option.value=value;option.textContent=label;option.disabled=value==='changed'&&!review.comparisonAvailable;filter.append(option);}filterLabel.append(filter);
  const button=document.createElement('button');button.type='button';button.textContent='导出完整映射 CSV';button.addEventListener('click',()=>downloadMapping(review));tools.append(searchLabel,filterLabel,button);
  const note=document.createElement('p');note.className='pc-mapping-note';
  const removed=review.published?.configuration.mappings.filter(m=>!review.configuration.mappings.some(n=>n.mappingId===m.mappingId)).length||0;
  note.textContent=review.comparisonAvailable?`异常项优先；转发变化对比${review.published?'当前已发布配置':'首次发布空配置'}，包含接收端参数和映射变化，不包含采集地址变化。${removed?`另有 ${removed} 条原转发映射将被移除，请核对。`:''}`:'异常项优先；已发布配置对比暂不可用，不能判断本次转发变化。';
  const result=document.createElement('p');result.setAttribute('role','status');
  const region=document.createElement('div');region.className='pc-mapping-table';region.tabIndex=0;region.setAttribute('role','region');region.setAttribute('aria-label','完整输入输出映射');
  const table=document.createElement('table');table.className='eg-table forward-mapping-review-table';const head=table.createTHead().insertRow();
  for(const label of [...visibleMappingColumns,'转发变化']){const th=document.createElement('th');th.textContent=label;head.append(th);}
  const body=table.createTBody();region.append(table);
  const render=()=>{const matches=filterMappingRecords(records,{query:search.value,filter:filter.value});body.replaceChildren();result.textContent=`显示 ${matches.length} / ${records.length} 条映射；CSV 始终导出完整内容。`;
    for(const record of matches){const tr=body.insertRow();tr.dataset.attention=String(!!record.flags.length);for(const value of [...record.row.filter((_,i)=>i!==1),({added:'新增',modified:'已调整',unchanged:'无变化',unknown:'未比较'})[record.change]])tr.insertCell().textContent=value;}
    if(!matches.length){const td=body.insertRow().insertCell();td.colSpan=9;td.textContent='没有匹配的映射，可清空搜索或切换状态。';}
    region.scrollTop=0;
  };
  search.addEventListener('input',render);filter.addEventListener('change',render);element.append(title,tools,note,result,region);render();
}
