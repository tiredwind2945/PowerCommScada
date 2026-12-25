'use strict';
const assert = require('node:assert/strict');

// Draft and point lookup requests stay in this browser page, including after reload.
module.exports = async function draftApi(page, points = []) {
  let saved, revision = 1, reads = 0;
  await page.route('**/api/**', async route => {
    const request = route.request(), url = new URL(request.url());
    const common = () => ({schemaVersion: 1, projectId: 'collector-ui', revisionId: 'draft', revisionRowVersion: String(revision)});
    if (url.pathname === '/api/v1/screens/points')
      return route.fulfill({json: {...common(), points, nextAfterPointId: null}});
    if (url.pathname !== '/api/v1/screens/draft')
      return route.fulfill({status: 404, json: {message: 'isolated fixture: unavailable'}});
    if (request.method() === 'PUT') {
      const input = request.postDataJSON();
      assert.equal(input.expectedScreenRowVersion, saved?.rowVersion || '0');
      assert.equal(input.expectedRevisionRowVersion, String(revision));
      saved = {scene: input.scene, rowVersion: String(revision++)};
    } else if (url.searchParams.has('screenId')) {
      assert.equal(url.searchParams.get('screenId'), saved.scene.screenId);
      reads++;
    } else {
      const screens = saved ? [{screenId: saved.scene.screenId, name: saved.scene.name, rowVersion: saved.rowVersion}] : [];
      return route.fulfill({json: {...common(), screens}});
    }
    await route.fulfill({json: {...common(), ...saved}});
  });
  return {get saved() {return saved;}, get reads() {return reads;}};
};
