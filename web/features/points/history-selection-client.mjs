import {createScadaRequester, ScadaApiError} from '../../shared/http/scada-http.mjs';
import {validateHistoryPolicy} from '../../shared/point-ui/model.mjs';

// Mirrors the server's bounded edit and selected-point budgets.
export const maxHistoryPoints=50000;
const maxHistoryChanges=2*maxHistoryPoints;
const maxHistoryWriteBytes=32*1024*1024;

const validId = value => typeof value === 'string' && /^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$/.test(value);
const validVersion = value => typeof value === 'string' && /^[1-9][0-9]{0,19}$/.test(value) && BigInt(value) < 18446744073709551615n;
const types = new Set(['single_point','double_point','analog','counter','enumeration','text']);
const validScreens = value => Array.isArray(value) && value.length <= 100 && value.every(validId) && new Set(value).size === value.length;
const invalid = () => new ScadaApiError(502,'留史选点响应无法核验，请重新读取。');

export function createHistorySelectionClient({projectId, csrfToken}, fetcher = globalThis.fetch) {
  if (!validId(projectId)) throw Error('工程标识无效。');
  const request = createScadaRequester(fetcher, {timeoutMs: 60000});
  const checkScope = (body, revisionId) => body && body.schemaVersion === 1 && body.projectId === projectId && body.revisionId === revisionId;
  return {
    async load(revisionId, signal) {
      if (!validId(revisionId)) throw Error('草稿标识无效。');
      const body = await request('/api/v1/history/selection?' + new URLSearchParams({projectId,revisionId}), {signal});
      if (!checkScope(body,revisionId) || !validVersion(body.revisionRowVersion) || !Array.isArray(body.selected) || body.selected.length > maxHistoryPoints ||
          !Array.isArray(body.screenReferences) || body.screenReferences.length > 128000) throw invalid();
      const selected = new Set(), references = new Set();
      for (const point of body.selected) {
        if (!validId(point?.pointId) || selected.has(point.pointId) || typeof point.name !== 'string' || !point.name.trim() || point.name.length > 200 ||
            !types.has(point.type) || !point.historyPolicy || validateHistoryPolicy(point.historyPolicy,point.type) || !validScreens(point.screenIds)) throw invalid();
        selected.add(point.pointId);
      }
      for (const point of body.screenReferences) {
        if (!validId(point?.pointId) || references.has(point.pointId) || !types.has(point.type) || !validScreens(point.screenIds) || !point.screenIds.length) throw invalid();
        references.add(point.pointId);
      }
      return body;
    },
    async save(revisionId, revisionRowVersion, operationId, changes, signal) {
      if (!validId(revisionId) || !validVersion(revisionRowVersion) || !validId(operationId) || !Array.isArray(changes) || !changes.length || changes.length > maxHistoryChanges ||
          new Set(changes.map(item=>item.pointId)).size !== changes.length || changes.some(item=>!validId(item.pointId))) throw Error('留史选点请求无效。');
      const body = JSON.stringify({schemaVersion:1,projectId,revisionId,operationId,expectedRevisionRowVersion:revisionRowVersion,changes});
      if (new TextEncoder().encode(body).length > maxHistoryWriteBytes) throw Error('本次选点变更超过保存大小限制。');
      const result = await request('/api/v1/history/selection',{method:'PUT',signal,headers:{'Content-Type':'application/json','X-CSRF-Token':csrfToken},body});
      if (!checkScope(result,revisionId) || result.operationId !== operationId || result.revisionRowVersion !== String(BigInt(revisionRowVersion)+1n) ||
          !/^[a-f0-9]{64}$/.test(result.requestSha256) || typeof result.replayed !== 'boolean') throw invalid();
      return result;
    },
    async operation(operationId, revisionId, expectedVersion, signal) {
      if (!validId(operationId) || !validId(revisionId) || !validVersion(expectedVersion)) throw Error('原操作信息无效。');
      const body = await request('/api/v1/engineering/operation?' + new URLSearchParams({projectId,operationId}), {signal});
      if (body?.schemaVersion !== '1' || body.projectId !== projectId || body.revisionId !== revisionId || body.operationId !== operationId ||
          body.action !== 'historySelect' || body.revisionRowVersion !== String(BigInt(expectedVersion)+1n) || !/^[a-f0-9]{64}$/.test(body.requestSha256)) throw invalid();
      return body;
    }
  };
}
