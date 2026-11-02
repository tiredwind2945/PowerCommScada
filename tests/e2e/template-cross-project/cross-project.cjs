'use strict';
// Supplemental real UI/API scenario; no business SQL and no response mocks.
const assert=require('node:assert/strict'),fs=require('node:fs'),path=require('node:path');
const {createHash,randomUUID}=require('node:crypto');
const sourceProjectId='default-project',sourceRevisionId='loop-revision',targetProjectId='template-reuse-target',targetRevisionId='template-reuse-target-v1';
const root=()=>process.env.POWERCOMM_TEMPLATE_CROSS_OUTPUT;
const write=(name,value)=>fs.writeFileSync(path.join(root(),name),JSON.stringify(value,null,2)+'\n',{mode:0o600});
async function read(context,origin,route){const response=await context.request.get(origin+route);assert.equal(response.status(),200,route+' '+await response.text());return response.json();}
const equipment=(context,origin,projectId,revisionId)=>read(context,origin,'/api/v1/equipment/'+(revisionId?'draft?':'published?')+new URLSearchParams({projectId,...(revisionId?{revisionId}:{})}));
async function libraryFor(page){const library=page.locator('#equipment-management-root').getByLabel('工程设备模板库',{exact:true});await library.waitFor();if(await library.getAttribute('open')===null)await library.locator('summary').click();return library;}
async function exportSource({page,context,origin}){
 const before=await equipment(context,origin,sourceProjectId,sourceRevisionId),device=before.directory.equipment.find(row=>row.code==='E1-QF');assert.ok(device?.projectTemplate);
 const version=before.directory.projectTemplates.versions.find(row=>row.templateId===device.projectTemplate.templateId&&row.versionId===device.projectTemplate.versionId);assert.ok(version);
 const library=await libraryFor(page);await library.getByRole('combobox',{name:'工程模板固定版本',exact:true}).selectOption(version.templateId+'/'+version.versionId);
 await library.getByRole('button',{name:'导出可复用定义',exact:true}).click();const text=await library.getByRole('textbox',{name:'工程模板定义JSON',exact:true}).inputValue(),bundle=JSON.parse(text);
 assert.deepEqual(Object.keys(bundle).sort(),['definition','kind','schemaVersion']);assert.equal(bundle.schemaVersion,1);assert.equal(bundle.kind,'equipment-template');assert.deepEqual(bundle.definition,version.definition);
 for(const key of ['projectId','equipmentId','pointBindings','attributeValues','nodeId','channelId','projectTemplate'])assert.equal(Object.hasOwn(bundle.definition,key),false);
 const after=await equipment(context,origin,sourceProjectId,sourceRevisionId);assert.deepEqual(after,before,'UI export is read-only');
 fs.writeFileSync(path.join(root(),'exported-template.json'),text,{mode:0o600,flag:'wx'});
 write('export-receipt.json',{sourceProjectId,sourceRevisionId,sourceTemplateId:version.templateId,versionId:version.versionId,definition:version.definition,exportedDefinitionSha256:createHash('sha256').update(text).digest('hex'),sourceDraft:before,sourceDraftAfter:after,sourceUnchanged:true,uiExport:true});
 await page.screenshot({path:path.join(root(),'source-template-export.png')});await library.getByRole('button',{name:'取消定义编辑',exact:true}).click();console.log('PASS: formal UI exports the original immutable definition without source edits');
}
async function openTarget(page,origin,until){
 await page.goto(origin+'/engineering');
 await until(async()=>{if(new URL(page.url()).pathname==='/workspaces'){const entry=page.locator('#workspace-list a[href="/engineering"]');if(await entry.count()===1)await entry.click();return false;}
  const revalidate=page.getByRole('button',{name:'重新核验并读取',exact:true});if(await revalidate.isVisible()){await revalidate.click();return false;}
  const details=page.getByRole('button',{name:'详细配置',exact:true});if(await details.isVisible()&&await details.isEnabled())await details.click();
  return page.locator('#project-select').isVisible();
 },Boolean,'formal engineering chooser and detailed project directory',30000);
 const projects=page.locator('#project-select');await projects.selectOption(targetProjectId);assert.equal(await projects.inputValue(),targetProjectId);
 await until(async()=>{const details=page.getByRole('button',{name:'详细配置',exact:true});if(await details.isVisible()&&await details.isEnabled())await details.click();return page.locator('#engineering-draft-revision').textContent();},value=>value===targetRevisionId,'target original initialized draft without creating another revision',30000);
 await page.locator('#engineering-nav-equipment').click();await until(()=>page.locator('#equipment-management-root').getByRole('button',{name:'新建站点',exact:true}).isEnabled(),Boolean,'target equipment editor is current and authorized');
 return {projectId:await projects.inputValue(),revisionId:await page.locator('#engineering-draft-revision').textContent(),workspacePath:new URL(page.url()).pathname};
}
async function verifyPublishedSource(context,origin,before,exported){
 // Once the original revision is published its draft endpoint is closed.
 // Compare the actual frozen runtime projection and the export-time pin;
 // never query/reopen a published revision as an editable draft.
 assert.deepEqual(exported.sourceDraftAfter,exported.sourceDraft,'UI export had no draft side effect');
 const original=exported.sourceDraft.directory.equipment.find(row=>row.code==='E1-QF');assert.ok(original);
 assert.equal(original.projectTemplate.templateId,exported.sourceTemplateId);assert.equal(original.projectTemplate.versionId,exported.versionId);
 const after=await equipment(context,origin,sourceProjectId);assert.equal(after.revisionId,sourceRevisionId);assert.deepEqual(after,before,'the published source remains unchanged across another project import/adoption');
 const current=after.directory.equipment.find(row=>row.equipmentId===original.equipmentId);assert.ok(current);
 const frozenFields=['equipmentId','name','category','code','stationId','areaId','attributeDefinitions','attributeValues','slots','pointBindings'];
 for(const field of frozenFields)assert.deepEqual(current[field],original[field],'published source keeps its original fixed-template '+field);
 return {after,pin:original.projectTemplate,frozenFields};
}
async function supplement({page,context,origin,until,control}){
 const evidence={schemaVersion:1,purpose:'installed-template-cross-project-supplement',complete:false,sourceProjectId,targetProjectId};
 try{
  const exported=JSON.parse(fs.readFileSync(path.join(root(),'export-receipt.json'),'utf8')),text=fs.readFileSync(path.join(root(),'exported-template.json'),'utf8');
  assert.notEqual(sourceProjectId,targetProjectId);assert.equal(createHash('sha256').update(text).digest('hex'),exported.exportedDefinitionSha256);
  evidence.sourceBefore=await equipment(context,origin,sourceProjectId);assert.equal(evidence.sourceBefore.revisionId,sourceRevisionId);
  const beforeWire=(await control('status')).commandFrames;assert.deepEqual(beforeWire,[]);
  const projects=await read(context,origin,'/api/v1/projects?limit=20'),target=projects.projects.find(row=>row.projectId===targetProjectId);assert.ok(target);assert.equal(target.status,'pending_activation');assert.ok(!target.activeRevisionId);
  const me=await read(context,origin,'/api/v1/auth/me'),operationId='template-reuse-init-'+randomUUID();
  evidence.initializeOperationId=operationId;write('supplement.json',evidence);
  const initialized=await context.request.post(origin+'/api/v1/engineering/initialize?'+new URLSearchParams({projectId:targetProjectId}),{headers:{Origin:origin,'X-CSRF-Token':me.csrfToken},data:{schemaVersion:'1',projectId:targetProjectId,revisionId:targetRevisionId,expectedProjectRowVersion:target.rowVersion,name:'模板跨工程复用隔离验收',scheme:'central',operationId}});
  // One initialization only. A failure preserves the original operation ID;
  // neither a second request nor another project/revision is synthesized.
  if(initialized.status()!==200){evidence.initializeUnknownLookup=await read(context,origin,'/api/v1/engineering/operation?'+new URLSearchParams({projectId:targetProjectId,operationId}));}
  assert.equal(initialized.status(),200,await initialized.text());evidence.initializeReceipt=await initialized.json();assert.equal(evidence.initializeReceipt.operationId,operationId);
  evidence.targetNavigation=await openTarget(page,origin,until);assert.equal(evidence.targetNavigation.projectId,targetProjectId);assert.equal(evidence.targetNavigation.revisionId,targetRevisionId);const panel=page.locator('#equipment-management-root'),initial=await equipment(context,origin,targetProjectId,targetRevisionId);
  assert.deepEqual(initial.directory.equipment,[]);assert.equal(initial.directory.projectTemplates,undefined);
  await panel.getByRole('button',{name:'新建站点',exact:true}).click();let fields=panel.locator('.pc-equipment-details > .pc-equipment-fields');await fields.getByLabel('名称',{exact:true}).fill('跨工程目标站');await fields.getByLabel('编码',{exact:true}).fill('TEMPLATE-REUSE-STATION');
  await panel.getByRole('button',{name:'新建设备',exact:true}).click();fields=panel.locator('.pc-equipment-details > .pc-equipment-fields');await fields.getByLabel('名称',{exact:true}).fill('跨工程待配设备');await fields.getByLabel('编码',{exact:true}).fill('TEMPLATE-REUSE-DEVICE');
  let library=await libraryFor(page);await library.getByRole('textbox',{name:'工程模板定义JSON',exact:true}).fill(text);await library.getByRole('button',{name:'校验并加入不可变版本到本地草稿',exact:true}).click();
  await library.getByText('不可变版本已加入本地目录；保存设备草稿后持久化，运行实例不会自动升级。',{exact:true}).waitFor();assert.deepEqual(await equipment(context,origin,targetProjectId,targetRevisionId),initial,'UI import remains local until explicit save');
  const save=async()=>{assert.equal(await page.locator('#project-select').inputValue(),targetProjectId);assert.equal(await page.locator('#engineering-draft-revision').textContent(),targetRevisionId);const sent=page.waitForRequest(request=>new URL(request.url()).pathname==='/api/v1/equipment/draft'&&request.method()==='PUT'),reply=page.waitForResponse(response=>new URL(response.url()).pathname==='/api/v1/equipment/draft'&&response.request().method()==='PUT');await panel.getByRole('button',{name:'保存设备草稿',exact:true}).click();const request=(await sent).postDataJSON();assert.equal(request.projectId,targetProjectId);assert.equal(request.revisionId,targetRevisionId);evidence.lastOperationId=request.operationId;write('supplement.json',evidence);const response=await reply;
   if(response.status()!==200)evidence.originalEquipmentOperation=await read(context,origin,'/api/v1/equipment/operations?'+new URLSearchParams({projectId:targetProjectId,revisionId:targetRevisionId,operationId:request.operationId}));
   assert.equal(response.status(),200,await response.text());const receipt=await response.json();assert.equal(receipt.operationId,request.operationId);assert.equal(receipt.projectId,targetProjectId);await until(()=>panel.getByRole('status').first().textContent(),value=>value.includes('已保存'),'target original explicit equipment save completed');return receipt;};
  evidence.importReceipt=await save();let stored=await equipment(context,origin,targetProjectId,targetRevisionId);assert.equal(stored.directory.projectTemplates.versions.length,1);
  const imported=stored.directory.projectTemplates.versions[0],device=stored.directory.equipment.find(row=>row.code==='TEMPLATE-REUSE-DEVICE');assert.ok(device);assert.equal(device.projectTemplate,undefined);assert.notEqual(imported.templateId,exported.sourceTemplateId);assert.equal(imported.versionId,exported.versionId);assert.deepEqual(imported.definition,exported.definition);
  library=await libraryFor(page);await library.getByRole('combobox',{name:'工程模板固定版本',exact:true}).selectOption(imported.templateId+'/'+imported.versionId);await library.getByRole('group',{name:'明确选择采用/升级目标（最多10台）',exact:true}).getByRole('checkbox',{name:'跨工程待配设备 · 手工/内置定义',exact:true}).check();await library.getByRole('checkbox',{name:'同步采用已绑定角色的普通告警/历史建议（新告警默认停用，已有历史保持）',exact:true}).uncheck();await library.getByRole('button',{name:'预览选定设备采用/升级',exact:true}).click();
  const preview=library.getByRole('region',{name:'工程模板采用固定预览',exact:true});await preview.waitFor();assert.equal(await preview.locator('tbody tr').count(),1);assert.deepEqual(await equipment(context,origin,targetProjectId,targetRevisionId),stored,'fixed adoption preview is read-only');await page.screenshot({path:path.join(root(),'target-fixed-adoption-preview.png')});await preview.getByRole('checkbox').check();await preview.getByRole('button',{name:'应用选定设备到本地草稿',exact:true}).click();assert.deepEqual(await equipment(context,origin,targetProjectId,targetRevisionId),stored,'local fixed adoption is not persistence');
  evidence.adoptReceipt=await save();stored=await equipment(context,origin,targetProjectId,targetRevisionId);const adopted=stored.directory.equipment.find(row=>row.equipmentId===device.equipmentId);assert.equal(adopted.projectTemplate.templateId,imported.templateId);assert.equal(adopted.projectTemplate.versionId,exported.versionId);assert.deepEqual(adopted.pointBindings,[]);assert.deepEqual(adopted.attributeValues,[]);assert.equal(adopted.configurationStatus,'pending');assert.ok(adopted.projectTemplate.slots.every(mapping=>mapping.slotId!==mapping.definitionId));assert.ok(adopted.projectTemplate.attributes.every(mapping=>mapping.attributeId!==mapping.definitionId));
  const points=await read(context,origin,'/api/v1/draft-points/list?'+new URLSearchParams({projectId:targetProjectId,revisionId:targetRevisionId})),alarms=await read(context,origin,'/api/v1/alarms/draft?'+new URLSearchParams({projectId:targetProjectId,revisionId:targetRevisionId}));assert.deepEqual(points.points,[]);assert.deepEqual(alarms.rules,[]);
  evidence.targetProject=(await read(context,origin,'/api/v1/projects?limit=20')).projects.find(row=>row.projectId===targetProjectId);assert.equal(evidence.targetProject.status,'pending_activation');assert.ok(!evidence.targetProject.activeRevisionId);
  evidence.targetInstallation=await read(context,origin,'/api/v2/equipment/scope-installation?'+new URLSearchParams({projectId:targetProjectId}));assert.equal(evidence.targetInstallation.runtimeReady,false);
  const sourceProof=await verifyPublishedSource(context,origin,evidence.sourceBefore,exported);evidence.sourceAfter=sourceProof.after;evidence.sourceFixedPin=sourceProof.pin;evidence.sourceFrozenFieldsVerified=sourceProof.frozenFields;evidence.exportDraftUnchanged=exported.sourceUnchanged;assert.deepEqual((await control('status')).commandFrames,beforeWire);
  Object.assign(evidence,{targetDirectory:stored,sourceTemplateId:exported.sourceTemplateId,targetTemplateId:imported.templateId,versionId:exported.versionId,exportedDefinitionSha256:exported.exportedDefinitionSha256,sourceUnchanged:true,draftOnly:true,noAutomaticActivation:true,controlFrames:0,complete:true,completedAt:new Date().toISOString()});write('supplement.json',evidence);await page.screenshot({path:path.join(root(),'target-fixed-adoption-saved.png')});console.log('PASS: exported source definition imported and explicitly pinned in another real project; source unchanged, target draft-only and zero controls');
 }catch(error){evidence.failure={message:error.message};write('supplement.json',evidence);await page.screenshot({path:path.join(root(),'supplement-failure.png'),fullPage:true}).catch(()=>{});throw error;}
}
module.exports={exportSource,supplement,testHelpers:{verifyPublishedSource}};
