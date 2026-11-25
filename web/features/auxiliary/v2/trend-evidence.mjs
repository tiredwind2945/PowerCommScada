// Standalone review history: show only supplied observations, never synthesize a waveform.
const HOUR_MS=3600000;
const MAX_SAMPLES=120;
const qualityLabels={good:'良好',bad:'无效',stale:'陈旧',suspect:'可疑',unknown:'未知'};
const finiteTime=value=>typeof value==='string'&&Number.isFinite(Date.parse(value));
const temperatureValue=value=>typeof value==='number'&&Number.isFinite(value)?value:null;
const clock=value=>value?.match(/\d{2}:\d{2}:\d{2}/)?.[0]||'时标缺失';
const sourceLabel=value=>value?.replace('T',' ').replace(/(?:Z|[+-]\d{2}:\d{2})$/,'')||'时标缺失';
const rounded=value=>Number(value.toFixed(2));

function temperatureHistory(device,period){
 const raw=Array.isArray(device?.history)?device.history:[];
 const sourceMs=finiteTime(device?.sourceTime)?Date.parse(device.sourceTime):null;
 const timed=raw.filter(sample=>finiteTime(sample?.time)).map(sample=>({
  time:sample.time,ms:Date.parse(sample.time),value:temperatureValue(sample.temperature),quality:sample.quality||'unknown'
 })).sort((a,b)=>a.ms-b.ms);
 // A missing current source time is not replaced with the browser's wall clock.
 const end=sourceMs??timed.at(-1)?.ms??null;
 const hours=period==='24h'?24:8;
 const inRange=end===null?[]:timed.filter(sample=>sample.ms<=end&&sample.ms>=end-hours*HOUR_MS);
 const samples=inRange.slice(-MAX_SAMPLES).map(sample=>({...sample,valid:sample.quality==='good'&&sample.value!==null}));
 return {samples,hours,sourceMs,invalidTime:raw.length-timed.length,
  afterSource:sourceMs===null?0:timed.filter(sample=>sample.ms>sourceMs).length,
  omitted:Math.max(0,inRange.length-MAX_SAMPLES),validCount:samples.filter(sample=>sample.valid).length};
}

function sampleQuality(sample){
 return sample.value===null?'量测缺失':qualityLabels[sample.quality]||qualityLabels.unknown;
}

function historyPlot(device,history,{mini,esc}){
 const {samples,validCount}=history;
 if(!validCount)return `<p class="temperature-history-empty">${samples.length?'当前范围没有质量良好的温度样本，不生成趋势。':'当前范围没有温度历史样本，不生成趋势。'}</p>`;
 const values=samples.filter(sample=>sample.valid).map(sample=>sample.value);
 const upper=Number.isFinite(device?.limits?.temperature?.upper)?device.limits.temperature.upper:null;
 const extent=upper===null?values:[...values,upper];
 const low=Math.min(...extent),high=Math.max(...extent),padding=Math.max((high-low)*.18,.5);
 const min=low-padding,max=high+padding;
 const w=440,h=mini?76:176,left=48,right=18,top=22,bottom=mini?20:34;
 const start=samples[0].ms,end=samples.at(-1).ms;
 const x=sample=>start===end?(left+w-right)/2:left+(sample.ms-start)/(end-start)*(w-left-right);
 const y=value=>top+(max-value)/(max-min)*(h-top-bottom);
 const ticks=mini?'':[min,(min+max)/2,max].map(value=>`<line x1="${left}" x2="${w-right}" y1="${y(value)}" y2="${y(value)}" class="temperature-history-grid"/><text x="${left-8}" y="${y(value)+4}" text-anchor="end">${rounded(value)}</text>`).join('');
 const threshold=upper===null||mini?'':`<line x1="${left}" x2="${w-right}" y1="${y(upper)}" y2="${y(upper)}" class="temperature-history-limit"/><text x="${w-right}" y="${y(upper)-7}" text-anchor="end" class="temperature-history-limit-label">上限 ${esc(upper)}℃</text>`;
 // No sampling cadence is supplied by this fixture. Isolated points preserve unknown
 // intervals and prevent either two observations or bad-quality gaps implying continuity.
 const points=samples.map((sample,index)=>{
  const title=esc(`${sourceLabel(sample.time)} · ${sample.value===null?'量测缺失':sample.value+'℃'} · ${sampleQuality(sample)}`);
  if(!sample.valid)return `<text x="${x(sample)}" y="${h-bottom+3}" text-anchor="middle" class="temperature-history-invalid"><title>${title}</title>×</text>`;
  const label=!mini&&validCount<=2?`<text x="${x(sample)}" y="${y(sample.value)+18}" text-anchor="${samples.length===1?'middle':index===0?'start':'end'}" class="temperature-history-value">${esc(sample.value)}℃</text>`:'';
  return `<circle cx="${x(sample)}" cy="${y(sample.value)}" r="4" class="temperature-history-point"><title>${title}</title></circle>${label}`;
 }).join('');
 const axis=mini?'':`<text x="${left}" y="${h-8}">${esc(clock(samples[0].time))}</text>${start!==end?`<text x="${w-right}" y="${h-8}" text-anchor="end">${esc(clock(samples.at(-1).time))}</text>`:''}<text x="${left}" y="12">温度 / ℃</text>`;
 return `<svg class="temperature-history-chart ${mini?'is-mini':''}" viewBox="0 0 ${w} ${h}" role="img" aria-label="${esc(device?.name||'设备')}温度历史：${validCount}个有效演示样本，仅展示离散观测，不推断区间波动"><title>${esc(device?.name||'设备')} · ${samples.length}个演示样本 · 源时间 ${esc(sourceLabel(samples[0].time))} 至 ${esc(sourceLabel(samples.at(-1).time))}；未采样区间与无效质量不连线</title>${ticks}${threshold}${points}${axis}</svg>`;
}

