// Real isolated Chrome against official components and controlled API responses.
const {chromium}=require('playwright'),assert=require('node:assert/strict'),fs=require('node:fs');
(async()=>{
  const initial=JSON.parse(fs.readFileSync('tests/fixtures/equipment-card-template.json','utf8'));
  delete initial.equipment[0].cardTemplate;initial.equipment[0].category='aux.water.v1';initial.equipment[0].slots[0].name='水浸报警';
  let directory=initial,rowVersion='1',revision='4';const saves=[],errors=[];
  const browser=await chromium.launch({executablePath:'/usr/bin/google-chrome',headless:true,args:['--no-sandbox']});
  try{
    const page=await browser.newPage({viewport:{width:1440,height:1100}});page.on('pageerror',e=>errors.push(e.message));
    await page.route('**/api/v1/equipment/draft**',async route=>{
      if(route.request().method()==='PUT'){
        const body=route.request().postDataJSON();assert.equal(body.expectedDirectoryRowVersion,rowVersion);assert.equal(body.expectedRevisionRowVersion,revision);
        saves.push(body);directory=body.directory;rowVersion=String(+rowVersion+1);revision=String(+revision+1);
        return route.fulfill({json:{schemaVersion:1,projectId:'template-project',revisionId:'draft',operationId:body.operationId,directoryRowVersion:rowVersion,revisionRowVersion:revision,contentSha256:'a'.repeat(64),replayed:false}});
      }
      return route.fulfill({json:{schemaVersion:1,projectId:'template-project',revisionId:'draft',revisionRowVersion:revision,rowVersion,directory}});
    });
    await page.goto(process.argv[2]);const editor=page.getByRole('region',{name:'设备模板版本与升级',exact:true});await editor.waitFor();
    await editor.getByRole('combobox',{name:'目标模板版本'}).selectOption('water:1');
    await editor.getByRole('combobox',{name:'水浸报警迁移极性'}).selectOption('false');
    await editor.getByRole('button',{name:'生成模板迁移预览',exact:true}).click();
    const apply=editor.getByRole('button',{name:'应用模板迁移到本地草稿',exact:true});assert.equal(await apply.isDisabled(),true);
    await editor.getByRole('checkbox',{name:'已核对角色、极性、必选槽及策略保持项'}).check();await apply.click();
    assert.equal(saves.length,0);await page.getByRole('button',{name:'保存设备草稿',exact:true}).click();
    await editor.getByText('水浸传感器 · 已锁定 v1',{exact:true}).waitFor();assert.equal(saves.length,1);
    const first=structuredClone(saves[0].directory.equipment[0]);
    await editor.getByRole('combobox',{name:'目标模板版本'}).selectOption('water:2');
    await editor.getByRole('button',{name:'生成模板迁移预览',exact:true}).click();
    // Any intervening equipment edit invalidates the frozen review before apply.
    await page.getByRole('textbox',{name:'说明',exact:true}).fill('新的资料说明');
    await editor.getByText('设备或授权上下文已变化，原迁移预览已失效，请重新生成。',{exact:true}).waitFor();
    assert.equal(await apply.count(),0);
    await editor.getByRole('button',{name:'生成模板迁移预览',exact:true}).click();
    await editor.screenshot({path:'/tmp/card-template-preview.png'});
    await editor.getByRole('checkbox',{name:'已核对角色、极性、必选槽及策略保持项'}).check();await apply.click();
    await page.getByRole('button',{name:'保存设备草稿',exact:true}).click();await editor.getByText('水浸传感器 · 已锁定 v2',{exact:true}).waitFor();
    assert.equal(saves.length,2);const upgraded=saves[1].directory.equipment[0];
    assert.equal(upgraded.cardTemplate.version,2);assert.equal(upgraded.cardTemplate.roles[0].activeValue,false);
    assert.deepEqual(upgraded.pointBindings,first.pointBindings);assert.deepEqual(upgraded.attributeValues,first.attributeValues);
    assert.equal(upgraded.attributeValues[0].value,'9007199254740993');assert.equal(upgraded.configurationStatus,'pending');
    await editor.getByRole('button',{name:'预览解除模板',exact:true}).click();await editor.getByRole('button',{name:'确认保留为手工设备',exact:true}).click();
    await page.getByRole('button',{name:'保存设备草稿',exact:true}).click();await editor.getByText('尚未记录模板版本；旧 v1 继续按固定角色文字显示。',{exact:true}).waitFor();
    assert.equal(saves.length,3);assert.equal(saves[2].directory.equipment[0].category,'environment');assert.equal(saves[2].directory.equipment[0].cardTemplate,undefined);
    assert.deepEqual(saves[2].directory.equipment[0].pointBindings,first.pointBindings);assert.deepEqual(errors,[]);
    console.log('PASS: official editor pin v1 / review invalidation / upgrade v2 / exact IDs and integer / draft-only apply / explicit release; controlled API only');
  }finally{await browser.close();}
})().catch(error=>{console.error(error);process.exit(1);});
