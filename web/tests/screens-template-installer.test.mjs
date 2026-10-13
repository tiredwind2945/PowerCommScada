import test from 'node:test';
import assert from 'node:assert/strict';
import {createElement, createScene, validateScene} from '../features/screens/model.mjs';
import {createScreenTemplatePack} from '../features/screens/screen-templates.mjs';
import {installScreenTemplatePack, ScreenTemplateInstallError} from '../features/screens/template-installer.mjs';

const clone = value => structuredClone(value);
const initialRevision = '9007199254740993';
const initialScreen = '9007199254741001';
const page = (screens = []) => ({schemaVersion: 1, projectId: 'project-1', revisionId: 'draft-1',
  revisionRowVersion: initialRevision, screens});
const scene = (id, target) => {
  const value = createScene('project-1', id, id === 'home' ? '首页' : id);
  if (target) value.elements.push({...createElement('rectangle'), linkScreenId: target});
  return value;
};
const pack = () => ({templateId: 'auxiliary', homeScreenId: 'home',
  scenes: [scene('home', 'monitor'), scene('monitor', 'home'), scene('detail')]});
const httpError = status => Object.assign(new Error('模拟保存失败'), {status});

function fakeClient(current = page(), {fail, transform} = {}) {
  const calls = [], store = new Map(current.screens.map(item => [item.screenId, {
    rowVersion: item.rowVersion, scene: scene(item.screenId)
  }]));
  let revision = current.revisionRowVersion;
  return {calls, store, get revision() {return revision;},
    async save(value, expectedScreenRowVersion, expectedRevisionRowVersion, signal) {
      calls.push({scene: clone(value), expectedScreenRowVersion, expectedRevisionRowVersion, signal});
      assert.deepEqual(validateScene(value), [], 'every installation phase must send a valid scene');
      const failure = fail?.(calls.length, value);
      if (failure) throw failure;
      assert.equal(expectedRevisionRowVersion, revision, '每次保存使用最新工程 CAS');
      assert.equal(expectedScreenRowVersion, store.get(value.screenId)?.rowVersion ?? '0', '画面 CAS');
      for (const element of value.elements) if (element.linkScreenId)
        assert.ok(store.has(element.linkScreenId), '目标画面必须先存在');
      const rowVersion = (BigInt(store.get(value.screenId)?.rowVersion ?? initialScreen) + 1n).toString();
      revision = (BigInt(revision) + 1n).toString();
      const result = {schemaVersion: 1, projectId: current.projectId, revisionId: current.revisionId,
        revisionRowVersion: revision, rowVersion, scene: clone(value)};
      store.set(value.screenId, clone(result));
      return transform?.(result, calls.length) ?? result;
    }};
}

test('creates every screen before restoring circular links and uses exact 64-bit CAS strings', async () => {
  const input = pack(), original = clone(input), existing = {screenId: 'existing', name: '已有画面', rowVersion: '71'};
  const current = page([existing]), client = fakeClient(current), saved = [], progress = [];
  const result = await installScreenTemplatePack({pack: input, page: current, client,
    onSaved: value => saved.push(value), onProgress: value => progress.push(value)});
  assert.deepEqual(client.calls.map(call => call.scene.screenId), ['home', 'monitor', 'detail', 'home', 'monitor']);
  assert.ok(client.calls.slice(0, 3).every(call => call.scene.elements.every(element => !element.linkScreenId)));
  assert.equal(client.calls[3].expectedScreenRowVersion, (BigInt(initialScreen) + 1n).toString());
  assert.equal(client.calls[4].expectedRevisionRowVersion, (BigInt(initialRevision) + 4n).toString());
  assert.equal(result.page.revisionRowVersion, client.revision);
  assert.equal(result.page.screens.length, 4);
  assert.deepEqual(result.page.screens.find(item => item.screenId === 'existing'), existing);
  assert.equal(result.home.scene.elements[0].linkScreenId, 'monitor');
  assert.equal(result.home.rowVersion, (BigInt(initialScreen) + 2n).toString());
  assert.deepEqual(saved.map(item => item.scene.screenId), ['home', 'monitor', 'detail', 'home', 'monitor']);
  assert.deepEqual(progress.filter(item => item.completed === item.total).map(item => [item.stage, item.total]),
    [['create', 3], ['link', 2]]);
  assert.deepEqual(input, original);
  assert.equal(current.screens.length, 1);
  assert.equal(current.revisionRowVersion, initialRevision);
});

