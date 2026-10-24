export const IEC104_INPUT_TYPES = Object.freeze([1, 2, 3, 4, 9, 10, 11, 12, 13, 14, 15, 21, 30, 31, 34, 35, 36, 37]);
export const IEC104_OUTPUT_TYPES = Object.freeze([1, 13]);
export const inputTypeIds = IEC104_INPUT_TYPES;
export const outputTypeIds = IEC104_OUTPUT_TYPES;

const labels = Object.freeze({
  1: '单点', 2: '单点 · CP24 时标', 3: '双点', 4: '双点 · CP24 时标',
  9: '归一化测量值', 10: '归一化测量值 · CP24 时标',
  11: '标度化测量值', 12: '标度化测量值 · CP24 时标',
  13: '短浮点测量值', 14: '短浮点测量值 · CP24 时标',
  15: '累计量 · BCR', 37: '累计量 · BCR · CP56 时标',
  21: '归一化测量值 · 无品质描述', 30: '单点 · CP56 时标',
  31: '双点 · CP56 时标', 34: '归一化测量值 · CP56 时标',
  35: '标度化测量值 · CP56 时标', 36: '短浮点测量值 · CP56 时标'
});

export const iec104TypeLabel = typeId => `TI ${typeId} · ${labels[typeId] || '未知类型'}`;
export const iec104TypeOptions = (typeIds = IEC104_INPUT_TYPES) => typeIds.map(value => ({value, label: iec104TypeLabel(value)}));

export function validateAddress(address, typeIds = IEC104_INPUT_TYPES) {
  if (!address || !Number.isInteger(address.ioa) || address.ioa < 0 || address.ioa > 16777215) return '信息体地址 IOA 须为 0–16777215 的整数。';
  if (!Number.isInteger(address.typeId) || !Array.isArray(typeIds) || !typeIds.includes(address.typeId)) return '请选择当前绑定方向支持的 IEC 104 TypeId。';
  return '';
}