export function renderTemperatureHistory(device,{period='8h',mini=false,currentKnown=true,esc}={}){
 const history=temperatureHistory(device,period);
 const {samples,validCount,hours}=history;
 const plot=historyPlot(device,history,{mini,esc});
 if(mini)return `<div class="temperature-history is-mini">${plot}<p class="temperature-history-note">${samples.length}个演示样本 · 仅离散观测</p></div>`;
 const first=samples[0],last=samples.at(-1);
 const coverage=first?(first.ms===last.ms?sourceLabel(first.time):`${sourceLabel(first.time)} — ${sourceLabel(last.time)}`):'无样本';
 const exclusions=[history.invalidTime?`${history.invalidTime}条缺少有效源时标，未绘入图中`:'',history.afterSource?`${history.afterSource}条晚于设备源时间，未用于趋势`:'',history.omitted?`当前范围另有${history.omitted}条较早样本，图中仅保留最近${MAX_SAMPLES}条`:''].filter(Boolean);
 const evidence=validCount===2?'仅有2个有效样本，可比较两个时刻的读数，不能判断区间内波动。':validCount===1?'仅有1个有效样本，不能判断变化。':'只展示已有离散样本，未采样区间和无效质量不连线。';
 return `<section class="temperature-history" aria-label="温度历史样本证据">
  <div class="temperature-history-summary"><strong>${samples.length}个演示样本</strong><span>${validCount}个有效 · ${samples.length-validCount}个无效 / 缺测</span></div>
  <p class="temperature-history-range">样本区间（UTC+8）<span>${esc(coverage)}</span></p>
  <p class="temperature-history-window">查询范围：截至${history.sourceMs===null?'末条历史样本':`源时间 ${esc(clock(device.sourceTime))}`}的${hours}小时；图轴按实际样本区间展示。</p>
  ${plot}
  <p class="temperature-history-note">${esc(evidence)}没有样本的时段不补绘数据。</p>
  ${!currentKnown?'<p class="temperature-history-warning">当前数据未知；以上历史样本不作为当前状态。</p>':''}
  ${history.sourceMs===null?'<p class="temperature-history-warning">缺少有效的当前源时标，无法确认历史与当前观测的衔接。</p>':''}
  ${exclusions.length?`<p class="temperature-history-warning">${esc(exclusions.join('；'))}。</p>`:''}
  ${samples.length?`<details class="temperature-history-details"><summary>查看源样本${samples.length>6?'（最近6条）':''}</summary><table aria-label="温度源样本"><thead><tr><th>源时间（UTC+8）</th><th>温度</th><th>质量</th></tr></thead><tbody>${samples.slice(-6).map(sample=>`<tr><td><time datetime="${esc(sample.time)}">${esc(sourceLabel(sample.time))}</time></td><td>${sample.valid?esc(sample.value)+'℃':'—'}</td><td>${esc(sampleQuality(sample))}</td></tr>`).join('')}</tbody></table></details>`:''}
 </section>`;
}
