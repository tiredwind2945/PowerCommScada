// Read-only reference diagrams adapted from powercommassets auxiliary-control-center/src/diagrams.jsx.
// They never describe live wiring, infer equipment bindings, or expose control actions.
export const homeDiagramKinds=Object.freeze([{id:'architecture',label:'架构图'},{id:'schematic',label:'原理图'}].map(Object.freeze));
const definitions={
 security:{controller:'门禁控制器',supply:['AC 220V','DC 12V'],groups:[['周界探测','电子围栏','红外对射探测器','双鉴探测器'],['出入口控制','门禁点','读卡器 / 电锁'],['联动对象','视频复核','声光告警']],branches:[['RS-485 总线','电子围栏主机','红外对射','双鉴探测器'],['干接点输入','周界报警输出','门磁 / 出门按钮'],['TCP / IP','门禁点','视频复核请求']],linkage:'视频复核 · 声光告警'},
 environment:{controller:'环境监控单元',supply:['AC 220V','DC 24V'],groups:[['环境感知','微气象传感器','温湿度传感器','SF₆ 监测传感器'],['环境调节','空调','除湿机','风机'],['联动对象','消防通风联动','水浸告警']],branches:[['RS-485 总线','微气象传感器','温湿度传感器','SF₆ 监测'],['继电器输出','空调','除湿机','排风机'],['4–20 mA / 开关量','越限告警','风机状态反馈']],linkage:'消防通风 · 水浸告警'},
 lighting:{controller:'灯光控制模块',supply:['AC 220V','DC 24V'],groups:[['照明回路','公共照明','继保室照明','配电室照明','巡视通道照明'],['控制方式','就地按钮','时控策略','远程控制'],['联动对象','入侵联亮','火警强亮']],branches:[['照明供电回路','公共照明','继保室','配电室','巡视通道'],['状态反馈 / 干接点','回路反馈','时控触发'],['以太网','远程控制接口']],linkage:'入侵联亮 · 火警强亮'},
 equipment:{controller:'设备采集 / 控制单元',supply:['AC 380V / AC 220V','DC 24V'],groups:[['给排水监测','水位传感器','水浸传感器','水表 / 阀门'],['就地设备','排水泵','电动阀','就地控制柜'],['电源与其他设备','交直流电源','UPS','通用设备']],branches:[['4–20 mA / 开关量','水位 / 流量','水浸','电源状态'],['状态反馈','泵运行反馈','阀位反馈','设备故障'],['控制输出','排水泵','电动阀','就地控制接口']],linkage:'液位联启 · 水浸告警'},
 fire:{controller:'消防报警控制器',supply:['AC 220V 主 / 备','DC 24V'],groups:[['火灾探测','烟感探测器','温感探测器','空气采样机','手动告警器'],['灭火设施','水喷雾系统','细水雾系统','气体灭火系统','消火栓系统'],['防排烟与疏散','防火阀','排烟阀','防火卷帘门','声光警报器'],['辅助监测','水浸传感器']],branches:[['探测总线','烟感探测器','温感探测器','空气采样机','手动告警器'],['灭火控制输出','气体灭火','细水雾','预作用','水喷雾'],['联动总线','排烟阀','防火阀','卷帘门','声光警报器']],linkage:'应急照明 · 通风联动'},
 emergency:{controller:'应急照明控制器',supply:['AC 220V','蓄电池组'],groups:[['应急回路','主控楼疏散照明','继保室疏散照明','配电室疏散照明','通道疏散照明'],['电源','主电 / 备电切换','蓄电池组','回路巡检'],['联动对象','火警强启','平时照明']],branches:[['应急照明回路','主控楼','继保室','配电室','疏散通道'],['状态反馈','主电 / 备电状态','回路状态','蓄电池状态'],['消防联动接口','火警强启','复位接口']],linkage:'火警强启 · 照明切换'},
 monitoring:{controller:'在线监测采集单元',supply:['AC 220V','DC 24V'],groups:[['主变监测','油中溶解气体监测','铁芯接地电流监测'],['GIS 与容性设备','局部放电监测','容性设备监测','避雷器监测'],['联动对象','数据上送','异常复核']],branches:[['监测通道','油色谱','铁芯接地电流'],['监测通道','局部放电','容性设备','避雷器'],['通信接口','IEC 61850','数据汇集']],linkage:'监测上送 · 异常复核'},
 inspection:{controller:'巡视主机',supply:['AC 220V','DC 48V'],groups:[['视频前端','全景 / 高清枪机','球机 / 云台','红外热成像','防爆半球机'],['机器人与声纹','巡检机器人','声纹监测装置'],['网络','组网交换机'],['联动对象','告警视频复核','火警画面确认']],branches:[['视频流 RTSP','全景 / 枪机','球机 / 云台','热成像','防爆半球'],['机器人专网','巡检机器人','充电桩'],['声纹 / 网络','声纹监测装置','组网交换机']],linkage:'告警视频复核 · 火警画面确认'},
};
export const validHomeDiagram=reference=>!!reference&&Object.hasOwn(definitions,reference.systemId)&&homeDiagramKinds.some(kind=>kind.id===reference.kind);
const wrap=(value,length)=>{const chars=Array.from(value),lines=[];for(let i=0;i<chars.length;i+=length)lines.push(chars.slice(i,i+length).join(''));return lines;};
function label(x,y,value,esc,{size=17,anchor='middle',length=16}={}){
 const lines=wrap(value,length),start=y-(lines.length-1)*size*.65;
 return `<text x="${x}" y="${start}" text-anchor="${anchor}" font-size="${size}">${lines.map((line,i)=>`<tspan x="${x}" dy="${i?size*1.3:0}">${esc(line)}</tspan>`).join('')}</text>`;
}
function box(x,y,w,h,value,esc,cls=''){
 return `<g class="aux-diagram-node ${cls}"><rect x="${x}" y="${y}" width="${w}" height="${h}" rx="5"/>${label(x+w/2,y+h/2+6,value,esc,{length:Math.max(8,Math.floor(w/17))})}</g>`;
}
const wire=path=>`<path class="aux-diagram-wire" d="${path}"/>`;
function architecture(config,esc){
 const columns=config.groups.length,gap=16,w=(1140-gap*(columns-1))/columns,start=110;
 const centers=config.groups.map((_,i)=>start+i*(w+gap)+w/2);
 return `<g class="aux-diagram-bands">${[[18,80,'监控层'],[114,104,'通信层'],[234,92,'控制层'],[350,286,'设备层']].map(([y,h,name])=>`<rect x="14" y="${y}" width="1252" height="${h}" rx="5"/>${label(32,y+28,name,esc,{size:16,anchor:'start'})}`).join('')}</g>
 ${wire('M640 90V114M410 114H870M410 114V138M870 114V138M410 198V224H870V198M640 224V252M640 308V340')}${wire(`M${centers[0]} 340H${centers.at(-1)}`)}${centers.map(x=>wire(`M${x} 340V372`)).join('')}
 ${box(450,38,380,52,'辅控业务系统 · 站级监控',esc)}${box(300,138,220,60,'辅控主机',esc)}${box(760,138,220,60,'网络交换机',esc)}${box(490,252,300,56,config.controller,esc)}
 ${config.groups.map(([name,...items],i)=>{const x=start+i*(w+gap);return `<g class="aux-diagram-group"><rect x="${x}" y="372" width="${w}" height="246" rx="5"/>${label(x+w/2,399,name,esc,{size:17})}${items.map((item,j)=>box(x+10,416+j*48,w-20,40,item,esc)).join('')}</g>`;}).join('')}`;
}
function schematic(config,esc){
 return `<defs><marker id="aux-home-diagram-arrow" viewBox="0 0 10 10" refX="9" refY="5" markerWidth="6" markerHeight="6" orient="auto"><path d="M0 0L10 5L0 10z"/></marker></defs>
 <g class="aux-diagram-columns">${label(24,72,'供电',esc,{anchor:'start'})}${label(282,72,'控制器',esc,{anchor:'start'})}${label(584,72,'回路与通道',esc,{anchor:'start'})}</g>
 ${config.supply.map((value,i)=>box(24,104+i*76,190,56,value,esc,'is-power')).join('')}
 <g class="aux-diagram-power">${wire('M214 132H244V194H274M214 208H244')}</g>${box(274,150,236,88,config.controller,esc)}
 ${wire('M510 194H560V594')}${config.branches.map(([name,...items],i)=>{const y=268+i*102,w=(650-12*(items.length-1))/items.length;return `${label(584,y-14,name,esc,{size:16,anchor:'start'})}${wire(`M560 ${y+28}H584`)}${items.map((item,j)=>box(584+j*(w+12),y,w,56,item,esc)).join('')}`;}).join('')}
 ${wire('M560 594H584')}${box(584,566,290,58,'数据上送 · 辅控主机',esc)}${box(894,566,340,58,config.linkage,esc)}`;
}
export function renderHomeDiagram(reference,{systemLabel,esc}){
 if(!validHomeDiagram(reference))return '';
 const kind=homeDiagramKinds.find(kind=>kind.id===reference.kind),title=`${systemLabel} · ${kind.label}`;
 return `<section class="panel aux-home-diagram" aria-labelledby="aux-home-diagram-title" data-home-diagram-kind="${kind.id}" data-home-diagram-system="${reference.systemId}"><div class="aux-home-panel-heading"><h2 id="aux-home-diagram-title">${esc(title)}</h2><span class="aux-home-diagram-badge" title="参考示意，未读取工程实际网络或二次接线；端子、电缆及控制关系以站点设计资料为准。">参考示意</span></div><div class="aux-home-diagram-canvas"><svg class="aux-home-diagram-svg" viewBox="0 0 1280 650" preserveAspectRatio="xMidYMid meet" role="img" aria-label="${esc(title)} · 参考示意"><title>${esc(title)} · 参考示意</title>${kind.id==='architecture'?architecture(definitions[reference.systemId],esc):schematic(definitions[reference.systemId],esc)}</svg></div></section>`;
}
