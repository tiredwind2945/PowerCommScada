import {overviewInventory} from '../overview-v2.mjs';

// Reference diagrams adapted from powercommassets auxiliary-control-center/src/diagrams.jsx.
// The current site's equipment statistics are independent of the reference wiring.
export const homeDiagramKinds=Object.freeze([{id:'architecture',label:'架构图'},{id:'schematic',label:'原理图'}].map(Object.freeze));
const definitions={
 security:{controller:'门禁控制器',supply:['AC 220V','DC 12V'],groups:[['周界探测','电子围栏','红外对射探测器','双鉴探测器'],['出入口控制','门禁点','读卡器 / 电锁'],['联动对象','视频复核','声光告警']],branches:[['RS-485 总线','电子围栏主机','红外对射','双鉴探测器'],['干接点输入','周界报警输出','门磁 / 出门按钮'],['TCP / IP','门禁点','视频复核请求']],linkage:'视频复核 · 声光告警'},
 environment:{controller:'环境监控单元',supply:['AC 220V','DC 24V'],groups:[['环境感知','微气象传感器','温湿度传感器','SF₆ 监测传感器'],['环境调节','空调','除湿机','风机'],['联动对象','消防通风联动','水浸告警']],branches:[['RS-485 总线','微气象传感器','温湿度传感器','SF₆ 监测'],['继电器输出','空调','除湿机','排风机'],['4–20 mA / 开关量','越限告警','风机状态反馈']],linkage:'消防通风 · 水浸告警'},
 lighting:{controller:'灯光控制模块',supply:['AC 220V','DC 24V'],groups:[['照明回路','公共照明','继保室照明','配电室照明','巡视通道照明'],['控制方式','就地按钮','时控策略','远程控制'],['联动对象','入侵联亮','火警强亮']],branches:[['照明供电回路','公共照明','继保室','配电室','巡视通道'],['状态反馈 / 干接点','回路反馈','时控触发'],['以太网','远程控制接口']],linkage:'入侵联亮 · 火警强亮'},
 water:{controller:'给排水监控单元',supply:['AC 380V / AC 220V','DC 24V'],groups:[['给排水监测','水位传感器','水浸传感器','水表 / 阀门'],['就地设备','排水泵','电动阀','就地控制柜'],['管网监测','流量计','压力传感器','供水状态']],branches:[['4–20 mA / 开关量','水位 / 流量','水浸','压力 / 流量'],['状态反馈','泵运行反馈','阀位反馈','设备故障'],['控制输出','排水泵','电动阀','就地控制接口']],linkage:'液位联启 · 水浸告警'},
 fire:{controller:'消防报警控制器',supply:['AC 220V 主 / 备','DC 24V'],groups:[['火灾探测','烟感探测器','温感探测器','空气采样机','手动告警器'],['灭火设施','水喷雾系统','细水雾系统','气体灭火系统','消火栓系统'],['防排烟与疏散','防火阀','排烟阀','防火卷帘门','声光警报器'],['辅助监测','水浸传感器']],branches:[['探测总线','烟感探测器','温感探测器','空气采样机','手动告警器'],['灭火控制输出','气体灭火','细水雾','预作用','水喷雾'],['联动总线','排烟阀','防火阀','卷帘门','声光警报器']],linkage:'应急照明 · 通风联动'},
 emergency:{controller:'应急照明控制器',supply:['AC 220V','蓄电池组'],groups:[['应急回路','主控楼疏散照明','继保室疏散照明','配电室疏散照明','通道疏散照明'],['电源','主电 / 备电切换','蓄电池组','回路巡检'],['联动对象','火警强启','平时照明']],branches:[['应急照明回路','主控楼','继保室','配电室','疏散通道'],['状态反馈','主电 / 备电状态','回路状态','蓄电池状态'],['消防联动接口','火警强启','复位接口']],linkage:'火警强启 · 照明切换'},
 monitoring:{controller:'在线监测采集单元',supply:['AC 220V','DC 24V'],groups:[['主变监测','油中溶解气体监测','铁芯接地电流监测'],['GIS 与容性设备','局部放电监测','容性设备监测','避雷器监测'],['联动对象','数据上送','异常复核']],branches:[['监测通道','油色谱','铁芯接地电流'],['监测通道','局部放电','容性设备','避雷器'],['通信接口','IEC 61850','数据汇集']],linkage:'监测上送 · 异常复核'},
 inspection:{controller:'巡视主机',supply:['AC 220V','DC 48V'],groups:[['视频前端','全景 / 高清枪机','球机 / 云台','红外热成像','防爆半球机'],['机器人与声纹','巡检机器人','声纹监测装置'],['网络','组网交换机'],['联动对象','告警视频复核','火警画面确认']],branches:[['视频流 RTSP','全景 / 枪机','球机 / 云台','热成像','防爆半球'],['机器人专网','巡检机器人','充电桩'],['声纹 / 网络','声纹监测装置','组网交换机']],linkage:'告警视频复核 · 火警画面确认'},
};
export const validHomeDiagram=reference=>!!reference&&Object.hasOwn(definitions,reference.systemId)&&homeDiagramKinds.some(kind=>kind.id===reference.kind);
// Select an illustration by diagram label. The diagram and statistics still use
// their own device definitions and never use the illustration to classify data.
const iconPatterns=[
 ['air-conditioner',/空调|除湿/],
 ['fan',/风机|通风|排烟|空气采样/],
 ['battery',/蓄电池|电池组/],
 ['power',/^(AC|DC) |主电|备电|供电|电源|充电桩/],
 ['lighting',/照明|联亮|强亮|强启|疏散通道/],
 ['drop',/水位|液位|水浸|水表|流量|供水|水喷雾|水雾|消火栓/],
 ['gear',/水泵|电动阀|阀位/],
 ['door',/门禁|门磁|读卡|电锁|卷帘/],
 ['alarm',/声光|手报|手动告警|报警输出|越限|故障|警报/],
 ['eye',/视频|枪机|球机|半球|热成像|全景|画面确认/],
 ['security',/围栏|红外|双鉴|周界|入侵/],
 ['fire',/烟感|温感|灭火|火警|消防/],
 ['cloud-sun',/气象/],
 ['environment',/温湿度|温度|湿度/],
 ['chart',/SF[₆6]|气体|油色谱|放电|避雷器|容性|密度|量测|电流|压力/],
 ['signal',/交换机|上送|汇集|以太网|IEC|远程|声纹/],
 ['building',/继保室|配电室|主控楼/],
 ['gear',/控制|反馈|接口|时控|复位|采集|主机|巡检/],
];
const diagramIcon=value=>iconPatterns.find(([,pattern])=>pattern.test(value))?.[0]||'devices';

