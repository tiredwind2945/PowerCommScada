import test from 'node:test';
import assert from 'node:assert/strict';
import {collectBindings, validateScene} from '../features/screens/model.mjs';
import {elementBounds} from '../features/screens/geometry.mjs';
import {createScreenTemplatePack, screenTemplatePacks} from '../features/screens/screen-templates.mjs';

const make = templateId => createScreenTemplatePack('project-template', `screen-${templateId}`, '示例工程', templateId);

test('two system packs produce all requested editable Scene v1 pages with bounded graphics and binding capacity', () => {
  assert.deepEqual(screenTemplatePacks.map(({id, pages}) => [id, pages.length]), [['auxiliary', 8], ['central', 4]]);
  for (const definition of screenTemplatePacks) {
    assert.equal(Object.isFrozen(definition), true);
    const pack = make(definition.id);
    assert.equal(pack.homeScreenId, `screen-${definition.id}`);
    assert.equal(pack.templateId, definition.id);
    assert.equal(pack.scenes.length, definition.pages.length);
    const elementIds = new Set();
    for (const [index, scene] of pack.scenes.entries()) {
      assert.equal(scene.screenId, index === 0 ? pack.homeScreenId : `${pack.homeScreenId}-${definition.pages[index].key}`);
      assert.equal(scene.projectId, 'project-template');
      assert.equal(scene.schemaVersion, 1);
      assert.equal(scene.width, 1600);
      assert.equal(scene.height, 960);
      assert.ok(scene.elements.length > 40 && scene.elements.length < 2000);
      assert.deepEqual(validateScene(scene), [], scene.name);
      assert.deepEqual(validateScene(JSON.parse(JSON.stringify(scene))), [], scene.name);
      const slots = new Map();
      for (const element of scene.elements) {
        assert.equal(elementIds.has(element.id), false, 'graphical IDs must not collide across pack pages');
        elementIds.add(element.id);
        const bounds = elementBounds(element);
        assert.ok(bounds.left >= 0 && bounds.top >= 0 && bounds.right <= scene.width && bounds.bottom <= scene.height,
          `${scene.name}: ${element.id} exceeds canvas`);
        if (element.bindingSlot) {
          const {key, ...metadata} = element.bindingSlot;
          if (slots.has(key)) assert.deepEqual(slots.get(key), metadata, `conflicting slot ${key}`);
          slots.set(key, metadata);
        }
      }
      assert.ok(slots.size > 0 && slots.size <= 32, `${scene.name}: preserve 32-point per-scene binding capacity`);
    }
  }
});

test('every navigation target belongs to its pack and all pages are reachable from and can return to home', () => {
  for (const definition of screenTemplatePacks) {
    const pack = make(definition.id), pages = new Map(pack.scenes.map(scene => [scene.screenId, scene]));
    const targets = scene => [...new Set(scene.elements.map(element => element.linkScreenId).filter(Boolean))];
    for (const scene of pack.scenes) {
      assert.ok(targets(scene).includes(pack.homeScreenId), `${scene.name} needs a home link`);
      for (const target of targets(scene)) assert.equal(pages.has(target), true, `dangling navigation ${target}`);
    }
    const reachable = new Set([pack.homeScreenId]), pending = [pack.homeScreenId];
    while (pending.length) for (const target of targets(pages.get(pending.shift()))) {
      if (!reachable.has(target)) { reachable.add(target); pending.push(target); }
    }
    assert.equal(reachable.size, pages.size);
  }
});

test('templates contain only unbound display placeholders and local navigation, with no external resources or live state', () => {
  for (const definition of screenTemplatePacks) for (const scene of make(definition.id).scenes) {
    assert.deepEqual(collectBindings(scene), []);
    assert.deepEqual(scene.resources, []);
    for (const element of scene.elements) {
      assert.equal(Object.hasOwn(element, 'binding'), false);
      assert.equal(Object.hasOwn(element, 'statusBindings'), false);
      assert.equal(element.kind === 'image', false);
      if (element.kind === 'value') assert.match(element.text, /^—(?:\s|$)/);
      if (element.kind === 'text' && element.bindingSlot?.property === 'state') assert.match(element.text, /待绑定/);
      if (['wire', 'busbar', 'breaker', 'disconnector'].includes(element.kind))
        assert.ok(['#64748b', '#475569', '#94a3b8', '#dbe3ed', '#b6c6d8'].includes(element.stroke),
          `${scene.name}: schematic must not imply a live energized color`);
    }
    assert.doesNotMatch(JSON.stringify(scene), /https?:|commandId|approved|sourceGeneration/);
  }
});

