export const pointTypeOptions = Object.freeze([
  {value: 'single_point', label: '单点'},
  {value: 'double_point', label: '双点'},
  {value: 'analog', label: '模拟量'},
  {value: 'counter', label: '累计量'}
]);

const labels = Object.freeze({single_point: '单点', double_point: '双点', analog: '模拟量', counter: '累计量', enumeration: '枚举', text: '文本'});
const types = Object.freeze({counter: [15, 37], single_point: [1, 2, 30], double_point: [3, 4, 31], analog: [9, 10, 11, 12, 13, 14, 21, 34, 35, 36]});
const integerAnalogTypes = new Set([11, 12, 35]);
const identifier = /^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$/;
const maximumInterval = 2592000000;

export const pointTypeLabel = type => labels[type] || type || '—';
export const defaultInput = (type = 'single_point') => ({bindingId: '', channelId: '', ioa: 0, typeId: type === 'double_point' ? 3 : type === 'analog' ? 13 : type === 'counter' ? 15 : 1, enabled: true});
export const defaultPoint = (type = 'single_point') => ({id: '', name: '', type, unit: '', inputs: [defaultInput(type)], historyPolicy: null});
export const defaultHistoryPolicy = () => ({schemaVersion: 1, onValueChange: true, onQualityChange: true, periodicMillis: null, maximumGapMillis: null, floatDeadband: 0, inputSource: 'realtime'});

export function validateInput(input, type) {
  if (!input || typeof input.bindingId !== 'string' || typeof input.channelId !== 'string' || !identifier.test(input.bindingId) || !identifier.test(input.channelId)) return '请填写有效的输入绑定 ID 和来源通道 ID。';
  if (!Number.isInteger(input.ioa) || input.ioa < 0 || input.ioa > 16777215) return '信息体地址 IOA 须为 0–16777215 的整数。';
  if (!types[type]?.includes(input.typeId)) return `IEC 104 TypeId 与${pointTypeLabel(type)}类型不匹配。`;
  if (typeof input.enabled !== 'boolean') return '输入绑定启用状态无效。';
  return '';
}

export function validateHistoryPolicy(policy, type) {
  if (policy === null) return '';
  if (!policy || policy.schemaVersion !== 1 || typeof policy.onValueChange !== 'boolean' || typeof policy.onQualityChange !== 'boolean') return '历史记录策略字段或版本无效。';
  for (const key of ['periodicMillis', 'maximumGapMillis']) {
    const interval = policy[key];
    if (interval !== null && (!Number.isInteger(interval) || interval < 1 || interval > maximumInterval)) return '历史记录间隔须为空或 1–2592000000 毫秒的整数。';
  }
  if (!policy.onValueChange && !policy.onQualityChange && policy.periodicMillis === null && policy.maximumGapMillis === null) return '历史记录策略至少启用一种记录条件。';
  if (!Number.isFinite(policy.floatDeadband) || policy.floatDeadband < 0 || (type !== 'analog' && policy.floatDeadband !== 0)) return '历史死区须为非负数，非模拟量点须为 0。';
  if (policy.inputSource !== undefined && !['realtime', 'events'].includes(policy.inputSource)) return '历史来源须为实时增量或持久事件。';
  if (type === 'counter' && policy.inputSource === 'events') return '累计量历史来源须为实时增量。';
  return '';
}

export function validStateSemantics(value) {
  if (value === null || value === undefined) return true;
  if (!value || ![1,2].includes(value.schemaVersion)) return false;
  if(value.schemaVersion===2) {
    const clean=text=>typeof text==='string'&&text.length<=64&&!!text.trim()&&text===text.trim()&&!/[\x00-\x1f\x7f]/.test(text);
    return Object.keys(value).length===4 && value.origin==='manual' && clean(value.openValue) && clean(value.closedValue) && value.openValue!==value.closedValue;
  }
  const {falseText,trueText,origin='manual',ruleVersion='',category=''}=value;
  const clean=text=>typeof text==='string'&&text.length<=64&&!/[\x00-\x1f\x7f]/.test(text);
  if (!clean(falseText)||!falseText.trim()||!clean(trueText)||!trueText.trim()||!clean(ruleVersion)||!clean(category)||!['manual','default'].includes(origin)||origin==='default'&&(!ruleVersion.trim()||!category.trim())) return false;
  return new TextEncoder().encode(JSON.stringify({schemaVersion:1,falseText,trueText,origin,ruleVersion,category})).length<=1024;
}