function wrap(value,limit){
 const lines=[];
 let line='',width=0;
 for(const char of value){
   const advance=char.charCodeAt(0)<128?0.6:1;
   if(line&&width+advance>limit){lines.push(line.trim());line='';width=0;}
   line+=char;width+=advance;
 }
 if(line)lines.push(line.trim());
 return lines;
}
function label(x,y,value,esc,{size=19,anchor='middle',length=24}={}){
 const lines=wrap(value,length),start=y-(lines.length-1)*size*.65;
 return `<text x="${x}" y="${start}" text-anchor="${anchor}" font-size="${size}">${lines.map((line,i)=>`<tspan x="${x}" dy="${i?size*1.3:0}">${esc(line)}</tspan>`).join('')}</text>`;
}
function box(x,y,w,h,value,esc,{tone='',icon=diagramIcon(value)}={}){
 const size=w<175?16:h>=48?20:18,plate=h>=48?34:26,gap=8;
 const iconSize=plate-7,plateY=y+(h-plate)/2,textX=x+plate+gap*2;
 return `<g class="aux-diagram-node ${tone}">
   <rect class="aux-diagram-node-rect" x="${x}" y="${y}" width="${w}" height="${h}" rx="6"/>
   <rect class="aux-diagram-icon-plate" x="${x+gap}" y="${plateY}" width="${plate}" height="${plate}" rx="4"/>
   <image class="aux-diagram-icon" href="aux-asset:${icon}.svg" x="${x+gap+3.5}" y="${plateY+3.5}" width="${iconSize}" height="${iconSize}" aria-hidden="true"/>
   ${label(textX,y+h/2+size*.34,value,esc,{size,anchor:'start',length:Math.max(4,Math.floor((x+w-textX-gap)/size))})}
 </g>`;
}
const wire=(path,arrow=false)=>`<path class="aux-diagram-wire" d="${path}"${arrow?' marker-end="url(#aux-home-diagram-arrow)"':''}/>`;
function architecture(config,esc){
 const columns=config.groups.length,gap=14,w=(1126-gap*(columns-1))/columns,start=122;
 const centers=config.groups.map((_,i)=>start+i*(w+gap)+w/2);
 const bands=[[16,74,'监控层'],[102,82,'通信层'],[196,78,'控制层'],[288,244,'设备层']];
 return `<g class="aux-diagram-bands">${bands.map(([y,h,name])=>`<rect x="14" y="${y}" width="1252" height="${h}" rx="8"/><path d="M108 ${y+12}V${y+h-12}"/>${label(61,y+35,name,esc,{size:19})}`).join('')}</g>
 ${wire('M640 78V96M410 96H870M410 96V118M870 96V118M410 168V188H870V168M640 188V209M640 259V280')}${wire(`M${centers[0]} 280H${centers.at(-1)}`)}${centers.map(x=>wire(`M${x} 280V304`)).join('')}
 ${box(442,28,396,50,'辅控业务系统 · 站级监控',esc,{tone:'is-main',icon:'grid'})}${box(300,118,220,50,'辅控主机',esc,{icon:'devices'})}${box(760,118,220,50,'网络交换机',esc)}${box(480,209,320,50,config.controller,esc,{tone:'is-main',icon:'gear'})}
 ${config.groups.map(([name,...items],i)=>{
   const x=start+i*(w+gap);
   return `<g class="aux-diagram-group"><rect x="${x}" y="304" width="${w}" height="214" rx="7"/>${label(x+16,332,name,esc,{anchor:'start'})}<path d="M${x+12} 342H${x+w-12}"/>${items.map((item,j)=>box(x+12,351+j*40,w-24,35,item,esc)).join('')}</g>`;
 }).join('')}`;
}
function schematic(config,esc){
 const lanes=config.branches.map(([name,...items],i)=>{
   const y=54+i*110,w=(644-12*(items.length-1))/items.length;
   return `${wire(`M540 ${y+55}H572`,true)}<g class="aux-diagram-group"><rect x="572" y="${y}" width="680" height="94" rx="8"/>${label(590,y+28,name,esc,{anchor:'start'})}${items.map((item,j)=>box(590+j*(w+12),y+37,w,43,item,esc)).join('')}</g>`;
 }).join('');
 return `<defs><marker id="aux-home-diagram-arrow" viewBox="0 0 10 10" refX="9" refY="5" markerWidth="6" markerHeight="6" orient="auto"><path d="M0 0L10 5L0 10z"/></marker></defs>
 <g class="aux-diagram-columns">${label(24,33,'参考供电',esc,{anchor:'start'})}${label(258,33,'控制器',esc,{anchor:'start'})}${label(572,33,'回路与通道',esc,{anchor:'start'})}</g>
 ${config.supply.map((value,i)=>box(24,138+i*122,190,56,value,esc,{tone:'is-power'})).join('')}
 <g class="aux-diagram-power">${wire('M214 166H235V288H214M235 226H258')}</g>${box(258,185,238,82,config.controller,esc,{tone:'is-main',icon:'gear'})}
 ${wire('M496 226H540M540 109V451')}${lanes}
 ${wire('M540 451H572',true)}<g class="aux-diagram-group"><rect x="572" y="384" width="680" height="94" rx="8"/>${label(590,412,'上送与联动',esc,{anchor:'start'})}${box(590,423,294,42,'数据上送 · 辅控主机',esc)}${box(896,423,338,42,config.linkage,esc)}</g>`;
}