test('auxiliary navigation is omitted while creating targets and restored intact after all pages exist', async () => {
  const input = createScreenTemplatePack('project-1', 'home', '测试站', 'auxiliary'), original = clone(input);
  const client = fakeClient(), result = await installScreenTemplatePack({pack: input, page: page(), client});
  assert.equal(client.calls.length, input.scenes.length * 2);
  for (const call of client.calls.slice(0, input.scenes.length)) {
    assert.equal(Object.hasOwn(call.scene, 'navigation'), false);
    assert.ok(call.scene.elements.every(element => !Object.hasOwn(element, 'linkScreenId')));
  }
  for (const originalScene of input.scenes) {
    const saved = client.store.get(originalScene.screenId).scene;
    assert.deepEqual(saved.navigation, originalScene.navigation);
    assert.deepEqual(saved.elements, originalScene.elements);
    assert.deepEqual(validateScene(saved), []);
  }
  assert.deepEqual(result.home.scene, input.scenes[0]);
  assert.deepEqual(input, original);
});

test('a pack without links is saved only once per screen', async () => {
  const client = fakeClient(), input = {templateId: 'central', homeScreenId: 'home', scenes: [scene('home'), scene('wiring')]};
  const result = await installScreenTemplatePack({pack: input, page: page(), client});
  assert.equal(client.calls.length, 2);
  assert.deepEqual(result.home.scene, input.scenes[0]);
});

test('preflight rejects conflicts, invalid scenes, external links and capacity without writing', async t => {
  const cases = [
    ['ID 已存在', input => input, page([{screenId: 'home', name: '已有首页', rowVersion: '1'}])],
    ['重复 ID', input => ({...input, scenes: [...input.scenes, clone(input.scenes[0])]}), page()],
    ['跨工程', input => {input.scenes[2].projectId = 'project-2';return input;}, page()],
    ['跳转不闭合', input => {input.scenes[0].elements[0].linkScreenId = 'outside';return input;}, page()],
    ['无效场景', input => {input.scenes[2].width = 0;return input;}, page()],
    ['缺失首页', input => ({...input, homeScreenId: 'absent'}), page()],
    ['列表上限', input => input, page(Array.from({length: 98}, (_, index) => ({screenId: `existing-${index}`, name: '已有', rowVersion: '1'})))],
    ['数字 CAS', input => input, {...page(), revisionRowVersion: 9007199254740992}]
  ];
  for (const [name, alter, current] of cases) await t.test(name, async () => {
    const client = fakeClient();
    await assert.rejects(installScreenTemplatePack({pack: alter(pack()), page: current, client}), error => {
      assert.ok(error instanceof ScreenTemplateInstallError);
      assert.equal(error.stage, 'preflight');
      assert.equal(error.resultUnknown, false);
      assert.deepEqual(error.confirmedScreens, []);
      return true;
    });
    assert.equal(client.calls.length, 0);
  });
});

test('a confirmed HTTP conflict stops with partial records and never starts link saves', async () => {
  const cause = httpError(409), client = fakeClient(page(), {fail: count => count === 2 ? cause : null});
  const saved = [];
  await assert.rejects(installScreenTemplatePack({pack: pack(), page: page(), client,
    onSaved: result => saved.push(result)}), error => {
    assert.equal(error.cause, cause);
    assert.equal(error.stage, 'create');
    assert.equal(error.failedScreenId, 'monitor');
    assert.equal(error.resultUnknown, false);
    assert.deepEqual(error.confirmedScreens, [{screenId: 'home', name: '首页', rowVersion: (BigInt(initialScreen) + 1n).toString()}]);
    assert.equal(error.revisionRowVersion, client.revision);
    assert.match(error.message, /已确认保存 1 个画面/);
    return true;
  });
  assert.equal(client.calls.length, 2);
  assert.equal(saved.length, 1);
  assert.equal(client.store.get('home').scene.elements[0].linkScreenId, undefined);
});

