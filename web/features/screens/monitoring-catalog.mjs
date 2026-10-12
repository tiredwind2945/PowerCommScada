// Original SVG symbols inspired by EV8000 categories; only bounded display configuration.
const defs = [
  ['arrowLine','方向箭头','flow',220,36,{text:''},'value'],
  ['flowLine','动态流向线','flow',260,44,{flow:{mode:'value',animated:true}},'value'],
  ['tagMaintenance','检修牌','tags',140,60,{text:'检修',fill:'#fff7ed'},'state'],
  ['tagGrounded','接地牌','tags',140,60,{text:'已接地',fill:'#ecfdf5'},'state'],
  ['tagBlocked','闭锁牌','tags',140,60,{text:'闭锁',fill:'#fef2f2'},'state'],
  ['tagLocal','就地牌','tags',140,60,{text:'就地',fill:'#eff6ff'},'state'],
  ['tagRemote','远方牌','tags',140,60,{text:'远方',fill:'#eff6ff'},'state'],
  ['tagWarning','注意牌','tags',140,60,{text:'注意',fill:'#fffbeb'},'state'],
  ['thermometer','温度计','meters',100,220,{text:'— °C',range:{minimum:-20,maximum:120},zones:{warning:80,danger:100}},'value'],
  ['liquidLevel','液位显示','meters',150,190,{text:'— %',range:{minimum:0,maximum:100},zones:{warning:70,danger:90}},'value'],
  ['dialGauge','指针仪表','meters',190,170,{text:'—',range:{minimum:0,maximum:100},zones:{warning:70,danger:90}},'value'],
  ['comparisonColumn','对比柱','meters',90,180,{text:'—',range:{minimum:0,maximum:100}},'value'],
  ['feederLine','线路与馈线段','network',80,160,{text:'馈线'},'state'],
  ['tieLine','T 型联络线','network',180,100,{text:'联络线'},'state'],
  ['stationNode','厂站节点','network',160,90,{text:'厂站',fill:'#f8fafc'},'state'],
  ['deviceNode','装置节点','network',140,90,{text:'装置',fill:'#f8fafc'},'state'],
  ['bayNode','间隔节点','network',180,100,{text:'间隔',fill:'#f8fafc'},'state'],
  ['polygon','多边形','geometry',160,90,{points:[{x:10,y:45},{x:45,y:0},{x:145,y:15},{x:160,y:65},{x:85,y:90}],fill:'#f1f5f9'},'state'],
  ['arc','圆弧','geometry',160,100,{arc:{startAngle:0,spanAngle:180}},'state'],
  ['roundRectangle','圆角矩形','geometry',180,100,{cornerRadius:12,fill:'#f1f5f9'},'state'],
];
const freeze = value => {if(value&&typeof value==='object'){Object.values(value).forEach(freeze);Object.freeze(value);}return value;};
export const monitoringSymbols = freeze(defs.map(([kind,label,category,width,height,defaults,bindingProperty])=>({kind,label,category,width,height,defaults,bindingProperty,genericState:true,version:1,origin:'original-svg'})));
export const monitoringSymbolMap = new Map(monitoringSymbols.map(symbol=>[symbol.kind,symbol]));
export const monitoringGroups = freeze([{id:'flow',label:'流向与连接'},{id:'tags',label:'运行标识'},{id:'meters',label:'监测仪表'},{id:'network',label:'电网节点'},{id:'geometry',label:'绘图基础'}]);
export const monitoringRangeKinds = Object.freeze(['thermometer','liquidLevel','dialGauge','comparisonColumn']);
export const monitoringZoneKinds = Object.freeze(['thermometer','liquidLevel','dialGauge']);