function diagramDeviceTotals(devices,snapshot){
 const {total,current,unknown,alarmsKnown}=overviewInventory(devices,snapshot);
 const canReadStatus=devices.some(device=>['normal','warning','danger'].includes(device.status));
 return {
   total,
   current:snapshot.preview?null:current,
   unknown:snapshot.preview?null:unknown,
   abnormal:!snapshot.preview&&!snapshot.summaryMode&&(canReadStatus||!total)
     ?devices.filter(device=>['warning','danger'].includes(device.status)).length:null,
   alarms:alarmsKnown?devices.filter(device=>device.activeAlarm).length:null,
 };
}

function diagramDeviceGroups(devices){
 const groups=new Map();
 for(const device of devices){
   const cardType=device.card?.type,visual=cardType?.visual;
   const type=device.specialized?.profileId?{id:device.specialized.profileId,name:device.specialized.label}
     :cardType?.id&&cardType.id!=='generic'?cardType
     :visual?.id&&visual.id!=='generic'?{id:visual.id,name:visual.label}:{id:'generic',name:'通用设备'};
   if(!groups.has(type.id))groups.set(type.id,{id:type.id,name:type.name,devices:[]});
   groups.get(type.id).devices.push(device);
 }
 return [...groups.values()].sort((a,b)=>b.devices.length-a.devices.length||a.name.localeCompare(b.name,'zh-CN'));
}

