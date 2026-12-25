import {referenceKey, validId, validValue} from '../data/model.mjs';
import {statusRoleKeys} from './state-config.mjs';

export const displayOperators = Object.freeze({eq:'等于', ne:'不等于', lt:'小于', lte:'小于等于', gt:'大于', gte:'大于等于'});
export const displayEffects = Object.freeze({highlight:'高亮边框', label:'显示标签', hide:'隐藏图元', show:'仅命中时显示'});
const sources = ['primary', ...statusRoleKeys];
const bounded = list => Array.isArray(list) && list.length >= 1 && list.length <= 8;
const record = (item, keys) => !!item && typeof item === 'object' && !Array.isArray(item)
  && Object.keys(item).length === keys.length && keys.every(key => Object.hasOwn(item,key));

export function validateDisplayRules(rules, ids) {
  if (!bounded(rules)) return '动态显示需要 1～8 条规则。';
  for (const [i, rule] of rules.entries()) {
    const name = '规则 ' + (i + 1);
    if (!record(rule, ['match','conditions','effect','color','text'])
      || !['all','any'].includes(rule.match) || typeof rule.effect !== 'string' || !Object.hasOwn(displayEffects,rule.effect))
      return name + ' 的匹配方式、显示效果或字段无效。';
    if (typeof rule.color !== 'string' || !/^#[a-fA-F0-9]{6}$/.test(rule.color)) return name + ' 需要六位十六进制颜色。';
    if (typeof rule.text !== 'string' || rule.text.length > 64 || (rule.effect === 'label' && !rule.text.trim()))
      return name + ' 的标签最长 64 个字符，显示标签时不能为空。';
    if (!bounded(rule.conditions)) return name + ' 需要 1～8 个条件。';
    for (const [j, condition] of rule.conditions.entries()) {
      const prefix = name + ' 的条件 ' + (j + 1);
      const explicit = condition && Object.hasOwn(condition,'elementId');
      if (!record(condition, explicit ? ['elementId','source','op','value'] : ['source','op','value'])
        || !sources.includes(condition.source) || typeof condition.op !== 'string' || !Object.hasOwn(displayOperators,condition.op))
        return prefix + ' 的来源、比较方式或字段无效。';
      if (explicit && (!validId(condition.elementId) || !ids.has(condition.elementId))) return prefix + ' 引用的图元不存在。';
      if (typeof condition.value !== 'string' || !condition.value.length || condition.value.length > 64)
        return prefix + ' 的比较值需要 1～64 个字符。';
    }
  }
  return '';
}

export function conditionBinding(element, byId, condition) {
  const owner = condition.elementId ? byId.get(condition.elementId) : element;
  return condition.source === 'primary' ? owner?.binding : owner?.statusBindings?.[condition.source];
}

// Compare raw samples before formatting. Never round a counter or a decimal to a JS double.
function decimal(text) {
  const m = /^([+-]?)(\d*)(?:\.(\d*))?(?:[eE]([+-]?\d{1,3}))?$/.exec(text);
  if (!m || !(m[2] || m[3])) return null;
  const fraction = m[3] || '';
  return {units:BigInt(m[1] + m[2] + fraction), scale:fraction.length - Number(m[4] || 0)};
}

function compare(value, {op, value:target}) {
  if (!value) return null;
  if (['singlePoint','doublePoint','enumeration','text'].includes(value.kind)) {
    if (op !== 'eq' && op !== 'ne') return null;
    let raw = value.kind === 'enumeration' ? value.code : value.value;
    if (value.kind === 'singlePoint') {
      if (!['true','false','1','0'].includes(target)) return null;
      raw = target === '1' || target === '0' ? String(Number(raw)) : String(raw);
    }
    if (value.kind === 'doublePoint' && (!['on','off'].includes(raw) || !['on','off'].includes(target))) return null;
    return op === 'eq' ? raw === target : raw !== target;
  }
  const a = value.kind === 'decimal' ? {units:BigInt(value.coefficient),scale:value.scale} : decimal(String(value.value));
  const b = decimal(target);
  if (!a || !b) return null;
  const scale = Math.max(a.scale,b.scale);
  const left = a.units * 10n ** BigInt(scale - a.scale), right = b.units * 10n ** BigInt(scale - b.scale);
  switch (op) {
    case 'eq': return left === right;
    case 'ne': return left !== right;
    case 'lt': return left < right;
    case 'lte': return left <= right;
    case 'gt': return left > right;
    case 'gte': return left >= right;
    default: return null;
  }
}

function currentValue(binding, readings) {
  const reading = readings?.[referenceKey(binding)], state = reading?.state;
  const point = state?.point, q = point?.quality;
  if (reading?.confirmed !== true || state?.availability !== 'current' || q?.validity !== 'good'
    || q.freshness !== 'fresh' || q.test !== false || q.substituted !== false
    || (state.nodeId !== undefined && state.nodeId !== binding.nodeId)
    || (point.pointId !== undefined && point.pointId !== binding.pointId)
    || !validValue(point.value)) return null;
  return point.value;
}

// False wins in an AND group and true wins in an OR group. If the first possible
// match still depends on unknown data, do not apply a lower-priority rule.
function resolveRules(element, byId, resolveValue) {
  const rules = element.displayRules || [];
  for (const [index, rule] of rules.entries()) {
    const all = rule.match === 'all';
    let result = all;
    for (const condition of rule.conditions) {
      const binding = conditionBinding(element, byId, condition);
      const answer = binding ? compare(resolveValue(binding), condition) : null;
      if (answer === !all) {result = answer; break;}
      if (answer === null) result = null;
    }
    if (result === null) return {index, display:{hidden:false,unknown:true}};
    if (!result) continue;
    const display = {hidden:rule.effect === 'hide', unknown:false};
    if (rule.effect === 'highlight') Object.assign(display, {highlight:true,color:rule.color});
    if (rule.effect === 'label') Object.assign(display, {text:rule.text,color:rule.color});
    return {index, display};
  }
  return {index:-1, display:{hidden:rules.some(rule => rule.effect === 'show'),unknown:false}};
}

export function evaluateDisplayRules(element, byId, readings) {
  return resolveRules(element, byId, binding => currentValue(binding, readings)).display;
}

// Local editor input never enters the scene or the live readings cache.
export function previewDisplayRules(element, byId, samples) {
  return resolveRules(element, byId, binding => {
    const sample = samples.get(referenceKey(binding));
    if (!sample?.value) return null;
    const {kind, value} = sample;
    if (kind === 'number') return decimal(value) ? sample : null;
    if (kind === 'singlePoint') return ['true','false'].includes(value) ? {kind,value:value === 'true'} : null;
    if (kind === 'enumeration') return {kind,code:value};
    return validValue(sample) ? sample : null;
  });
}
