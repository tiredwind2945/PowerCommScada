import test from 'node:test';
import assert from 'node:assert/strict';
import {collectBindings, sceneNavigationItems, validateScene} from '../features/screens/model.mjs';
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
      assert.equal(scene.height, definition.id === 'auxiliary' ? 1056 : 960);
      assert.ok(scene.elements.length > 40 && scene.elements.length < 2000);
      assert.ok(new TextEncoder().encode(JSON.stringify(scene)).length <= 2 * 1024 * 1024,
        `${scene.name}: preserve 2 MiB scene budget`);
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
      for (const element of scene.elements.filter(element => element.linkScreenId)) {
        assert.equal(Object.hasOwn(element, 'binding'), false, 'template navigation must remain directly usable');
        assert.equal(Object.hasOwn(element, 'statusBindings'), false, 'template navigation must remain directly usable');
      }
    }
    const reachable = new Set([pack.homeScreenId]), pending = [pack.homeScreenId];
    while (pending.length) for (const target of targets(pages.get(pending.shift()))) {
      if (!reachable.has(target)) { reachable.add(target); pending.push(target); }
    }
    assert.equal(reachable.size, pages.size);
  }
});

test('auxiliary home reserves unbound authoritative summaries for subsystems, primary equipment, anomalies, and data quality', () => {
  const pack = make('auxiliary'), home = pack.scenes[0];
  const required = new Map([
    ...['environment', 'fire', 'security', 'ventilation', 'drainage', 'power', 'equipment']
      .map(key => [`summary-${key}`, 'state']),
    ...['source-comms', 'site-comms', 'primary-transformer', 'primary-switchgear', 'primary-secondary',
      'latest-alarm-summary', 'latest-linkage-summary', 'latest-device-fault-summary', 'quality-summary', 'derived-summary']
      .map(key => [key, 'state']),
    ...['active-alarm-count', 'unacknowledged-count', 'abnormal-device-count', 'quality-issue-count',
      'site-temperature', 'site-humidity'].map(key => [key, 'value']),
    ...['overview-environment-temperature', 'overview-ventilation-temperature', 'overview-drainage-level',
      'overview-power-dc-voltage', 'primary-transformer-oil-temperature', 'primary-switchgear-current']
      .map(key => [key, 'value']),
    ...['overview-fire-alarm', 'overview-security-alarm', 'primary-secondary-time-sync']
      .map(key => [key, 'state']),
  ]);
  const slots = new Map(home.elements.filter(element => element.bindingSlot)
    .map(element => [element.bindingSlot.key, element.bindingSlot]));
  for (const [key, property] of required) {
    assert.equal(slots.get(key)?.property, property, `missing or mistyped home summary ${key}`);
    const readouts = home.elements.filter(element => element.bindingSlot?.key === key
      && ['text', 'value'].includes(element.kind));
    assert.ok(readouts.length > 0, `${key} needs an explicit pending readout`);
    for (const element of readouts) assert.match(element.text, property === 'state' ? /待绑定/ : /^—(?:\s|$)/,
      `${key} must not imply a successful field state before binding`);
  }
  assert.deepEqual(collectBindings(home), []);
  assert.equal(slots.size, 32, 'home retains all summaries and nine explicitly typed card metrics within the source budget');
  for (const scene of pack.scenes.slice(1)) assert.ok(home.elements.some(element => element.linkScreenId === scene.screenId),
    `${scene.name} needs a usable home shortcut`);
});

test('auxiliary subsystem and primary equipment cards have one unbound navigation surface above all card content', () => {
  const pack = make('auxiliary'), home = pack.scenes[0];
  const pages = screenTemplatePacks.find(definition => definition.id === 'auxiliary').pages;
  const targets = new Map([
    ...pages.slice(1, 7).map(page => [`summary-${page.key}`, `${pack.homeScreenId}-${page.key}`]),
    ...['primary-transformer', 'primary-switchgear', 'primary-secondary']
      .map(key => [key, `${pack.homeScreenId}-equipment`]),
  ]);
  for (const [key, target] of targets) {
    const readout = home.elements.find(element => element.bindingSlot?.key === key);
    assert.ok(readout?.groupId, `${key} needs a complete editable card group`);
    assert.notEqual(readout.groupId, home.navigation.groupId, 'cards stay separate from persistent page navigation');
    const members = home.elements.filter(element => element.groupId === readout.groupId);
    const surfaces = members.filter(element => element.linkScreenId);
    assert.equal(surfaces.length, 1, `${key} needs one whole-card navigation surface`);
    const surface = surfaces[0], area = elementBounds(surface);
    assert.equal(surface.kind, 'rectangle');
    assert.equal(surface.linkScreenId, target);
    assert.equal(surface.fill, 'none');
    assert.equal(surface.stroke, 'none');
    assert.ok(surface.text.trim(), 'the navigation surface needs an accessible card name');
    for (const field of ['binding', 'statusBindings', 'bindingSlot']) assert.equal(Object.hasOwn(surface, field), false,
      'binding a card readout must not change the surface into a point-details action');
    for (const element of members.filter(element => element.id !== surface.id)) {
      const content = elementBounds(element);
      assert.ok(surface.layer > element.layer, `${key}: card content must not intercept its navigation surface`);
      assert.ok(area.left <= content.left && area.top <= content.top
        && area.right >= content.right && area.bottom >= content.bottom,
      `${key}: navigation must cover every card member`);
    }
  }
  assert.ok(home.elements.every(element => !/进入分图|打开设备分图/.test(element.text)),
    'whole-card navigation replaces the old small entry buttons');
});

