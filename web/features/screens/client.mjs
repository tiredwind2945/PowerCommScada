import { createScadaRequester, ScadaApiError } from '../../src/common/scada-http.mjs';
import { validateScene } from './model.mjs';
const version = value => typeof value === 'string' && /^(0|[1-9][0-9]{0,19})$/.test(value) && BigInt(value) <= 18446744073709551615n;
export function createScreenClient(context, fetcher = globalThis.fetch) {
  const request = createScadaRequester(fetcher);
  const path = (published, screenId = '') => {
    const query = new URLSearchParams({
      projectId: context.projectId
    });
    if (!published) query.set('revisionId', context.revisionId);
    if (screenId) query.set('screenId', screenId);
    return `/api/v1/screens/${published ? 'published' : 'draft'}?${query}`;
  };
  function check(body, screenId, published) {
    if (body.schemaVersion !== 1 || body.projectId !== context.projectId || !published && body.revisionId !== context.revisionId || !published && !version(body.revisionRowVersion)) throw new ScadaApiError(502, '画面返回范围或版本不匹配。');
    if (screenId) {
      if (!version(body.rowVersion) || !body.scene || body.scene.screenId !== screenId || body.scene.projectId !== context.projectId || validateScene(body.scene).length) throw new ScadaApiError(502, '场景内容不匹配或未通过校验。');
    } else if (!Array.isArray(body.screens) || body.screens.length > 100 || body.screens.some(item => !version(item.rowVersion) || typeof item.screenId !== 'string' || typeof item.name !== 'string')) throw new ScadaApiError(502, '画面列表未通过校验。');
    return body;
  }
  return {
    async list(published = false, signal) {
      return check(await request(path(published), {
        signal
      }), '', published);
    },
    async get(screenId, published = false, signal) {
      return check(await request(path(published, screenId), {
        signal
      }), screenId, published);
    },
    async save(scene, expectedScreenRowVersion, expectedRevisionRowVersion, signal) {
      const errors = validateScene(scene);
      if (errors.length) throw new Error(errors[0]);
      const body = await request('/api/v1/screens/draft', {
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
