// Standalone review data. Never imported by /ops, and never sent to a server.
// Inventory audited against tests/e2e/auxiliary-demo/catalog.mjs (33 / 98).
export const modules=[{id:'all',label:'全部类型'},{id:'environment',label:'环境监测'},{id:'fire',label:'消防系统'},{id:'security',label:'安防系统'},{id:'monitoring',label:'在线监测'},{id:'lighting',label:'照明控制'},{id:'water',label:'给排水'},{id:'general',label:'通用兜底'}];
const a=(id,name,value,unit,required=true)=>({id,name,value,unit,type:'analog',required,bound:true});
const b=(id,name,value,on,off,required=true)=>({id,name,value,on,off,unit:'',type:'singlePoint',required,bound:true});
const missing=(id,name,type,unit='')=>({id,name,type,unit,required:false,bound:false,value:null});
const fault=(required=false)=>b('fault','设备故障',false,'故障','无故障',required);
const auto=()=>b('auto','自动模式',true,'自动','手动',false);
export const types=[
 {id:'air',name:'空调',module:'environment',count:2,icon:'fan',device:'控制室 1# 空调',short:'控制室 1# 空调',location:'控制楼 1F · 控制室',main:'设定温度',secondary:'运行反馈、工作电流',required:'运行反馈、设定温度、故障',optional:'室温、模式、压缩机状态、温度控制',note:'24℃明确表示设定值，完整含义放在悬停说明；室温未绑定时不能当作已有读数。',gap:'现有工程没有空调室温和模式点，不能由房间名称自动关联温湿度传感器。',controls:'启停、设定温度：需另配控制目标，目前无对应目标。',stoppable:true,threshold:null,roles:[b('running','运行反馈',true,'运行中','已停止'),a('setpoint','设定温度',24,'℃'),a('current','工作电流',3.6,'A',false),fault(true),missing('roomTemperature','室温','analog','℃'),missing('mode','运行模式','enumeration')],alarm:'本机过热保护（扩展示例）',alarmNeedsBinding:true},
 {id:'fan',name:'风机',module:'environment',count:1,icon:'fan',device:'蓄电池室排风机',short:'蓄电池室风机',location:'控制楼 1F · 蓄电池室',main:'运行状态',secondary:'自动／手动',required:'运行反馈、故障',optional:'自动模式、电流、远方／就地',note:'停止可能是正常待机。自动和手动是模式，不参与故障判定。仅在运行反馈有效且无设备故障时转动叶片；停止、故障、离线或关键点未绑定时静止。动画仅表示运行反馈，不代表实际转速；可从顶栏暂停，并跟随系统减少动态效果设置。',gap:'现有运行、自动、故障点齐全；缺独立风机控制目标。',controls:'启停：绑定控制目标后才可用。',stoppable:true,roles:[b('running','运行反馈',true,'运行中','已停止'),auto(),fault(true)],alarm:'无独立预警点',alarmUnsupported:true},
 {id:'sensor',name:'温湿度传感器',module:'environment',count:4,icon:'environment',device:'控制室温湿度',short:'控制室温湿度',location:'控制楼 1F · 控制室',main:'温度＋湿度',secondary:'越限指标',required:'温度、湿度',optional:'设备故障、传感器电量',note:'温度和湿度并列；其中一项无效时独立显示未知，不用另一项的质量代替。',gap:'现有两项量测与故障点齐全。32℃、75%来自演示规则，正式工程需显式配置。',controls:'只读。',threshold:32,roles:[a('temperature','温度',25.6,'℃'),a('humidity','湿度',54.2,'%'),fault()],alarm:'温度超过 32℃'},
 {id:'water',name:'水浸传感器',module:'environment',count:2,icon:'drop',device:'消防泵房水浸',short:'泵房水浸',location:'控制楼 1F · 消防泵房',main:'未检出／水浸报警',secondary:'探测区域、故障',required:'水浸报警',optional:'设备故障、探测线断线',note:'检测到积水是报警，不能把 true 统一解释为运行。无模拟量时不显示水深。',gap:'当前只有报警与故障两个状态点，不具备积水深度量测。',controls:'只读；不提供本地消警或复位。',roles:[b('alarm','水浸报警',false,'水浸报警','未检出'),fault()],alarm:'检测到积水'},
 {id:'smoke',name:'烟雾探测器',module:'fire',count:7,icon:'fire',device:'控制室烟感 S01',short:'控制室烟感 S01',location:'控制楼 1F · 控制室',main:'未报警／烟雾报警',secondary:'设备故障',required:'烟雾报警',optional:'设备故障、污染、拆卸',note:'报警占据主视觉；通信异常时仍保留未恢复报警的标记，不能自动消警。',gap:'当前没有烟雾浓度点，也没有复位控制目标。温感／复合探测器作为后续同族变体。',controls:'只读；确认告警与设备复位分别处理。',roles:[b('alarm','烟雾报警',false,'烟雾报警','未报警'),fault()],alarm:'烟雾报警'},
 {id:'manual',name:'手动报警按钮',module:'fire',count:1,icon:'fire',device:'门厅手报 M01',short:'门厅手报 M01',location:'控制楼 1F · 门厅',main:'未触发／已触发',secondary:'设备故障',required:'手动报警',optional:'设备故障、复位反馈',note:'独立于烟感保留“人工触发”含义，避免看成烟雾传感器。',gap:'目前只有触发和故障反馈，不可在卡片上代替现场复位。',controls:'只读。',roles:[b('alarm','手动报警',false,'已触发','未触发'),fault()],alarm:'人工触发报警'},
 {id:'door',name:'门磁',module:'security',count:4,icon:'door',device:'门厅入口门磁',short:'门厅入口门磁',location:'控制楼 1F · 门厅',main:'开启／关闭',secondary:'开启超时、防拆',required:'门开启',optional:'开启超时、防拆报警',note:'门开启本身不必然异常；开启超时为预警，防拆为报警。门磁不等于门禁锁控。',gap:'现有开启、超时、防拆点齐全；没有门锁控制或独立设备故障点。',controls:'只读，不增加开锁按钮。',stoppable:true,roles:[b('open','门开启',false,'开启','关闭'),b('timeout','开启超时',false,'开启超时','未超时',false),b('tamper','防拆报警',false,'防拆报警','无防拆',false)],alarm:'开启超时'},
 {id:'infrared',name:'红外／入侵探测器',module:'security',count:2,icon:'security',device:'走廊红外探测器',short:'走廊红外',location:'控制楼 1F · 走廊',main:'未触发／入侵报警',secondary:'布防／撤防、故障',required:'入侵报警',optional:'布防反馈、设备故障',note:'撤防是工作状态，不等于正常或故障；不从“未报警”推断已布防。',gap:'已具备报警、布防、故障反馈；没有布撤防控制目标。',controls:'当前只读；布撤防需另配权限和控制目标。',roles:[b('alarm','入侵报警',false,'入侵报警','未触发'),b('armed','布防反馈',true,'已布防','已撤防',false),fault()],alarm:'入侵报警'},
 {id:'light',name:'照明回路／灯控',module:'lighting',count:3,icon:'lighting',device:'控制室照明回路',short:'控制室照明',location:'控制楼 1F · 控制室',main:'已开启／已关闭',secondary:'自动／手动、电流',required:'照明开关反馈',optional:'自动模式、回路电流、故障',note:'关灯可为正常状态。按回路建卡；没有逐灯点时不虚构灯具数量或逐灯控制。',gap:'开关、自动、电流、故障齐全；现有启闭目标仅用于模拟执行。',controls:'已具备模拟开灯／关灯目标，原型按钮仅切换本页。',stoppable:true,roles:[b('state','照明开关反馈',true,'已开启','已关闭'),auto(),a('current','回路电流',1.8,'A',false),fault()],alarm:'无独立预警点',alarmUnsupported:true},
 {id:'pump',name:'排水泵',module:'water',count:2,icon:'drop',device:'集水井 2# 排水泵',short:'集水井 2# 泵',location:'控制楼 1F · 消防泵房',main:'运行／停止',secondary:'自动模式、电流',required:'运行反馈、故障',optional:'自动模式、电流、液位关联',note:'未收到运行信号时显示“已停止”，只有明确待机／就绪点时才显示“待机”。液位来自明确关联。',gap:'运行、自动、电流、故障齐全；液位关联需在模板中显式绑定。',controls:'已有模拟启动／停止目标；不新增自动排水联动。',stoppable:true,roles:[b('running','运行反馈',true,'运行中','已停止'),auto(),a('current','水泵电流',4.2,'A',false),fault(true),missing('associatedLevel','关联液位','analog','m')],alarm:'无独立预警点',alarmUnsupported:true},
 {id:'level',name:'液位计',module:'water',count:1,icon:'drop',device:'集水井水位',short:'集水井水位',location:'控制楼 1F · 消防泵房',main:'液位数值',secondary:'高／低液位报警',required:'液位',optional:'高位、低位、量程、故障',note:'量程显式配置后才画比例条；高低位开关反馈与模拟量越限分别展示。',gap:'现有液位、高位、低位、故障点齐全；实际量程未配置，原型 0～2m 仅为示例。',controls:'只读。',threshold:1.2,range:[0,2],roles:[a('level','液位',.42,'m'),b('high','高水位报警',false,'高水位','未达高位',false),b('low','低水位报警',false,'低水位','未达低位',false),fault()],alarm:'超过 1.20m 高水位'},
 {id:'sf6',name:'SF₆／氧气监测',module:'monitoring',count:1,icon:'chart',device:'GIS 室 SF6 监测',short:'GIS 室 SF₆',location:'控制楼 1F · 继保室',main:'SF₆ 浓度',secondary:'氧气浓度、越限',required:'SF₆ 浓度',optional:'氧气浓度、设备故障',note:'SF₆ 与氧气单位和上下限各自独立，不共用一个阈值或颜色条件。',gap:'SF₆、氧气、故障点齐全；目前示例只具备 SF₆ 上限规则，不能声称氧气低限已接入。',controls:'只读；风机联动另行组态。',threshold:1000,roles:[a('concentration','SF₆ 浓度',320,'ppm'),a('oxygen','氧气浓度',20.9,'%',false),fault()],alarm:'SF₆ 超过 1000ppm'},
 {id:'pd',name:'局部放电监测',module:'monitoring',count:1,icon:'chart',device:'1# 主变局放监测',short:'1# 主变局放',location:'主变区 · 1# 主变',main:'放电量',secondary:'越限阈值',required:'局部放电量',optional:'设备故障、通道号、告警',note:'保留 pC 单位和测量语义；不同厂家量测不能不经配置直接比较。',gap:'现有放电量和故障点齐全，不包含频谱、PRPD 或复杂诊断画面。',controls:'只读。',threshold:50,roles:[a('discharge','局部放电量',12.6,'pC'),fault()],alarm:'放电量超过 50pC'},
 {id:'oil',name:'变压器油温监测',module:'monitoring',count:1,icon:'environment',device:'1# 主变油温',short:'1# 主变油温',location:'主变区 · 1# 主变',main:'顶层油温',secondary:'越限阈值',required:'顶层油温',optional:'绕组温度、设备故障',note:'明确为油温，不与环境温度混为一类；绕组温度缺失时不补造第二个温度。',gap:'现有顶层油温与故障点齐全，绕组温度暂未配置。',controls:'只读。',threshold:85,roles:[a('temperature','顶层油温',46.8,'℃'),fault(),missing('winding','绕组温度','analog','℃')],alarm:'油温超过 85℃'},
 {id:'ups',name:'UPS 电源',module:'monitoring',count:1,icon:'power',device:'通信 UPS 01',short:'通信 UPS 01',location:'控制楼 1F · 通信室',main:'输出电压、负载率',secondary:'输入电压、电池电压、旁路',required:'输出电压、负载率',optional:'输入、电池电压、模式、故障',note:'不能用输入电压推导市电／电池供电路径；未绑定工作模式就显示“模式未绑定”。',gap:'有输入／输出／电池电压、负载、旁路、故障；缺工作模式、电池电量和续航时间点。',controls:'只读，不展示旁路切换或电池测试控制。',roles:[a('inputVoltage','输入电压',220,'V',false),a('outputVoltage','输出电压',220,'V'),a('batteryVoltage','电池电压',216,'V',false),a('load','负载率',36,'%'),b('bypass','旁路状态',false,'旁路投入','旁路未投入',false),fault(),missing('mode','工作模式','enumeration'),missing('batteryPercent','电池电量','analog','%')],alarm:'负载率越限（待配置规则）',alarmNeedsBinding:true},
 {id:'generic',name:'通用量测／状态兜底',module:'general',count:0,icon:'devices',device:'未选模板的通用设备',short:'通用量测',location:'示例区域',main:'明确配置的主测点',secondary:'最多两个辅助角色',required:'主测点、类型、单位',optional:'辅助点、质量',note:'仅作为未知类别兜底；不对 bool、枚举和双点套用运行／报警含义。',gap:'非现有第34台设备，不计入33台盘点；正式接入时保留所有类型化原值。',controls:'只读，特殊设备不自动继承启停能力。',threshold:100,roles:[a('primary','主量测',58.4,'kPa'),missing('state','辅助状态','enumeration')],alarm:'主量测超过配置阈值'}
];
export const scenarioNames={normal:'正常运行',stopped:'正常停止／关闭',alarm:'报警／越限',fault:'故障／防拆',offline:'离线／待同步',unbound:'关键点未绑定'};
export function scenarioFor(type,scenario){
 const values=Object.fromEntries(type.roles.map(r=>[r.id,r.bound?r.value:null]));
 let tone='normal',status='数据有效',message='',unknown=false;
 if(scenario==='stopped'){
   if(type.stoppable){if('running'in values)values.running=false;if('state'in values)values.state=false;if('open'in values)values.open=true;if('current'in values)values.current=0;message=type.id==='door'?'普通开启，不等于报警':'正常停止，不等于故障';}else message='此类设备没有启停状态';
 }
 if(scenario==='alarm'){
   if(type.alarmUnsupported||type.alarmNeedsBinding){message=type.alarmNeedsBinding?'尚缺对应信号或规则，本页不伪造报警':'此类无独立预警点，故障请切换故障示例';}
   else if(type.id==='door'){values.open=true;values.timeout=true;tone='warning';status='开启超时';}
   else if('alarm'in values){values.alarm=true;tone='danger';status=type.alarm;}
   else{const key=({sensor:'temperature',level:'level',sf6:'concentration',pd:'discharge',oil:'temperature',generic:'primary'})[type.id];values[key]=type.threshold*1.12;if(type.id==='level')values.high=true;tone='warning';status=type.alarm;}
 }
 if(scenario==='fault'){
   if(type.id==='door'){values.tamper=true;tone='danger';status='防拆报警';}
   else if('fault'in values){values.fault=true;tone='danger';status='设备故障';}
   else message='未配置独立故障点，不推断故障';
 }
 if(scenario==='offline'||scenario==='unbound'){
   tone='unknown';unknown=true;status=scenario==='offline'?'离线 · 待同步':'关键点未绑定';message=scenario==='offline'?'主值不作为当前值显示；末次值保留在详情':'请绑定必选角色后显示主值';
 }
 return {values,tone,status,message,unknown,scenario};
}
export const reviewFindings=[
 {level:'优先处理',title:'以设备类型与点位角色替代按名称猜语义',body:'现有目录明确了业务模块，但未持久化专属设备模板和角色映射。正式接入需要明确模板标识、模板版本、角色→槽位→逻辑点引用，以及单点极性／枚举映射。名称修改不能改变卡片类型。'},
 {level:'优先处理',title:'区分运行、数据可用、告警三个维度',body:'停止、关灯、开门不自动构成异常；离线时不能继续断言运行或正常。卡片底色表示已知健康状态，运行和模式用简短只读文字，报警／故障用不同图标与文字补充。'},
 {level:'优先处理',title:'信息密度需要两个明确尺寸',body:'总览卡固定72px，只放主值和1～2个辅助信息；模块卡可展示完整关键量测。原型的“112px窄卡”用于复核现有侧栏宽度，详细定义始终在同一抽屉中。'},
 {level:'需要补齐',title:'空调与UPS存在明确数据缺口',body:'空调现有24℃是设定温度，不是室温，模式也未绑定；UPS没有工作模式、电池电量和续航点。保留未绑定提示，不能仅为了画面完整而补造数据。'},
 {level:'需要补齐',title:'不同设备共用机制，保留各自状态词典',body:'消防手报与烟感不合成“通用bool”；门磁开启不等于入侵；排水泵停止不等于待机就绪；照明按回路显示。量程、阈值、极性和控制能力都由工程明确配置。'},
 {level:'接入边界',title:'专属卡片共用现有业务服务',body:'模板只规定展示和角色约束，仍共用设备目录、逻辑点、实时质量、告警、历史与控制授权。正式改造按契约、MySQL 仓储、工程包与引用重写逐项落地，本原型未修改正式工程格式。'},
 {level:'范围控制',title:'先做15类，保留1类兜底',body:'温感／复合探测、除湿加热等可作为后续明确需求；本轮不扩展视频编解码、门禁锁控、消防复位、自动联动与任意厂商专用控制。UPS暂沿用当前在线监测模块，不新增第七业务模块。'}
];
