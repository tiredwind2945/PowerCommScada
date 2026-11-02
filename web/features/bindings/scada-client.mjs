import {createScadaPointClient} from '../points/scada-client.mjs';
import {ScadaApiError} from '../../shared/http/scada-http.mjs';
import {validateInput, validatePoint} from '@powercomm/point-ui/model';

const identifier = /^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$/;
const validId = value => typeof value === 'string' && identifier.test(value);
const writableVersion = value => typeof value === 'string' && /^[1-9][0-9]*$/.test(value)
  && value.length <= 20 && BigInt(value) < 18446744073709551615n;
const invalid = message => {throw new ScadaApiError(400, message);};

function ownerInputs(ownerPoint) {
  const failure = validatePoint(ownerPoint, {allowEmptyInputs: true});
  if (failure) invalid(`所属逻辑点定义无效：${failure}`);
  if (!writableVersion(ownerPoint.rowVersion)) invalid('请重新读取有效的点位行版本。');
  return ownerPoint.inputs;
}

function inputOf(ownerPoint, binding) {
  if (!binding || binding.pointId !== ownerPoint.id)
    invalid('输入绑定须保持所属逻辑点，不能跨点移动。');
  if (binding.direction !== 'input') invalid('此入口只编辑 IEC104 数据输入绑定。');
  const input = {bindingId: binding.id, channelId: binding.channelId,
    ioa: binding.ioa, typeId: binding.typeId, enabled: binding.enabled};
  const failure = validateInput(input, ownerPoint.type);
  if (failure) invalid(failure);
  return input;
}

function changedOwner(ownerPoint, inputs) {
  const point = {...ownerPoint, inputs};
  const failure = validatePoint(point, {allowEmptyInputs: true});
  if (failure) invalid(failure);
  return point;
}

export function bindingView(point, input) {
  if (!point || !validId(point.id)) invalid('输入绑定缺少有效的所属逻辑点。');
  const failure = validateInput(input, point.type);
  if (failure) invalid(failure);
  return {id: input.bindingId, pointId: point.id, channelId: input.channelId,
    direction: 'input', enabled: input.enabled, ioa: input.ioa, typeId: input.typeId};
}

export function bindingsOf(points) {
  if (!Array.isArray(points)) invalid('点表定义无效，请重新读取。');
  return points.flatMap(point => {
    if (!point || !Array.isArray(point.inputs)) invalid('逻辑点输入数组无效，请重新读取。');
    return point.inputs.map(input => bindingView(point, input));
  });
}

export function createScadaBindingClient(context, fetcher = globalThis.fetch) {
  const points = createScadaPointClient(context, fetcher);
  function checkWrite(revisionId, revisionRowVersion, ownerPoint) {
    if (!validId(revisionId) || !writableVersion(revisionRowVersion))
      invalid('请重新读取有效的草稿修订和行版本。');
    return ownerInputs(ownerPoint);
  }
  return {
    async list(revisionId, options = {}, signal) {
      const page = await points.list(revisionId, options, signal);
      const bindings = bindingsOf(page.points).filter(binding =>
        !options.channelId || binding.channelId === options.channelId);
      return {...page, bindings};
    },
    async save(revisionId, revisionRowVersion, ownerPoint, binding, originalBindingId, signal) {
      const inputs = checkWrite(revisionId, revisionRowVersion, ownerPoint);
      const candidate = inputOf(ownerPoint, binding);
      let nextInputs;
      if (originalBindingId === undefined) {
        if (inputs.some(input => input.bindingId === candidate.bindingId))
          invalid('该点已有相同输入绑定 ID。');
        nextInputs = [...inputs, candidate];
      } else {
        if (!validId(originalBindingId) || candidate.bindingId !== originalBindingId)
          invalid('已有输入绑定的稳定 ID 不可修改。');
        if (inputs.filter(input => input.bindingId === originalBindingId).length !== 1)
          invalid('原输入绑定不存在或 ID 重复，请重新读取点表。');
        nextInputs = inputs.map(input => input.bindingId === originalBindingId ? candidate : input);
      }
      return points.save(revisionId, revisionRowVersion,
        changedOwner(ownerPoint, nextInputs), true, signal);
    },
    async remove(revisionId, revisionRowVersion, ownerPoint, bindingId, signal) {
      const inputs = checkWrite(revisionId, revisionRowVersion, ownerPoint);
      if (!validId(bindingId) || inputs.filter(input => input.bindingId === bindingId).length !== 1)
        invalid('待移除输入绑定不存在或 ID 重复，请重新读取点表。');
      return points.save(revisionId, revisionRowVersion,
        changedOwner(ownerPoint, inputs.filter(input => input.bindingId !== bindingId)), true, signal);
    }
  };
}