const metrics=[
 ['total','配置设备'],['current','数据可用'],['unknown','数据未知'],
 ['abnormal','已确认异常','按当前可确认的设备状态计数，可能与活动告警设备重叠'],
 ['alarms','活动告警设备'],
];

function renderDiagramStatistics(devices,snapshot,deferred){
 if(deferred)return '<p class="aux-home-diagram-state">该子模块尚未接入</p>';
 const totals=diagramDeviceTotals(devices,snapshot);
 const notes=[
   snapshot.preview?'草稿预览 · 运行统计待发布':snapshot.summaryMode?'数据可用性来自定期摘要，设备运行状态可在设备详情中查看':'',
   !snapshot.preview&&totals.alarms===null?'告警数据待同步':'',
 ].filter(Boolean);
 return `<dl class="aux-home-diagram-metrics" aria-label="当前站点设备统计">${metrics.map(([key,label,help])=>`<div data-stat="${key}"${help?` title="${help}"`:''}><dt>${label}</dt><dd${totals[key]>0?' data-positive':''}>${totals[key]??'—'}</dd></div>`).join('')}</dl>
 ${notes.length?`<p class="aux-home-diagram-state">${notes.join(' · ')}</p>`:''}`;
}

function renderDiagramDeviceGroups(devices,snapshot,deferred,esc){
 if(deferred)return '';
 if(!devices.length)return '<p class="aux-home-diagram-state">当前站点尚未为该子模块配置设备</p>';
 const rows=diagramDeviceGroups(devices).map(group=>{
   const totals=diagramDeviceTotals(group.devices,snapshot);
   return `<tr data-dom-key="diagram-equipment:${esc(group.id)}"><th scope="row"><span class="aux-diagram-type"><img class="aux-diagram-icon" src="aux-asset:${diagramIcon(group.name)}.svg" alt=""><span>${esc(group.name)}</span></span></th>${metrics.map(([key])=>`<td data-stat="${key}"${totals[key]>0?' data-positive':''}>${totals[key]??'—'}</td>`).join('')}</tr>`;
 });
 return `<div class="aux-home-diagram-table"><table><caption>设备分类统计</caption><thead><tr><th scope="col">设备类型</th>${metrics.map(([,label,help])=>`<th scope="col"${help?` title="${help}"`:''}>${label}</th>`).join('')}</tr></thead><tbody>${rows.join('')}</tbody></table></div>`;
}

export function renderHomeDiagram(reference,{systemLabel,stationLabel='',devices=[],snapshot={},deferred=false,esc}){
 if(!validHomeDiagram(reference))return '';
 const kind=homeDiagramKinds.find(kind=>kind.id===reference.kind),title=`${systemLabel} · ${kind.label}`;
 const config=definitions[reference.systemId],isArchitecture=kind.id==='architecture';
 const figure=isArchitecture?architecture(config,esc):schematic(config,esc);
 return `<section class="panel aux-home-diagram" aria-labelledby="aux-home-diagram-title" data-dom-key="home-diagram:${reference.systemId}:${kind.id}" data-home-diagram-kind="${kind.id}" data-home-diagram-system="${reference.systemId}">
 <div class="aux-home-panel-heading"><h2 id="aux-home-diagram-title">${esc(title)}</h2>${stationLabel?`<span class="aux-home-diagram-station" title="${esc(stationLabel)}">${esc(stationLabel)}</span>`:''}</div>
 <div class="aux-home-diagram-body">
   ${renderDiagramStatistics(devices,snapshot,deferred)}
   <figure class="aux-home-diagram-figure">
     <figcaption><span class="aux-home-diagram-badge">${isArchitecture?'参考架构':'参考回路'}</span><span>${isArchitecture?'现场部署以站点资料为准':'接线与端子以站点设计资料为准'}</span></figcaption>
     <div class="aux-home-diagram-canvas"><svg class="aux-home-diagram-svg" viewBox="0 0 1280 ${isArchitecture?548:492}" role="img" aria-label="${esc(title)} · 参考示意"><title>${esc(title)} · 参考示意</title>${figure}</svg></div>
   </figure>
   ${renderDiagramDeviceGroups(devices,snapshot,deferred,esc)}
 </div></section>`;
}