test('link failure reports the last confirmed per-screen versions without reverting saved drafts', async () => {
  const client = fakeClient(page(), {fail: count => count === 5 ? httpError(409) : null});
  await assert.rejects(installScreenTemplatePack({pack: pack(), page: page(), client}), error => {
    assert.equal(error.stage, 'link');
    assert.equal(error.failedScreenId, 'monitor');
    assert.equal(error.resultUnknown, false);
    assert.equal(error.confirmedScreens.length, 3);
    assert.equal(error.confirmedScreens.find(item => item.screenId === 'home').rowVersion,
      (BigInt(initialScreen) + 2n).toString());
    assert.equal(error.confirmedScreens.find(item => item.screenId === 'monitor').rowVersion,
      (BigInt(initialScreen) + 1n).toString());
    assert.equal(error.revisionRowVersion, (BigInt(initialRevision) + 4n).toString());
    return true;
  });
  assert.equal(client.calls.length, 5);
  assert.equal(client.store.get('home').scene.elements[0].linkScreenId, 'monitor');
  assert.equal(client.store.get('monitor').scene.elements[0].linkScreenId, undefined);
});

test('unknown save results stop without retries and preserve the previous confirmed revision', async t => {
  for (const cause of [httpError(0), httpError(500), Object.assign(new Error('中断'), {name: 'AbortError'}), new Error('未知失败')]) {
    await t.test(`${cause.name} ${cause.status ?? ''}`, async () => {
      const client = fakeClient(page(), {fail: count => count === 2 ? cause : null});
      await assert.rejects(installScreenTemplatePack({pack: pack(), page: page(), client}), error => {
        assert.equal(error.resultUnknown, true);
        assert.equal(error.cause, cause);
        assert.equal(error.failedScreenId, 'monitor');
        assert.equal(error.confirmedScreens.length, 1);
        assert.equal(error.revisionRowVersion, (BigInt(initialRevision) + 1n).toString());
        assert.match(error.message, /勿重复创建/);
        return true;
      });
      assert.equal(client.calls.length, 2);
    });
  }
});

test('an invalid successful response is unknown even when the server saved the draft', async () => {
  const client = fakeClient(page(), {transform: (result, count) => count === 2 ? {...result, rowVersion: 42} : result});
  await assert.rejects(installScreenTemplatePack({pack: pack(), page: page(), client}), error => {
    assert.equal(error.resultUnknown, true);
    assert.equal(error.confirmedScreens.length, 1);
    return true;
  });
  assert.equal(client.calls.length, 2);
  assert.equal(client.store.has('monitor'), true);
});

test('abort before saving and between saves stops further writes with confirmed results intact', async t => {
  await t.test('before saving', async () => {
    const controller = new AbortController(), client = fakeClient();
    controller.abort();
    await assert.rejects(installScreenTemplatePack({pack: pack(), page: page(), client, signal: controller.signal}), error => {
      assert.equal(error.resultUnknown, false);
      assert.equal(error.stage, 'create');
      assert.equal(error.failedScreenId, 'home');
      assert.deepEqual(error.confirmedScreens, []);
      return true;
    });
    assert.equal(client.calls.length, 0);
  });
  await t.test('between saves', async () => {
    const controller = new AbortController(), client = fakeClient();
    await assert.rejects(installScreenTemplatePack({pack: pack(), page: page(), client, signal: controller.signal,
      onSaved: () => controller.abort()}), error => {
      assert.equal(error.resultUnknown, false);
      assert.equal(error.failedScreenId, 'monitor');
      assert.equal(error.confirmedScreens.length, 1);
      return true;
    });
    assert.equal(client.calls.length, 1);
    assert.equal(client.calls[0].signal, controller.signal);
  });
});

test('callbacks cannot mutate the confirmed CAS baseline or the supplied pack', async () => {
  const input = pack(), client = fakeClient();
  const result = await installScreenTemplatePack({pack: input, page: page(), client,
    onSaved: saved => {saved.revisionRowVersion = '0';saved.rowVersion = '0';saved.scene.screenId = 'other';},
    onProgress: () => {input.scenes[1].screenId = 'changed-by-caller';}});
  assert.equal(result.page.revisionRowVersion, client.revision);
  assert.equal(client.store.has('monitor'), true);
  assert.equal(client.store.has('changed-by-caller'), false);
});

test('callback failure retains the already acknowledged screen rather than claiming an unknown write', async () => {
  const client = fakeClient();
  await assert.rejects(installScreenTemplatePack({pack: pack(), page: page(), client,
    onSaved: () => {throw new Error('界面更新失败');}}), error => {
    assert.equal(error.confirmedScreens.length, 1);
    assert.equal(error.resultUnknown, false);
    assert.equal(error.revisionRowVersion, client.revision);
    return true;
  });
  assert.equal(client.calls.length, 1);
});
