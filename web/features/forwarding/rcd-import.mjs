import {createMapping} from './model.mjs';

export function rcdRowCsv({row, point, ioa, confirmed, destination}) {
  if (!confirmed || !row || !point || destination?.protocol !== 'iec104Server') throw Error('请先确认来源、输出地址与原记录语义。');
  if (row.composite || row.duplicateOutput || !['yx','yc'].includes(row.kind)) throw Error('合成、重复、遥控或遥调记录不能导入转发映射。');
  if (row.kind==='yx' && (point.type!=='single_point' || row.type.toLowerCase()!=='singlepoint' || row.polarity.toLowerCase()!=='positive')) throw Error('当前仅可直接导入正极性单点遥信；请人工核对其他类型。');
  if (row.kind==='yc' && (point.type!=='analog'||row.type.toLowerCase()!=='floatvalue'||row.factor!==1||row.offset!==0||row.threshold!==0)) throw Error('当前仅支持浮点遥测，非单位比例、偏移或死区无法按直接映射导入，请人工配置并核对。');
  if (!row.timeTag) throw Error('此记录未带时标，当前 RCD 导入入口仅处理带时标记录，请在输出地址中配置。');
  if (!/^[1-9][0-9]*$/.test(ioa)||Number(ioa)>16777215) throw Error('请明确填写有效的 IEC 104 输出 IOA。');
  const candidate=createMapping(destination,point);
  if (![1,13,30,36].includes(candidate.iec104Address.typeId)) throw Error('当前执行器不支持此源点类型。');
  return `pointId,ioa,typeId\n${point.id},${ioa},${point.type==='single_point'?30:36}`;
}
