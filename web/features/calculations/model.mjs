export const maximumCalculationDefinitions = 4096;
export const validId = value => typeof value === 'string' && /^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$/.test(value);
export const validVersion = value => typeof value === 'string' && /^(0|[1-9][0-9]{0,19})$/.test(value) && BigInt(value) < (1n << 64n);
export const types = ['boolean', 'int64', 'float64'];
export const operators = {ref:'点值',constant:'常量',add:'相加',subtract:'相减',multiply:'相乘',divide:'相除',abs:'绝对值',min:'最小值',max:'最大值',clamp:'限制范围',equal:'等于',notEqual:'不等于',less:'小于',lessEqual:'小于等于',greater:'大于',greaterEqual:'大于等于',and:'同时满足',or:'任一满足',not:'逻辑取反',if:'条件选择'};
export const arity = op => ['abs','not'].includes(op) ? 1 : ['clamp','if'].includes(op) ? 3 : 2;
export function makeExpression(op='ref',pointId='') {
  if(op==='ref')return {op,pointId};
  if(op==='constant')return {op,valueType:'float64',value:0};
  return {op,args:Array.from({length:arity(op)},()=>makeExpression('ref',pointId))};
}
export function validateConfiguration(config) {
  const errors=[];
  if(!config || config.schemaVersion!==1 || !validId(config.projectId) || !validId(config.revisionId) || !Array.isArray(config.definitions) || config.definitions.length>maximumCalculationDefinitions)return ['计算配置范围或数量无效。'];
  const ids=new Set();
  for(const definition of config.definitions){
    if(!validId(definition.pointId) || ids.has(definition.pointId))errors.push('结果点 ID 必须有效且唯一。');
    ids.add(definition.pointId);
    if(!types.includes(definition.valueType) || typeof definition.unit!=='string' || definition.unit.length>32 || !Number.isInteger(definition.maxSkewMillis) || definition.maxSkewMillis<0 || definition.maxSkewMillis>86400000)errors.push('结果类型、单位或允许偏差无效。');
    if(!Array.isArray(definition.inputs) || !definition.inputs.length || definition.inputs.length>16){errors.push('每项计算需要 1 至 16 项输入。');continue;}
    const inputs=new Set();
    for(const input of definition.inputs){
      if(!validId(input.pointId) || inputs.has(input.pointId) || typeof input.nodeId!=='string' || input.nodeId!==''&&!validId(input.nodeId) || !types.includes(input.valueType) || typeof input.unit!=='string' || input.unit.length>32 || !Number.isInteger(input.maxAgeMillis) || input.maxAgeMillis<1 || input.maxAgeMillis>86400000)errors.push('输入身份、来源、类型或时效无效。');
      inputs.add(input.pointId);
    }
    let count=0;
    function check(node,depth){
      if(++count>128 || depth>8 || !node || !Object.hasOwn(operators,node.op))return false;
      if(node.op==='ref')return inputs.has(node.pointId);
      if(node.op==='constant')return types.includes(node.valueType) && (node.valueType==='boolean'?typeof node.value==='boolean':node.valueType==='float64'?typeof node.value==='number'&&Number.isFinite(node.value):typeof node.value==='string'&&/^-?(0|[1-9][0-9]{0,18})$/.test(node.value)&&BigInt(node.value)>=-(1n<<63n)&&BigInt(node.value)<(1n<<63n));
      return Array.isArray(node.args)&&node.args.length===arity(node.op)&&node.args.every(child=>check(child,depth+1));
    }
    if(!check(definition.expression,1))errors.push('表达式存在未声明输入、无效常量或超过限制。');
  }
  return [...new Set(errors)];
}