test('all auxiliary pages share bottom navigation with the current page selected and editable station and page titles', () => {
  const definition = screenTemplatePacks.find(pack => pack.id === 'auxiliary');
  const pack = make('auxiliary');
  const defaults = createScreenTemplatePack('project-template', 'default-auxiliary', definition.defaultName, 'auxiliary');
  const navigation = scene => scene.elements.filter(element => element.kind === 'rectangle'
    && element.groupId === scene.navigation?.groupId).sort((left, right) => left.x - right.x);
  const homeButtons = navigation(pack.scenes[0]);
  const positions = buttons => buttons.map(({linkScreenId, x, y, width, height}) => ({linkScreenId, x, y, width, height}));
  assert.equal(homeButtons.length, definition.pages.length);
  const selectedFill = homeButtons[0].fill, unselectedFill = homeButtons[1].fill;
  assert.notEqual(selectedFill, unselectedFill, 'the current page needs a visible selected state');
  const navigationGroups = new Set();
  for (const [index, scene] of pack.scenes.entries()) {
    assert.deepEqual(Object.keys(scene.navigation).sort(), ['groupId', 'placement']);
    assert.equal(scene.navigation.placement, 'bottom');
    assert.equal(navigationGroups.has(scene.navigation.groupId), false, 'navigation groups are local to each scene');
    navigationGroups.add(scene.navigation.groupId);
    const buttons = navigation(scene);
    assert.deepEqual(positions(buttons), positions(homeButtons), 'bottom shortcuts must stay in the same position on every page');
    assert.ok(buttons.every(button => button.y >= scene.height * 0.85), 'navigation belongs at the bottom of the editable scene');
    assert.deepEqual(buttons.map(button => button.linkScreenId), pack.scenes.map(page => page.screenId));
    assert.deepEqual(sceneNavigationItems(scene).map(item => item.screenId), pack.scenes.map(page => page.screenId));
    buttons.forEach(button => assert.equal(button.fill, button.linkScreenId === scene.screenId ? selectedFill : unselectedFill));
    const titleElements = scene.elements.filter(element => element.kind === 'text' && element.y < scene.height * 0.1);
    const stationTitle = titleElements.find(element => element.text === '示例工程');
    const pageTitle = titleElements.find(element => element.text === (index === 0 ? '全站总览' : definition.pages[index].name));
    assert.ok(stationTitle, 'a custom creation name needs an editable station title');
    assert.ok(pageTitle, 'every page needs its own editable title');
    for (const title of [stationTitle, pageTitle]) {
      assert.equal(Object.isFrozen(title), false);
      assert.equal(Object.hasOwn(title, 'binding'), false);
      assert.equal(Object.hasOwn(title, 'linkScreenId'), false);
    }
    assert.ok(defaults.scenes[index].elements.some(element => element.kind === 'text'
      && element.y < scene.height * 0.1 && element.text === '站名待填写'),
    'a default pack name must leave the station name explicitly pending');
  }
  assert.ok(make('central').scenes.every(scene => !Object.hasOwn(scene, 'navigation')),
    'central templates retain their existing in-canvas navigation');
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
    const firstNavigationGroups = new Set(first.scenes.map(scene => scene.navigation?.groupId).filter(Boolean));
    assert.ok(second.scenes.every(scene => !scene.navigation || !firstNavigationGroups.has(scene.navigation.groupId)));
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
    if (definition.id === 'auxiliary') {
      const stationRows = pack.scenes[0].elements.filter(element => element.kind === 'text' && /^名+$/.test(element.text));
      assert.equal(stationRows.map(element => element.text).join(''), '名'.repeat(96), 'long station names remain complete');
      assert.ok(stationRows.every(element => Math.min(24, element.height * .62, (element.width - 8) / element.text.length) >= 16),
        'long station names wrap before their scene font becomes too small');
      const headerBottom = Math.max(...stationRows.map(element => element.y + element.height));
      assert.ok(pack.scenes[0].elements.filter(element => element.bindingSlot).every(element => element.y > headerBottom),
        'the taller title must move the content below it');
    }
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
    const first = highVoltage.elements.find(element => element.kind === 'busbar');
    assert.deepEqual(output.startAnchor, {elementId: breaker.id, terminal: 2});
    assert.deepEqual(output.endAnchor, {elementId: first.id, busRatio: (x - first.x) / first.width});
    assert.equal(output.y + output.points.at(-1).y, first.y + first.height / 2);
    assert.equal(Object.hasOwn(breaker, 'binding'), false);
    assert.equal(breaker.bindingSlot.property, 'state');
  }
});