test('repeated installations isolate element identities, slots, geometry, and template definitions', () => {
  for (const definition of screenTemplatePacks) {
    const first = make(definition.id), second = make(definition.id);
    const firstIds = new Set(first.scenes.flatMap(scene => scene.elements.map(element => element.id)));
    assert.ok(second.scenes.every(scene => scene.elements.every(element => !firstIds.has(element.id))));
    const original = structuredClone(second);
    const firstSlot = first.scenes.flatMap(scene => scene.elements).find(element => element.bindingSlot);
    firstSlot.bindingSlot.label = '修改后的插槽';
    first.scenes[0].elements[0].fill = '#ff0000';
    first.scenes[0].name = '自定义工程首页';
    first.scenes[0].elements[0].x = 9000;
    assert.deepEqual(second, original);
    assert.ok(make(definition.id).scenes.every(scene => validateScene(scene).length === 0));
    assert.equal(definition.label, definition.defaultName);
  }
});

test('input limits reserve subpage suffix room and preserve legal scene names at maximum lengths', () => {
  for (const definition of screenTemplatePacks) {
    assert.ok(definition.pages.every(page => page.key.length <= 15));
    const pack = createScreenTemplatePack('p'.repeat(64), 'h'.repeat(48), '名'.repeat(96), definition.id);
    assert.equal(pack.scenes[0].screenId, 'h'.repeat(48));
    assert.ok(pack.scenes.every(scene => scene.screenId.length <= 64 && scene.name.length <= 128));
    assert.ok(pack.scenes.every(scene => validateScene(scene).length === 0));
  }
  for (const [projectId, homeScreenId, name, templateId] of [
    ['', 'home', '模板', 'auxiliary'], ['illegal/id', 'home', '模板', 'auxiliary'],
    ['project', 'h'.repeat(49), '模板', 'auxiliary'], ['project', '', '模板', 'auxiliary'],
    ['project', 'home', '', 'auxiliary'], ['project', 'home', '  ', 'auxiliary'],
    ['project', 'home', '名'.repeat(97), 'auxiliary'], ['project', 'home', '模板', 'ems'],
  ]) assert.throws(() => createScreenTemplatePack(projectId, homeScreenId, name, templateId), RangeError);
});

test('multiline notes use individually editable text rows and both 110 kV incoming breakers meet the busbar', () => {
  for (const definition of screenTemplatePacks) for (const scene of make(definition.id).scenes) {
    assert.ok(scene.elements.every(element => !element.text.includes('\n')), 'SVG text must have explicit rows');
  }
  const highVoltage = make('central').scenes.find(scene => scene.screenId.endsWith('-hv110'));
  const incoming = highVoltage.elements.filter(element => element.kind === 'breaker'
    && element.bindingSlot?.key.startsWith('incoming-breaker-'));
  assert.equal(incoming.length, 2);
  assert.deepEqual(incoming.map(element => element.bindingSlot.key), ['incoming-breaker-1', 'incoming-breaker-2']);
  for (const breaker of incoming) {
    const x = breaker.x + breaker.width / 2, bottom = breaker.y + breaker.height;
    const output = highVoltage.elements.find(element => element.kind === 'wire' && element.x === x && element.y === bottom);
    assert.ok(output, 'incoming breaker needs a conductor to the first busbar');
    assert.equal(output.y + output.points.at(-1).y, 358);
    assert.equal(Object.hasOwn(breaker, 'binding'), false);
    assert.equal(breaker.bindingSlot.property, 'state');
  }
});
