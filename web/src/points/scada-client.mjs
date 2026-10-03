import {ScadaApiError as PointApiError, createScadaRequester} from '../common/scada-http.mjs';
import {validatePoint} from '@powercomm/point-ui/model';
export {PointApiError};
const idPattern = /^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$/;
const allTypes = ['single_point', 'double_point', 'analog', 'counter', 'enumeration', 'text'];
const validId = value => typeof value === 'string' && idPattern.test(value);
const validVersion = value => typeof value === 'string' && /^[1-9][0-9]*$/.test(value) && value.length <= 20 && BigInt(value) <= 18446744073709551615n;
export function pointView(point) {
  return {id: point.pointId, name: point.name, type: point.type, unit: point.unit,
    rowVersion: point.rowVersion, inputs: point.iec104Inputs, historyPolicy: point.historyPolicy};
}
const pointValid = point => point && validVersion(point.rowVersion) && Array.isArray(point.iec104Inputs) &&
  !validatePoint(pointView(point), {allowEmptyInputs: true, typeOptions: allTypes.map(value => ({value}))});
export function createScadaPointClient({projectId, csrfToken}, fetcher = globalThis.fetch) {
  const request = createScadaRequester(fetcher);
  return {
    async list(revisionId, {afterPointId = '', channelId = ''} = {}, signal) {
      const query = new URLSearchParams({projectId, revisionId, limit: '50'});
      if (afterPointId) query.set('afterPointId', afterPointId);
      if (channelId) query.set('channelId', channelId);
      const body = await request(`/api/v1/draft-points/list?${query}`, {signal});
      if (body.schemaVersion !== '1' || body.projectId !== projectId || body.revisionId !== revisionId ||
          !validVersion(body.revisionRowVersion) || !Array.isArray(body.points) || body.points.length > 50 ||
          !body.points.every(pointValid) || (body.nextAfterPointId !== null && !validId(body.nextAfterPointId)))
        throw new PointApiError(502, '点表与当前工程不匹配，请重新读取核验。');
      let previous = afterPointId;
      for (const point of body.points) {
        if (point.pointId <= previous || (channelId && !point.iec104Inputs.some(input => input.channelId === channelId)))
          throw new PointApiError(502, '点表分页或通道范围异常，请重新读取。');
        previous = point.pointId;
      }
      if (body.nextAfterPointId !== null && (!body.points.length || body.nextAfterPointId !== previous))
        throw new PointApiError(502, '点表分页游标异常。');
      return {...body, points: body.points.map(pointView)};
    },
    async save(revisionId, revisionRowVersion, point, editing, signal) {
      const body = {schemaVersion: '1', projectId, revisionId, pointId: point.id, type: point.type,
        name: point.name, unit: point.unit, iec104Inputs: point.inputs, historyPolicy: point.historyPolicy,
        expectedRevisionRowVersion: revisionRowVersion};
      if (editing) body.expectedPointRowVersion = point.rowVersion;
      else if (point.inputProtocol === 'iec61850') body.inputProtocol = 'iec61850';
      const result = await request('/api/v1/draft-points', {method: editing ? 'PUT' : 'POST', signal,
        headers: {'Content-Type': 'application/json', 'X-CSRF-Token': csrfToken}, body: JSON.stringify(body)});
      if (result.schemaVersion !== '1' || result.projectId !== projectId || result.revisionId !== revisionId ||
          result.pointId !== point.id || result.type !== point.type || !pointValid(result))
        throw new PointApiError(502, '保存结果不匹配，请重新读取点表核验。');
      return pointView(result);
    }
  };
}