export function validPointStateSemantics(value,type) {
  if(value==null)return true;
  if(!validStateSemantics(value))return false;
  if(value.schemaVersion===1)return type==='single_point';
  return type==='enumeration'||type==='double_point'&&['off','on'].includes(value.openValue)&&['off','on'].includes(value.closedValue);
}

export function validatePoint(point, {allowEmptyInputs = false, typeOptions} = {}) {
  if (!point || typeof point.id !== 'string' || !identifier.test(point.id)) return '逻辑点 ID 须为 1–64 个字母、数字或 . _ : -，并以字母或数字开头。';
  if (typeof point.name !== 'string' || !point.name.trim() || point.name.length > 200) return '请填写不超过 200 个字符的逻辑点名称。';
  if (typeof point.unit !== 'string' || point.unit.length > 32) return '逻辑点单位须为不超过 32 个字符的文本。';
  const semantics=point.stateSemantics;
  if (!validPointStateSemantics(semantics,point.type)) return '状态含义与点类型不符，请核对分合值。';
  const allowedTypes = typeOptions ? typeOptions.map(item => typeof item === 'string' ? item : item.value) : Object.keys(labels);
  if (!allowedTypes.includes(point.type)) return '逻辑点类型无效。';
  if (!Array.isArray(point.inputs) || point.inputs.length > 16 || (!allowEmptyInputs && !point.inputs.length)) return allowEmptyInputs ? '每个逻辑点最多保留 16 项输入绑定。' : '每个逻辑点须填写 1–16 项输入绑定。';
  const bindingIds = new Set();
  const addresses = new Set();
  let analogClass;
  for (let index = 0; index < point.inputs.length; index++) {
    const input = point.inputs[index];
    const failure = validateInput(input, point.type);
    if (failure) return `输入绑定 ${index + 1}：${failure}`;
    const address = `${input.channelId}/${input.ioa}/${input.typeId}`;
    if (bindingIds.has(input.bindingId)) return `输入绑定 ${index + 1}：绑定 ID 重复。`;
    if (addresses.has(address)) return `输入绑定 ${index + 1}：通道、IOA 和 TypeId 与其他绑定重复。`;
    bindingIds.add(input.bindingId);
    addresses.add(address);
    if (point.type === 'analog') {
      const currentClass = integerAnalogTypes.has(input.typeId) ? 'integer' : 'real';
      if (analogClass && analogClass !== currentClass) return '同一个模拟量点的输入绑定不能混用整数与浮点 TypeId。';
      analogClass = currentClass;
    }
  }
  return validateHistoryPolicy(point.historyPolicy, point.type);
}

// Suggestions never mutate units or rescale values. Keep tokens case-sensitive:
// MW and mW have different meanings, and a name may contain several quantities.
export function suggestPointUnits({name = '', type}) {
  if (!['analog', 'counter'].includes(type) || /告警|动作|开关|功率因数/.test(name)) return {explicit: '', candidates: []};
  const units = new Set(['V','mV','kV','A','mA','kA','W','kW','MW','var','kvar','Mvar','VA','kVA','MVA','Wh','kWh','MWh','Hz','℃','°C','%','Pa','kPa','MPa','Ω','kΩ','MΩ','mm','m','m/s']);
  const found = [...new Set([...name.matchAll(/[（(\[]([^()（）\[\]]+)[）)\]]/g)].map(match => match[1].trim()).filter(unit => units.has(unit)))];
  if (found.length === 1) return {explicit: found[0], candidates: []};
  if (found.length > 1) return {explicit: '', candidates: found};
  const rules = [[/电压/,['V','kV']], [/电流/,['A','mA','kA']], [/无功/,['var','kvar','Mvar']], [/有功|功率/,['W','kW','MW']], [/电能|电量/,['Wh','kWh','MWh']], [/温度/,['℃']], [/湿度/,['%']], [/频率/,['Hz']]];
  return {explicit: '', candidates: rules.find(([pattern]) => pattern.test(name))?.[1] || []};
}
