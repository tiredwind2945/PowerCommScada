// Shared decorative status illustrations: formal values and independent review samples.
// Motion never generates readings, changes feedback, or executes controls.
export const motionDescriptions={
 air:'运行反馈有效时显示送风线；停止时送风线静止。不推断制冷／制热模式。',
 fan:'运行反馈有效时叶片匀速转动；停止时静止。转速仅为示意。',
 sensor:'温湿度图标配轻微扫描线；读数不随动画变化。',
 water:'正常时探测指示轻微呼吸，水浸报警时出现扩散水纹。',
 smoke:'正常时探测指示轻微呼吸，烟雾报警时显示上升烟迹。',
 manual:'正常时状态指示轻微呼吸，触发时报警环扩散；不模拟自动按下按钮。',
 door:'门扇按反馈保持开启或关闭，触点指示轻微呼吸，不循环开关门。',
 infrared:'明确已布防时显示探测扫描；撤防时静止，入侵报警时扩散提示。',
 light:'开启反馈有效时灯光柔和明暗变化；关闭时静止、熄灭。',
 pump:'运行反馈有效时显示输水流动；停止时流动停止。不表示实际流量。',
 levelMm:'水面位置仅按毫米量程及当前毫米液位绘制，不换算或补造水位。',
 level:'水面位置按已配置量程和当前液位确定，只做横向波纹，不改变水位。',
 sf6:'气体粒子轻微浮动表示监测示意，不表示浓度变化或实际气流。',
 gasP20:'P20静态图示；按确认后的单位显示原值，不换算为质量密度。',
 gasDensity:'密度监测静态图示，不表示压力、密度趋势或设备动作。',
 pd:'信号扫描沿固定波形移动，不表示实时波形、频谱或放电频率。',
 oil:'温度图标旁显示轻微热流，不改变油温读数，不表示正在升温。',
 ups:'电源图标配监测指示脉冲，不推断市电／电池路径、充电状态或电量。',
 generic:'通用图标配数据扫描线；不推断设备启停或报警含义。'
};
export function motionFor(type,sample){
 if(sample.unknown)return 'unknown';
 if(type.id==='generic'&&type.visual)return 'static';
 const v=sample.values;
 if(v.fault===true||v.tamper===true||v.communicationFault===true)return 'fault';
 if(['gasDensity','gasP20'].includes(type.id))return 'static';
 if(v.alarm===true||v.timeout===true)return 'alert';
 if(['air','fan','pump'].includes(type.id))return v.running===true?'active':'idle';
 if(type.id==='light')return v.state===true?'active':'idle';
 if(type.id==='infrared')return v.armed===true?'active':'idle';
 return 'active';
}
export function renderDeviceVisual(type,sample,asset=name=>new URL('../assets/'+name,import.meta.url).href){
 const visual=type.id==='generic'?type.visual:null,visualId=visual?.id||type.id;
 const image=name=>`<img class="motif-icon" src="${asset(name+'.svg')}" alt="">`;
 const led='<i class="status-led motion-part"></i>';
 const streams=css=>`<span class="${css}"><i class="motion-part"></i><i class="motion-part"></i><i class="motion-part"></i></span>`;
 let content='';
 switch(visualId){
  case'air':content=`<span class="air-unit"><i></i><i></i><i></i></span>${streams('air-streams')}`;break;
  case'fan':content=`<img class="motif-icon fan-rotor motion-part" src="${asset('fan.svg')}" alt="">`;break;
  case'sensor':content=`${image('environment')}<i class="scan-line motion-part"></i>`;break;
  case'water':content=`${image('drop')}${led}<i class="water-ripple motion-part"></i>`;break;
  case'smoke':content=`${image('fire')}${led}${streams('smoke-trails')}`;break;
  case'manual':content=`<span class="manual-plate"><i class="manual-button"></i></span>${led}<i class="alarm-ring motion-part"></i>`;break;
  case'door':content=`<span class="door-frame"><i class="door-leaf"></i></span><i class="door-contact motion-part"></i>`;break;
  case'infrared':content=`${image('security')}<i class="radar-ring motion-part"></i><i class="alarm-ring motion-part"></i>`;break;
  case'light':content=`<i class="light-halo motion-part"></i>${image('lighting')}`;break;
  case'pump':content=`${image('drop')}${streams('pump-pipe')}`;break;
  case'levelMm':case'level':{
   const raw=sample.values.level,value=typeof raw==='string'?Number(raw):raw,range=type.range;
   const fill=!sample.unknown&&Number.isFinite(value)&&range&&range[1]>range[0]?Math.max(0,Math.min(100,(value-range[0])/(range[1]-range[0])*100)):0;
   content=range?`<span class="level-tank"><span class="level-fill" style="height:${fill}%"><i class="level-wave motion-part"></i></span></span>`:`${image('drop')}${led}`;break;
  }
  case'sf6':content=`<span class="gas-label">SF₆</span>${streams('gas-particles')}`;break;
  case'gasP20':case'gasDensity':content=image('chart');break;
  case'pd':content=`${image('chart')}<i class="signal-trace motion-part"></i>`;break;
  case'oil':content=`${image('environment')}${streams('heat-streams')}`;break;
  case'ups':content=`${image('power')}${led}<i class="power-pulse motion-part"></i>`;break;
  case'sounder':content=image('alarm');break;
  case'heat':content=image('environment');break;
  case'gas':content='<span class="gas-label">GAS</span>';break;
  case'firePanel':content='<span class="fire-panel"><i></i><i></i><i></i><i></i></span>';break;
  case'fence':content='<span class="fence-rails"><i></i><i></i><i></i><i></i></span>';break;
  case'weather':content='<svg class="weather-symbol" viewBox="0 0 48 48" fill="none" stroke="currentColor" stroke-width="2" aria-hidden="true"><circle cx="32" cy="15" r="6"/><path d="M32 4V1m0 28v-3M21 15h-3m28 0h-3M24 7l-2-2m20 20-2-2M40 7l2-2M11 36h24a7 7 0 0 0-1-14 11 11 0 0 0-20-1 8 8 0 0 0-3 15Z"/></svg>';break;
  default:content=`${image(visual?.icon||'devices')}${visual?'':'<i class="scan-line motion-part"></i>'}`;
 }
 return `<span class="device-motif motif-${visualId}" data-visual="${visualId}" data-motion="${motionFor(type,sample)}" data-position="${sample.unknown||visual?'unknown':sample.values.open===true?'open':'closed'}" aria-hidden="true">${content}</span>`;
}
