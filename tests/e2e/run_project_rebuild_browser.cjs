const assert = require('node:assert/strict');
const {chromium} = require('playwright');

async function run(origin, business = 'auxiliary') {
  assert.match(origin, /^http:\/\/127\.0\.0\.1:\d+$/);
  const browser = await chromium.launch({
    executablePath: process.env.POWERCOMMSCADA_TEST_BROWSER || '/usr/bin/google-chrome',
    headless: true,
  });
  try {
    const page = await browser.newPage({viewport: {width: 1440, height: 1000}});
    await page.goto(origin + '/login');
    await page.locator('#username').fill('admin');
    await page.locator('#password').fill('admin123');
    const login = page.waitForResponse(response => response.url().endsWith('/api/v1/auth/login'));
    await page.locator('#login-button').click();
    assert.equal((await login).status(), 200);
    await page.goto(origin + '/engineering');
    await page.locator('#engineering-nav-backup').waitFor();
    if (business === 'forward' && await page.locator('#engineering-nav-backup').isDisabled())
      await page.getByRole('button', {name:'高级配置', exact:true}).click();
    else await page.locator('#engineering-nav-backup').click();
    await page.getByRole('button', {name: '重建工程', exact: true}).click();
    const dialog = page.getByRole('dialog', {name: '重建工程'});
    const confirm = dialog.getByRole('button', {name: '确认重建'});
    assert.ok(await confirm.isDisabled());
    await dialog.getByLabel('输入“重建工程”以确认').fill('清空');
    assert.ok(await confirm.isDisabled());
    let requests = 0;
    const endpoint = business === 'forward' ? '/api/forward-local/v1/rebuild' : '/api/v1/engineering/project-rebuild';
    await page.route('**' + endpoint, async route => {
      if (route.request().method() !== 'POST') return route.continue();
      requests++;
      const response = await route.fetch();
      assert.equal(response.status(), business === 'forward' ? 200 : 202);
      await route.abort('failed');
    });
    await dialog.getByLabel('输入“重建工程”以确认').fill('重建工程');
    await confirm.click();
    if (business === 'forward') {
      await page.getByRole('button', {name: '添加采集通道', exact:true}).waitFor({timeout:90000});
      const current = await page.evaluate(async () => (await fetch('/api/forward-local/v1/configuration')).json());
      assert.ok(current.configuration.channels.length === 0);
    } else {
      await page.getByRole('button', {name: '保存并进入采集配置'}).waitFor({timeout:90000});
      assert.equal(await page.locator('.pc-station-initialization input').first().inputValue(), '');
    }
    assert.equal(requests, 1);
    console.log('PASS confirmed rebuild in desktop browser, recovered the original response and returned to a blank wizard');
  } finally {
    await browser.close();
  }
}

run(process.argv[2], process.argv[3]).catch(error => {console.error(error); process.exitCode = 1;});
