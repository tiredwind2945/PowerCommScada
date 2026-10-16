// Fixtures are loaded only by the standalone review page.
const SITES={north:{name:'北山 110kV 变电站',code:'BS-110',modules:['fire','security','monitoring','environment','lighting','water']},south:{name:'南溪 35kV 变电站',code:'NX-035',modules:['environment','water']}};
const DEVICES=[
{id:'t1',module:'environment',name:'控制室温湿度',room:'控制室',floor:1,type:'sensor',icon:'environment',x:21,y:24,status:'normal',temperature:25.6,humidity:54.2},
{id:'t2',module:'environment',name:'蓄电池室温湿度',room:'蓄电池室',floor:1,type:'sensor',icon:'environment',x:23,y:68,status:'warning',temperature:34.2,humidity:62.1},
{id:'t3',module:'environment',name:'继保室温湿度',room:'继保室',floor:1,type:'sensor',icon:'environment',x:49,y:24,status:'normal',temperature:26.1,humidity:48.5},
{id:'t4',module:'environment',name:'通信室温湿度',room:'通信室',floor:1,type:'sensor',icon:'environment',x:79,y:24,status:'offline',temperature:27.2,humidity:44.8},
{id:'ac1',module:'environment',name:'控制室 1# 空调',room:'控制室',floor:1,type:'air',icon:'fan',x:13,y:31,status:'normal',value:'运行',secondary:'制冷 / 24℃'},
{id:'ac2',module:'environment',name:'继保室 1# 空调',room:'继保室',floor:1,type:'air',icon:'fan',x:42,y:31,status:'normal',value:'待机',secondary:'自动模式'},
{id:'fan1',module:'environment',name:'蓄电池室排风机',room:'蓄电池室',floor:1,type:'fan',icon:'fan',x:15,y:76,status:'normal',value:'运行',secondary:'故障信号：无'},
{id:'w1',module:'environment',name:'消防泵房水浸',room:'消防泵房',floor:1,type:'water',icon:'drop',x:49,y:69,status:'normal',value:'未检出',secondary:'水浸信号'},
{id:'w2',module:'environment',name:'蓄电池室水浸',room:'蓄电池室',floor:1,type:'water',icon:'drop',x:29,y:76,status:'normal',value:'未检出',secondary:'水浸信号'},
{id:'f1',module:'fire',name:'控制室烟感 S01',room:'控制室',floor:1,type:'smoke',icon:'fire',x:20,y:27,status:'normal',value:'正常'},
{id:'f2',module:'fire',name:'继保室烟感 S02',room:'继保室',floor:1,type:'smoke',icon:'fire',x:49,y:27,status:'normal',value:'正常'},
{id:'f3',module:'fire',name:'蓄电池室烟感 S03',room:'蓄电池室',floor:1,type:'smoke',icon:'fire',x:14,y:67,status:'danger',value:'烟雾告警'},
{id:'f4',module:'fire',name:'通信室烟感 S04',room:'通信室',floor:1,type:'smoke',icon:'fire',x:79,y:27,status:'warning',value:'设备故障'},
{id:'f5',module:'fire',name:'门厅手报 M01',room:'门厅',floor:1,type:'manual',icon:'fire',x:78,y:69,status:'normal',value:'未触发'},
{id:'f6',module:'fire',name:'值班室烟感 S05',room:'值班室',floor:2,type:'smoke',icon:'fire',x:21,y:27,status:'normal',value:'正常'},
{id:'f7',module:'fire',name:'会议室烟感 S06',room:'会议室',floor:2,type:'smoke',icon:'fire',x:78,y:27,status:'normal',value:'正常'},
{id:'f8',module:'fire',name:'设备间烟感 S07',room:'设备间',floor:2,type:'smoke',icon:'fire',x:29,y:69,status:'offline',value:'正常'},
{id:'s1',module:'security',name:'门厅入口门磁',room:'门厅',floor:1,type:'door',icon:'door',x:80,y:70,status:'warning',value:'开启超时'},
{id:'s2',module:'security',name:'继保室门磁',room:'继保室',floor:1,type:'door',icon:'door',x:49,y:35,status:'normal',value:'关闭'},
{id:'s3',module:'security',name:'通信室门磁',room:'通信室',floor:1,type:'door',icon:'door',x:78,y:35,status:'normal',value:'关闭'},
{id:'s4',module:'security',name:'走廊红外探测器',room:'走廊',floor:1,type:'infrared',icon:'security',x:51,y:50,status:'normal',value:'未触发'},
{id:'s5',module:'security',name:'蓄电池室红外',room:'蓄电池室',floor:1,type:'infrared',icon:'security',x:21,y:70,status:'normal',value:'未触发'},
{id:'s6',module:'security',name:'设备间门磁',room:'设备间',floor:2,type:'door',icon:'door',x:29,y:76,status:'normal',value:'关闭'},
{id:'ups1',module:'monitoring',name:'通信 UPS 01',room:'通信室',floor:1,type:'ups',icon:'power',x:73,y:30,status:'normal',value:'在线双变换'},
{id:'sf6',module:'monitoring',name:'GIS 室 SF6 监测',room:'继保室',floor:1,type:'quantity',icon:'chart',x:57,y:28,status:'normal',value:'320',unit:'ppm',secondary:'SF6 浓度 · 上限 1000 ppm'},
{id:'pd1',module:'monitoring',name:'1# 主变局放监测',room:'控制室',floor:1,type:'quantity',icon:'chart',x:29,y:23,status:'normal',value:'12.6',unit:'pC',secondary:'局部放电量 · 上限 50 pC'},
{id:'oil1',module:'monitoring',name:'1# 主变油温',room:'控制室',floor:1,type:'quantity',icon:'environment',x:32,y:31,status:'normal',value:'46.8',unit:'℃',secondary:'顶层油温 · 上限 85℃'},
{id:'l1',module:'lighting',name:'控制室照明回路',room:'控制室',floor:1,type:'light',icon:'lighting',x:24,y:34,status:'normal',value:'开启',secondary:'自动模式 · 6 盏灯'},
{id:'l2',module:'lighting',name:'走廊照明回路',room:'走廊',floor:1,type:'light',icon:'lighting',x:61,y:50,status:'normal',value:'开启',secondary:'自动模式 · 8 盏灯'},
{id:'l3',module:'lighting',name:'门厅照明回路',room:'门厅',floor:1,type:'light',icon:'lighting',x:87,y:67,status:'normal',value:'关闭',secondary:'自动模式 · 4 盏灯'},
{id:'p1',module:'water',name:'集水井 1# 排水泵',room:'消防泵房',floor:1,type:'pump',icon:'drop',x:52,y:75,status:'normal',value:'待机',secondary:'自动模式 · 无故障'},
{id:'p2',module:'water',name:'集水井 2# 排水泵',room:'消防泵房',floor:1,type:'pump',icon:'drop',x:57,y:75,status:'normal',value:'运行',secondary:'自动模式 · 无故障'},
{id:'level1',module:'water',name:'集水井水位',room:'消防泵房',floor:1,type:'quantity',icon:'drop',x:55,y:65,status:'normal',value:'0.42',unit:'m',secondary:'液位 · 高水位阈值 1.20 m'}
];
const ALARMS=[{id:'a1',device:'f3',title:'烟雾告警',severity:'danger',time:'09:41:32',state:'active',ack:false},{id:'a2',device:'t2',title:'温度超过上限',severity:'warning',time:'09:39:15',state:'active',ack:false},{id:'a3',device:'s1',title:'门磁开启超过 5 分钟',severity:'warning',time:'09:38:06',state:'active',ack:false},{id:'a4',device:'f4',title:'探测器故障',severity:'warning',time:'09:32:40',state:'active',ack:true},{id:'a5',device:'t4',title:'通信中断',severity:'neutral',time:'09:26:18',state:'active',ack:false},{id:'a6',device:'f8',title:'通信中断',severity:'neutral',time:'09:20:05',state:'active',ack:true},{id:'a7',device:'t1',title:'温度超过上限',severity:'warning',time:'08:51:22',state:'recovered',ack:true}];

export {SITES,DEVICES,ALARMS};
