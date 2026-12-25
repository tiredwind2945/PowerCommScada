import {validCollectorNavigation} from './collector.mjs';
import { createScadaRequester, ScadaApiError } from '../../shared/http/scada-http.mjs';
import { validateScene } from './model.mjs';
const version = value => typeof value === 'string' && /^(0|[1-9][0-9]{0,19})$/.test(value) && BigInt(value) <= 18446744073709551615n;
const id = value => typeof value === 'string' && /^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$/.test(value);
function createSceneClient(context, fetcher, basePath) {
  const request = createScadaRequester(fetcher);
  const path = (published, screenId = '') => {
    const query = new URLSearchParams({
      projectId: context.projectId
    });
    if (!published) query.set('revisionId', context.revisionId);
    if (screenId) query.set('screenId', screenId);
    return `${basePath}/${published ? 'published' : 'draft'}?${query}`;
  };
  function check(body, screenId, published) {
    if (body.schemaVersion !== 1 || body.projectId !== context.projectId || !published && body.revisionId !== context.revisionId || !published && !version(body.revisionRowVersion)) throw new ScadaApiError(502, '画面返回范围或版本不匹配。');
    if (screenId) {
      if (!version(body.rowVersion) || !body.scene || body.scene.screenId !== screenId || body.scene.projectId !== context.projectId || validateScene(body.scene).length) throw new ScadaApiError(502, '场景内容不匹配或未通过校验。');
    } else if (!Array.isArray(body.screens) || body.screens.length > 100 || body.screens.some(item => !version(item.rowVersion) || typeof item.screenId !== 'string' || typeof item.name !== 'string'||item.collectorNavigation&&!validCollectorNavigation(item.collectorNavigation))) throw new ScadaApiError(502, '画面列表未通过校验。');
    return body;
  }
  return {
    async saveBatch(operationId, screens, expectedRevisionRowVersion, signal, wiringUpdate) {
      if(!Array.isArray(screens)||screens.length>16||(wiringUpdate?.rollbackOf ? !!screens.length : !screens.length))
        throw new Error('联合回滚使用原批次，其他批次需要1～16张画面');
      for(const entry of screens){const errors=validateScene(entry.scene);if(errors.length)throw new Error(errors[0]);}
      const body=JSON.stringify({schemaVersion:1,projectId:context.projectId,revisionId:context.revisionId,operationId,expectedRevisionRowVersion,screens,wiringUpdate});
      if(new TextEncoder().encode(body).length>8*1024*1024)throw new Error('画面批次超过8MiB');
      return request('/api/v1/screens/batch',{method:'POST',signal,headers:{'Content-Type':'application/json','X-CSRF-Token':context.csrfToken},body});
    },
    async batchOperation(operationId,signal) {
      return request(`${basePath}/batch?${new URLSearchParams({projectId:context.projectId,operationId})}`,{signal});
    },
    async list(published = false, signal) {
      return check(await request(path(published), {
        signal
      }), '', published);
    },
    async completeList(signal) {
      const body = check(await request(path(false)+'&requireComplete=true',{signal}),'',false);
      if (body.complete!==true || new Set(body.screens.map(s => s.screenId)).size!==body.screens.length)
        throw new ScadaApiError(502,'无法确认画面列表完整，请核对授权和服务端版本。');
      return body;
    },
    async get(screenId, published = false, signal) {
      return check(await request(path(published, screenId), {
        signal
      }), screenId, published);
    },
    async points({ search = '', afterPointId = '', signal } = {}) {
      if (typeof search !== 'string' || search.trim().length > 128
          || afterPointId !== '' && !id(afterPointId)) throw new Error('点目录搜索或游标无效。');
      const text = search.trim();
      const query = new URLSearchParams({ projectId: context.projectId, revisionId: context.revisionId, limit: '50' });
      if (text) query.set('search', text);
      if (afterPointId) query.set('afterPointId', afterPointId);
      const body = await request(`${basePath}/points?${query}`, { signal });
      if (!body || body.schemaVersion !== 1 || body.projectId !== context.projectId
          || body.revisionId !== context.revisionId || !version(body.revisionRowVersion)
          || body.revisionRowVersion === '0' || !Array.isArray(body.points) || body.points.length > 50)
        throw new ScadaApiError(502, '点目录返回范围或版本不匹配。');
      let after = afterPointId;
      for (const point of body.points) {
        if (!point || !id(point.pointId) || point.pointId <= after
            || typeof point.name !== 'string' || !point.name.trim() || point.name.length > 200
            || typeof point.unit !== 'string' || point.unit.length > 32
            || !['single_point','double_point','analog','counter','enumeration','text'].includes(point.type)
            || !Array.isArray(point.nodes) || point.nodes.length > 16 || point.nodes.some(node => !id(node))
            || new Set(point.nodes).size !== point.nodes.length)
          throw new ScadaApiError(502, '点目录内容或顺序未通过校验。');
        after = point.pointId;
      }
      if (body.nextAfterPointId !== null && (!id(body.nextAfterPointId)
          || body.points.length !== 50 || body.nextAfterPointId !== after))
        throw new ScadaApiError(502, '点目录分页游标未通过校验。');
      return body;
    },
    async save(scene, expectedScreenRowVersion, expectedRevisionRowVersion, signal) {
      const errors = validateScene(scene);
      if (errors.length) throw new Error(errors[0]);
      const body = await request(`${basePath}/draft`, {
        method: 'PUT',
        signal,
        headers: {
          'Content-Type': 'application/json',
          'X-CSRF-Token': context.csrfToken
        },
        body: JSON.stringify({
          schemaVersion: 1,
          projectId: context.projectId,
          revisionId: context.revisionId,
          expectedScreenRowVersion,
          expectedRevisionRowVersion,
          scene
        })
      });
      return check(body, scene.screenId, false);
    }
  };
}

export function createScreenClient(context, fetcher = globalThis.fetch) {
  return createSceneClient(context, fetcher, '/api/v1/screens');
}
export function createAuxiliaryLocationClient(context, fetcher = globalThis.fetch) {
  const {list, get, points, save} = createSceneClient(context, fetcher, '/api/v1/auxiliary/locations');
  return {list, get, points, save};
}
