// Review-only projection. Unknown observations never contribute current readings.
const priority = {danger: 0, warning: 1, offline: 2, normal: 3};
const collator = new Intl.Collator('zh-CN', {numeric: true});
export function summarizeEnvironment(devices, statusOf = device => device.status) {
  const groups = new Map();
  const totals = {normal: 0, abnormal: 0, unknown: 0};
  for (const device of devices) {
    const status = statusOf(device);
    const known = ['normal', 'warning', 'danger'].includes(status);
    totals[!known ? 'unknown' : status === 'normal' ? 'normal' : 'abnormal']++;
    const key = `${device.floor}:${device.room}`;
    if (!groups.has(key)) groups.set(key, {key, room: device.room, floor: device.floor, devices: []});
    groups.get(key).devices.push({...device, summaryStatus: known ? status : 'offline'});
  }
  const regions = [...groups.values()].map(region => {
    const current = region.devices.filter(device => device.summaryStatus !== 'offline');
    const sensors = current.filter(device => device.type === 'sensor');
    const temperatures = sensors.map(device => device.temperature).filter(Number.isFinite);
    const humidities = sensors.map(device => device.humidity).filter(Number.isFinite);
    const water = region.devices.filter(device => device.type === 'water');
    const wet = water.some(device => device.summaryStatus !== 'offline' && device.value === '检出');
    const waterUnknown = water.some(device => device.summaryStatus === 'offline');
    const abnormal = current.filter(device => ['danger', 'warning'].includes(device.summaryStatus));
    const unknown = region.devices.filter(device => device.summaryStatus === 'offline');
    const rank = Math.min(...region.devices.map(device => priority[device.summaryStatus]));
    return {...region, rank, abnormal, unknown,
      status: Object.keys(priority).find(status => priority[status] === rank),
      maxTemperature: temperatures.length ? Math.max(...temperatures) : null,
      humidityRange: humidities.length ? [Math.min(...humidities), Math.max(...humidities)] : null,
      validSensors: sensors.length,
      totalSensors: region.devices.filter(device => device.type === 'sensor').length,
      waterLabel: wet ? '有水' : waterUnknown ? '未知' : water.length ? '未检出' : '未配置',
      wet,
    };
  }).sort((a, b) => a.rank - b.rank || b.abnormal.length - a.abnormal.length || b.unknown.length - a.unknown.length || a.floor - b.floor || collator.compare(a.room, b.room));
  return {total: devices.length, ...totals, regions};
}

const decimal = value => Number(value.toFixed(1)).toString();
export const temperatureText = region => region.maxTemperature === null ? '—' : decimal(region.maxTemperature);
export const humidityText = region => !region.humidityRange ? '—' : region.humidityRange[0] === region.humidityRange[1] ? `${decimal(region.humidityRange[0])}%` : `${Math.round(region.humidityRange[0])}–${Math.round(region.humidityRange[1])}%`;

export function renderEnvironmentSummary(model, filter, {esc, icon}) {
  const visible = model.regions.filter(region => filter === 'all' || (filter === 'abnormal' ? region.abnormal.length : region.unknown.length));
  const abnormalRegions = model.regions.filter(region => region.abnormal.length).length;
  const unknownRegions = model.regions.filter(region => region.unknown.length).length;
  return `<section class="panel compact-panel station-environment-panel v2-environment-panel" aria-labelledby="v2-environment-title">
    <div class="panel-head"><h2 id="v2-environment-title">${icon('environment')} 环境监测</h2><span class="v2-env-inventory">${model.regions.length} 区域 · <b>${model.total}</b> 台</span></div>
    <div class="v2-env-totals" aria-label="环境设备状态汇总"><div><b>${model.normal}</b><span>正常</span></div><div class="is-abnormal"><b>${model.abnormal}</b><span>异常</span></div><div class="is-unknown"><b>${model.unknown}</b><span>数据未知</span></div></div>
    <div class="v2-env-filters" aria-label="筛选环境区域">${[['all', '全部区域', model.regions.length], ['abnormal', '异常', abnormalRegions], ['unknown', '含未知', unknownRegions]].map(([value, label, count]) => `<button data-env-filter="${value}" aria-pressed="${filter === value}">${label}<span>${count}</span></button>`).join('')}<span class="v2-env-sort">异常优先</span></div>
    <div class="v2-env-columns" aria-hidden="true"><span>区域 / 状态</span><span>最高温 ℃</span><span>湿度范围</span><span>水浸</span></div>
    <ul class="v2-env-regions" aria-label="区域环境状态，可滚动查看" tabindex="0">${visible.map(region => {
      const temperatureAlarm = region.abnormal.some(device => device.type === 'sensor' && device.issue?.includes('温度'));
      const humidityAlarm = region.abnormal.some(device => device.type === 'sensor' && device.issue?.includes('湿度'));
      const status = region.wet ? '水浸告警' : temperatureAlarm ? '温度超限' : humidityAlarm ? '湿度超限' : region.abnormal.length ? `${region.abnormal.length} 台异常` : region.unknown.length ? `${region.unknown.length} 台未知` : '正常';
      return `<li><button class="v2-env-row ${region.status}" data-env-region="${esc(region.key)}" aria-label="查看${region.floor}层${esc(region.room)}，${region.devices.length}台设备，${status}，有效温湿度${region.validSensors}/${region.totalSensors}台，最高温度${region.maxTemperature === null ? '未知' : decimal(region.maxTemperature) + '摄氏度'}，湿度${humidityText(region)}，水浸${region.waterLabel}">
        <span class="v2-env-region-name"><strong>${esc(region.room)}</strong><small>${region.floor}F · ${region.devices.length}台 <em>${status}</em></small></span>
        <span class="v2-env-temperature ${temperatureAlarm ? 'text-amber' : ''}" title="${region.validSensors}/${region.totalSensors}台温湿度设备数据有效">${temperatureText(region)}</span>
        <span class="v2-env-humidity ${humidityAlarm ? 'text-amber' : ''}">${humidityText(region)}</span><span class="v2-env-water ${region.wet ? 'text-red' : ''}">${region.waterLabel}</span>
      </button></li>`;
    }).join('') || '<li class="v2-env-empty">当前筛选下没有区域</li>'}</ul>
    <div class="v2-env-footer"><span>读数仅含有效设备</span><button class="link-button" data-env-open="all">全部 ${model.total} 台 ${icon('arrow')}</button></div>
  </section>`;
}
