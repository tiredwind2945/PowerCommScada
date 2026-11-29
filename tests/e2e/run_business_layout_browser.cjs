#!/usr/bin/env node
// Existing isolated fixtures exercise production modules without field/SQL access.
const assert = require('node:assert/strict');
const path = require('node:path');
const {chromium} = require(require.resolve('playwright', {paths: [path.resolve(__dirname, '.')]}));

(async () => {
  const origin = new URL(process.argv[2] || 'http://127.0.0.1:18190');
  assert.ok(['127.0.0.1', 'localhost', '[::1]'].includes(origin.hostname), 'Use a local fixture server');
  const browser = await chromium.launch({headless: true,
    executablePath: process.env.POWERCOMM_TEST_CHROME || '/usr/bin/google-chrome', args: ['--no-sandbox']});
  const results = [];
  try {
    async function check(name, route, mode) {
      const page = await browser.newPage({viewport: {width: 1440, height: 1000}});
      const errors = [], resources = [];
      page.on('pageerror', error => errors.push(error.message));
      page.on('response', response => {
        if (response.status() >= 400 && ['script', 'stylesheet', 'image', 'font'].includes(response.request().resourceType())) {
          resources.push([response.status(), response.url()]);
        }
      });
      try {
        await page.goto(new URL(route, origin).href);
        if (mode === 'checks') {
          await page.waitForFunction(() => {
            const result = document.querySelector('#result');
            return result?.dataset.outcome || result?.dataset.passed;
          }, null, {timeout: 60000});
          const report = await page.locator('#result').evaluate(element => ({
            passed: ['pass', 'passed'].includes(element.dataset.outcome) || element.dataset.passed === 'true',
            text: element.textContent
          }));
          assert.ok(report.passed, name + ': ' + report.text);
        } else if (mode === 'editor') {
          await page.locator('.pc-equipment-layout').waitFor({state: 'visible', timeout: 20000});
        } else if (mode === 'runtime') {
          const surface = page.locator('.aux-prototype-host');
          await surface.locator('.bottom-navigation').waitFor({state: 'visible'});
          if (name === 'monitoring-links-view') {
            const drawer = surface.getByRole('dialog');
            await drawer.getByRole('button', {name: '关闭设备详情'}).click();
          }
          await surface.locator('.bottom-navigation [data-view="fire"]').click();
          await surface.locator('[data-mode="cards"]').click();
          await surface.locator('.aux-device-list tbody tr[data-dom-key]').first().waitFor({state: 'visible'});
        } else {
          await page.waitForFunction(() => document.body.innerText.length > 300);
        }
        assert.deepEqual(errors, [], name);
        assert.deepEqual(resources, [], name);
        results.push({name, mode, passed: true});
      } finally {
        await page.close();
      }
    }
    for (const name of ['auxiliary-refresh', 'auxiliary-navigation', 'auxiliary-environment-overview',
      'auxiliary-professional-overview', 'auxiliary-topology', 'auxiliary-overview-v2', 'monitoring-links']) {
      await check(name, `/tests/${name}.html`, 'checks');
    }
    for (const name of ['auxiliary-monitoring', 'monitoring-checks', 'monitoring-import']) {
      await check(name, `/tests/${name}.html`, 'editor');
    }
    for (const name of ['auxiliary-topology-view', 'monitoring-links-view']) {
      await check(name, `/tests/${name}.html`, 'runtime');
    }
    for (const name of ['aux-control-review-v2', 'aux-device-cards-review']) {
      await check(name, `/dev/prototypes/${name}/index.html`, 'preview');
    }
    console.log(JSON.stringify({passed: true, purpose: 'business-layout-isolated', results}, null, 2));
  } finally {
    await browser.close();
  }
})().catch(error => { console.error(error); process.exitCode = 1; });
