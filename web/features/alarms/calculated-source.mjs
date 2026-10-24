import {createCalculationClient} from '../calculations/client.mjs';
import {createRule,validId,validVersion} from './model.mjs';
export const calculatedAlarmKinds=type=>type==='boolean'?['booleanEquals']:type==='int64'?['integerHigh','integerLow']:type==='float64'?['analogHigh','analogLow']:[];
export const calculatedKindsFromRule=rule=>rule.kind==='booleanEquals'?calculatedAlarmKinds('boolean'):rule.kind.startsWith('integer')?calculatedAlarmKinds('int64'):calculatedAlarmKinds('float64');
export async function resolveCalculatedAlarmSources(context,version,signal,client=createCalculationClient(context)){
 const draft=await client.draft(signal);signal?.throwIfAborted();
 if(draft.revisionRowVersion!==version)throw Error('计算配置与告警草稿版本已变化，请刷新后重试。');
 if(!draft.configuration.definitions.length)return [];
 const preview=draft.metadataBasis==='savedDraftDefinition'&&Array.isArray(draft.definitionMetadata)
  ? {schemaVersion:1,preview:true,projectId:context.projectId,draftRevisionId:context.revisionId,results:draft.definitionMetadata}
  : await client.preview(draft.configuration,signal);signal?.throwIfAborted();
 if(preview?.schemaVersion!==1||preview.preview!==true||preview.projectId!==context.projectId||preview.draftRevisionId!==context.revisionId||!Array.isArray(preview.results)||preview.results.length!==draft.configuration.definitions.length)throw Error('计算定义核验返回范围不匹配。');
 const definitions=new Map(draft.configuration.definitions.map(d=>[d.pointId,d])),seen=new Set();
 return preview.results.map(result=>{
  const definition=definitions.get(result.pointId),dependencies=[...new Set((result.dependencies||[]).filter(id=>id!==result.pointId))].sort();
  if(!definition||seen.has(result.pointId)||result.sourceKind!=='calculated'||result.projectId!==context.projectId||result.configRevision!==context.revisionId||!validId(result.pointId)||!/^[a-f0-9]{64}$/.test(result.definitionSha256)||dependencies.length<1||dependencies.length>64||dependencies.some(id=>!validId(id))||!Array.isArray(result.dependencies)||new Set(result.dependencies).size!==result.dependencies.length)throw Error('计算定义摘要或传递依赖闭包无效。');
  seen.add(result.pointId);
  // Independently compare the declared dependency set with the frozen draft.
  const closure=new Set();function visit(id){if(closure.has(id))return;closure.add(id);for(const input of definitions.get(id)?.inputs||[])visit(input.pointId);}visit(result.pointId);closure.delete(result.pointId);
  if([...closure].sort().join('\0')!==dependencies.join('\0'))throw Error('计算依赖闭包与当前草稿不匹配。');
  return {calculated:true,pointId:result.pointId,valueType:definition.valueType,unit:definition.unit,definitionSha256:result.definitionSha256,dependencies,kinds:calculatedAlarmKinds(definition.valueType),label:`${result.pointId} · ${definition.valueType}${definition.unit?' / '+definition.unit:''}`};
 });
}
export function createCalculatedAlarmRule(context,source,ruleId){
 const rule={...createRule(context.projectId,context.revisionId),schemaVersion:10,sourceKind:'calculated',ruleId,pointId:source.pointId,definitionSha256:source.definitionSha256,dependencies:[...source.dependencies],kind:'',booleanValue:'',doublePointValue:'on',severity:'warning',guidance:''};
 delete rule.nodeId;delete rule.bindingId;delete rule.channelId;return rule;
}
