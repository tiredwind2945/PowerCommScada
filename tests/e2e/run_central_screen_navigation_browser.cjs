#!/usr/bin/env node
// Exercise the production host/controller with a published project and isolated APIs.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const http = require('node:http');
const {chromium} = require('playwright');
const directory = path.resolve(process.argv[2] || path.join(__dirname, '../../web/dist'), 'scada');
const manifest = JSON.parse(fs.readFileSync(path.join(directory, 'web-build.json')));
const assets = new Map(manifest.assets.map(asset => [asset.url, asset]));
const server = http.createServer((req, res) => {
  const pathname = new URL(req.url, 'http://localhost').pathname;
  const filename = manifest.documentRoutes.includes(pathname) ? '/index.html' : pathname;
  const asset = assets.get(filename);
  if (!asset) return res.writeHead(404).end();
  res.writeHead(200, {'content-type': asset.mimeType}).end(fs.readFileSync(path.join(directory, filename)));
});
(async () => {
  await new Promise(resolve => server.listen(0, '127.0.0.1', resolve));
  const browser = await chromium.launch({headless:true, executablePath:process.env.CHROME_PATH || '/usr/bin/google-chrome'});
  try {
    for (const draftCount of [0, 1, 2, 3, -1]) {
      const page = await browser.newPage();
      page.setDefaultTimeout(7000);
      const errors = [], writes = [];
      page.on('pageerror', error => errors.push(error.message));
      const draft = n => ({schemaVersion:'1',projectId:'project',revisionId:`draft-${n}`,status:'draft',basedOnRevisionId:'published',rowVersion:'1',revisionNumber:String(n),changeNote:'',updatedAtUtc:'2026-11-12T00:00:00Z'});
      await page.route('**/api/**', async route => {
        const req = route.request(), url = new URL(req.url()), pathname = url.pathname;
        let status = 200, body;
        if (req.method() !== 'GET') writes.push(pathname);
        if (pathname === '/api/v1/web/host') body={schemaVersion:'1',webContractVersion:'1',hostKind:'scada',authKind:'sessionCookie'};
        else if (pathname === '/api/v1/web/business') body={schemaVersion:'1',state:'fixed',business:'central',writable:false};
        else if (pathname === '/api/v1/auth/me') body={schemaVersion:'1',user:{userId:'fixture',username:'fixture',displayName:'测试'},csrfToken:'fixture',authzVersion:'1'};
        else if (pathname === '/api/v1/web/context') body={schemaVersion:'1',hostKind:'scada',configAuthority:'scadaProject',authzVersion:'1',modules:draftCount < 0 ? manifest.modules.filter(id=>id!=='configuration') : manifest.modules,workspaces:['ops','engineering','diagnostics'].map(id=>({id,name:id,entryPath:`/${id}`}))};
        else if (pathname === '/api/v1/projects') body={schemaVersion:'1',projects:[{projectId:'project',name:'测试工程',status:'active',activeRevisionId:'published',rowVersion:'1'},...(draftCount===3?[{projectId:'second',name:'第二工程',status:'active',activeRevisionId:'published',rowVersion:'1'}]:[])],nextAfterProjectId:null};
        else if (pathname === '/api/v1/publication-tasks') {status=404;body={code:'PUBLICATION_TASK_NOT_FOUND',message:'没有发布任务'};}
        else if (pathname === '/api/v1/runtime/catalog/projects') body={schemaVersion:1,purpose:'equipment',projects:[{projectId:'project',name:'测试工程',status:'active',activeRevisionId:'published'}],nextAfterProjectId:null};
        else if (pathname === '/api/v1/screens/published') body={schemaVersion:1,projectId:'project',revisionId:'published',screens:[]};
        else if (pathname === '/api/v1/draft-revisions/list') {const count=draftCount===3?1:draftCount;body={schemaVersion:'1',projectId:'project',activeRevisionId:'published',projectRowVersion:'1',drafts:Array.from({length:count},(_,i)=>draft(count-i)),nextBeforeRevisionNumber:null};}
        else if (pathname === '/api/v1/draft-revisions' && req.method()==='GET') body=draft(Number(url.searchParams.get('revisionId').split('-').at(-1)));
        else if (pathname === '/api/v1/draft-revisions' && req.method()==='POST') body={...draft(1),revisionId:req.postDataJSON().revisionId};
        else if (pathname === '/api/v1/screens/draft') body={schemaVersion:1,projectId:'project',revisionId:url.searchParams.get('revisionId'),revisionRowVersion:'1',screens:draftCount===3?[{screenId:'existing',name:'已有接线图',rowVersion:'1'}]:[]};
        else {status=404;body={message:'隔离夹具不提供此接口'};}
        await route.fulfill({status,contentType:'application/json',body:JSON.stringify(body)});
      });
      if (draftCount < 0) {
        await page.goto(`http://127.0.0.1:${server.address().port}/ops`);
        await Promise.race([page.locator('#workspace-list').waitFor({state:'visible'}), page.locator('#ops-tab-screen').waitFor({state:'visible'})]);
        if (await page.locator('#workspace-list').isVisible()) await page.locator('#workspace-list a[href="/ops"]').click();
        await page.locator('#ops-tab-screen').click();
        await page.getByRole('heading',{name:'暂无可查看的画面'}).waitFor();
        assert.equal(await page.getByRole('button',{name:'前往接线图配置'}).count(),0);
        assert.equal(await page.locator('#engineering-nav-screens').isVisible(),false);
        assert.deepEqual(writes, []);assert.deepEqual(errors, []);
        await page.close();continue;
      }
      await page.goto(`http://127.0.0.1:${server.address().port}/engineering`);
      await page.locator('#engineering-other-settings > summary').click();
      await page.locator('#engineering-nav-overview').click();
      await page.locator('#engineering-start-edit').waitFor({state:'visible'});
      assert.equal(await page.locator('#project-select').isVisible(),true,'other configuration pages retain the project selector');
      assert.equal(await page.locator('#engineering-nav-screens').isVisible(), true, 'published configuration must keep its diagram entry');
      await page.locator('#ops-tab-screen').click();
      await page.waitForURL(url=>url.pathname==='/ops').catch(async error=>{console.error(await page.locator('body').innerText());throw error;});
      await page.getByRole('heading',{name:'暂无可查看的画面'}).waitFor().catch(async error=>{console.error(await page.locator('body').innerText());throw error;});
      await page.getByRole('button',{name:'前往接线图配置'}).click();
      await page.waitForURL(url=>url.pathname==='/engineering');
      const entry=page.getByRole('region',{name:'接线图配置'});
      await entry.getByText('选择图片或模板创建接线图，核对图形并关联采集点。').waitFor({state:'visible'});
      assert.equal(await entry.getByRole('heading',{name:'接线图配置'}).count(),0);
      if (draftCount===3) {
        assert.equal(await page.locator('.eg-project-select-label').isVisible(),true,'multiple projects retain a generic selector');
        assert.equal(await page.locator('#project-select').evaluate(el=>getComputedStyle(el).opacity),'0');
      } else assert.equal(await page.locator('#project-select').isVisible(),false,'a single project name is hidden');
      assert.equal(await page.locator('#engineering-nav-screens').getAttribute('aria-current'),'page');
      assert.equal(await page.getByText('选择工程并点击“开始编辑”，即可建立画面草稿。').count(), 0);
      assert.equal(await page.locator('#engineering-start-edit').isVisible(),false);
      assert.deepEqual(writes, [], 'viewing the entry does not create a draft');
      await entry.getByRole('button',{name:draftCount===0?'开始配置':'继续配置'}).click();
      if (draftCount === 2) {
        await page.getByRole('button',{name:/继续编辑版本 2/}).click();
      }
      if (draftCount !== 3) {
        await page.getByRole('button',{name:'从图片创建'}).waitFor({state:'visible'});
        assert.equal(await page.getByRole('heading',{name:'创建第一张接线图'}).count(),0);
        assert.equal(await page.getByRole('region',{name:'从图片生成接线图'}).count(),0,'the user chooses a creation path');
        assert.equal(await page.getByRole('button',{name:'选择模板'}).isVisible(),true);
        assert.equal(await page.getByRole('button',{name:'生成 2.5D 子页面'}).isVisible(),false);
      } else {
        await page.getByLabel('选择画面').waitFor({state:'visible'});
        assert.equal(await page.getByRole('region',{name:'从图片生成接线图'}).count(),0,'existing diagrams must not be hidden by the new flow');
      }
      await page.getByRole('button',{name:draftCount===3?'导入图片生成':'从图片创建'}).waitFor({state:'visible'});
      assert.equal(await page.locator('#engineering-nav-screens').getAttribute('aria-current'),'page');
      if (draftCount === 0) {
        if (process.env.SCREEN_ENTRY_SCREENSHOT) await page.screenshot({path:process.env.SCREEN_ENTRY_SCREENSHOT});
        for (const [width,height] of [[1920,1080],[1366,768],[683,384],[390,844]]) {
          await page.setViewportSize({width,height});
          const importButton = page.getByRole('button',{name:'从图片创建'});
          await importButton.scrollIntoViewIfNeeded();
          const layout = await importButton.evaluate(button=>{
            const rect=button.getBoundingClientRect(), main=document.querySelector('#engineering-main').getBoundingClientRect();
            return {top:rect.top,bottom:rect.bottom,mainTop:main.top,mainBottom:main.bottom,width:rect.width,height:rect.height};
          });
          assert.ok(layout.height>0 && layout.width>0 && layout.top>=layout.mainTop && layout.bottom<=layout.mainBottom, `${width}px: import button clipped: ${JSON.stringify(layout)}`);
          await importButton.click();
          const wizard=page.getByRole('region',{name:'从图片生成接线图'});
          await wizard.getByRole('heading',{name:'从图片生成接线图'}).waitFor({state:'visible'});
          assert.equal(await wizard.getByLabel('选择图片').count(),1);
          await wizard.getByRole('button',{name:'下一步：核对装置'}).click();
          await wizard.getByRole('button',{name:'下一步：关联采集点'}).click();
          assert.equal(await wizard.getByText('请填写站名',{exact:true}).isVisible(),true);
          await wizard.getByLabel('站名',{exact:true}).fill('测试站');
          await wizard.getByRole('button',{name:'下一步：关联采集点'}).click();
          assert.equal(await wizard.getByText('关联采集点',{exact:true}).first().isVisible(),true);
          await wizard.getByRole('button',{name:'下一步：预览与检查'}).click();
          assert.equal(await wizard.getByRole('button',{name:'保存整套草稿'}).isVisible(),true);
          assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth+1),`${width}px: page must not overflow horizontally`);
          await wizard.getByRole('button',{name:'返回画面编辑'}).click();
          assert.equal(await importButton.isVisible(),true);
        }
        await page.setViewportSize({width:1440,height:900});
        await page.getByRole('button',{name:'选择模板'}).click();
        const newScreen=page.getByRole('dialog',{name:'新建画面'});
        await newScreen.getByRole('button',{name:'取消'}).click();
        await page.waitForFunction(()=>document.activeElement?.textContent==='选择模板');
        await page.getByText('其他创建方式').click();
        await page.getByRole('button',{name:'生成 2.5D 子页面'}).click();
        await page.locator('.sc-layout25d-modal').getByRole('button',{name:'关闭生成 2.5D 区域监控图'}).click();
        await page.getByRole('button',{name:'选择模板'}).click();
        await newScreen.getByRole('button',{name:/空白画面/}).click();
        await newScreen.getByRole('button',{name:'创建',exact:true}).click();
        const workbench=page.locator('.sc-workbench');
        await workbench.waitFor({state:'visible'});
        const box=await workbench.boundingBox();
        assert.ok(box && box.height>=210 && box.width>0 && box.y+box.height<=900, `editor canvas must be visible: ${JSON.stringify(box)}`);
      }
      assert.equal(writes.filter(item=>item==='/api/v1/draft-revisions').length, draftCount === 0 ? 1 : 0);
      assert.deepEqual(errors, []);
      await page.close();
    }
    console.log('PASS central diagram navigation: published entry, runtime link, explicit edit, new/one/multiple draft paths');
  } finally {await browser.close();server.close();}
})().catch(error=>{console.error(error);server.close();process.exitCode=1;});
