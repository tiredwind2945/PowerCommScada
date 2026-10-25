import test from 'node:test';
import assert from 'node:assert/strict';
import {createRequire} from 'node:module';
import {mkdtemp,rm,writeFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {basename,join} from 'node:path';
import {pathToFileURL} from 'node:url';
import React from 'react';
import {renderToStaticMarkup} from 'react-dom/server';
import {build} from 'esbuild';
const require=createRequire(import.meta.url);
const compiled=await build({entryPoints:[new URL('../workspaces/engineering/EquipmentWorkspace.jsx',import.meta.url).pathname,...['EquipmentRuntime','EquipmentUI'].map(name=>new URL(`../features/equipment/${name}.jsx`,import.meta.url).pathname),...['MonitoringEditor','MonitoringChecks','MonitoringImport'].map(name=>new URL(`../features/auxiliary/${name}.jsx`,import.meta.url).pathname)],outdir:'unused-equipment-render',bundle:true,write:false,define:{'import.meta.glob':'auxiliaryTestGlob'},banner:{js:'const auxiliaryTestGlob=()=>({});'},format:'esm',platform:'node',logLevel:'silent',loader:{'.css':'empty','.svg':'text'},plugins:[{name:'shared-react',setup(builder){builder.onResolve({filter:/^react(?:-dom)?(?:\/.*)?$/},args=>({path:pathToFileURL(require.resolve(args.path)).href,external:true}));}}]});
const temporary=await mkdtemp(join(tmpdir(),'powercomm-equipment-render-'));
let EquipmentWorkspace,EquipmentRuntime,EquipmentProjectPicker,EquipmentUnknownSave,MonitoringEditor,MonitoringRoleChecks,MonitoringDirectoryChecks,MonitoringImport;
try{
  for(const output of compiled.outputFiles.filter(file=>file.path.endsWith('.js')))await writeFile(join(temporary,basename(output.path).replace(/\.js$/,'.mjs')),output.text);
  ({MonitoringImport}=await import(pathToFileURL(join(temporary,'MonitoringImport.mjs')).href));
  ({MonitoringRoleChecks,MonitoringDirectoryChecks}=await import(pathToFileURL(join(temporary,'MonitoringChecks.mjs')).href));
  ({MonitoringEditor}=await import(pathToFileURL(join(temporary,'MonitoringEditor.mjs')).href));
  ({EquipmentWorkspace}=await import(pathToFileURL(join(temporary,'EquipmentWorkspace.mjs')).href));
  ({EquipmentRuntime}=await import(pathToFileURL(join(temporary,'EquipmentRuntime.mjs')).href));
  ({EquipmentProjectPicker,EquipmentUnknownSave}=await import(pathToFileURL(join(temporary,'EquipmentUI.mjs')).href));
}finally{await rm(temporary,{recursive:true,force:true});}
const render=(Component,props)=>renderToStaticMarkup(React.createElement(Component,props));
test('first runtime entry offers an accessible project picker without an acquisition or engineering selection',()=>{
  const markup=render(EquipmentRuntime,{context:{visible:true,epoch:1}});
  assert.match(markup,/aria-label="选择设备工程"/);assert.match(markup,/>选择工程<\/option>/);assert.match(markup,/选择工程后浏览已发布设备/);
  assert.doesNotMatch(markup,/设备整体正常|控制命令|额定电流/);
});
test('project paging uses granted names and bounded navigation instead of entering stable IDs',()=>{
  const markup=render(EquipmentProjectPicker,{projects:{projects:[{projectId:'p1',name:'示范站工程'}],nextAfterProjectId:'p1'},projectId:'',projectName:'',busy:false,visible:true,after:'',trail:[],onChoose:()=>{},onPrevious:()=>{},onNext:()=>{}});
  assert.match(markup,/<option value="p1">示范站工程<\/option>/);assert.match(markup,/aria-label="上一页设备工程" disabled/);assert.match(markup,/aria-label="下一页设备工程"/);
});
test('unknown save renders the original operation lookup and no resend or new operation action',()=>{
  const markup=render(EquipmentUnknownSave,{operationId:'operation-original',busy:false,onVerify:()=>{}});
  assert.match(markup,/operation-original/);assert.match(markup,/查询原保存操作/);assert.doesNotMatch(markup,/重新保存|重发|新操作|type="submit"/);
});
test('editor starts with explicit draft scope and does not manufacture a running device',()=>{
  const markup=render(EquipmentWorkspace,{context:{visible:true,editable:true,projectId:'p1',revisionId:'draft-1'}});
  assert.match(markup,/站点与设备草稿/);assert.match(markup,/保存设备草稿/);assert.match(markup,/选择工程草稿后/);assert.doesNotMatch(markup,/当前有效|设备整体正常/);
});

test('an editor epoch reset restores only the same actor scope pending receipt lookup',()=>{
  const existing=Object.getOwnPropertyDescriptor(globalThis,'sessionStorage');
  const reference={projectId:'p1',revisionId:'draft-1',actorUserId:'user-1',operationId:'operation-original'};
  const key='powercomm.equipment.pending:'+JSON.stringify(['user-1','p1','draft-1']);
  Object.defineProperty(globalThis,'sessionStorage',{configurable:true,value:{getItem:input=>input===key?JSON.stringify(reference):null}});
  try{
    const markup=render(EquipmentWorkspace,{context:{visible:true,editable:true,epoch:2,projectId:'p1',revisionId:'draft-1',actorUserId:'user-1'}});
    assert.match(markup,/operation-original/);assert.match(markup,/查询原保存操作/);assert.doesNotMatch(markup,/新建站点|额定电流|password|csrfToken/);
    const other=render(EquipmentWorkspace,{context:{visible:true,editable:true,epoch:3,projectId:'p1',revisionId:'draft-1',actorUserId:'other'}});
    assert.doesNotMatch(other,/operation-original|查询原保存操作/);
  }finally{if(existing)Object.defineProperty(globalThis,'sessionStorage',existing);else delete globalThis.sessionStorage;}
});

test('specialized editor exposes invalid references for explicit repair without deleting original slots',()=>{
 const m={schemaVersion:1,profileId:'fireDevice',controllerEquipmentId:'old-controller',circuit:'L',zoneAreaId:'old-zone',externalSystemId:'',externalObjectId:'',relatedEquipmentIds:['old-camera'],signals:[]};
 const e={equipmentId:'detector',stationId:'s',areaId:'',name:'烟感',category:'fire',code:'',description:'',configurationStatus:'pending',attributeDefinitions:[],attributeValues:[],slots:[],pointBindings:[],auxiliaryMonitoring:m};
 const directory={schemaVersion:1,projectId:'p',stations:[{stationId:'s',name:'站',code:'',description:''}],areas:[],equipment:[e]};
 const html=render(MonitoringEditor,{device:e,directory,editable:true,onChange:()=>{}});
 assert.match(html,/原主机无效/);assert.match(html,/old-controller/);assert.match(html,/原区域无效/);assert.match(html,/old-zone/);assert.match(html,/原关联不可用/);assert.match(html,/old-camera/);assert.match(html,/取消勾选可移除/);
 assert.doesNotMatch(html,/data-action=|开门按钮|video src=/);
});


test('specialized checks preserve inverse polarity and escaped source metadata without inventing a live state',()=>{
  const role={id:'fire',label:'火警',required:true,types:['single_point'],units:[''],configured:true,activeValue:false,on:'火警',off:'无火警',slotId:'slot',pointId:'point',point:{name:'<img src=x>',type:'single_point',unit:''},source:{channelId:'channel',nodeId:'node',bindingId:'input',ioa:42,typeId:1},status:'checked',findings:[]};
  const html=render(MonitoringRoleChecks,{report:{issues:[],roles:[role]}});
  assert.match(html,/火警 = false；无火警 = true/);assert.match(html,/IOA 42/);assert.match(html,/&lt;img/);assert.doesNotMatch(html,/<img|当前有效|设备正常|remoteAddress|password/);
});
test('project specialized checklist starts with incomplete evidence and accessible repair links',()=>{
  const report={device:{equipmentId:'detector',stationId:'station',name:'同名烟感',configurationStatus:'pending'},profile:{label:'消防末端'},status:'unverified',issues:[],roles:[{label:'火警',status:'unverified',findings:[{message:'绑定点尚未读取核验'}]}]};
  const html=render(MonitoringDirectoryChecks,{reports:[report],directory:{stations:[{stationId:'station',name:'测试站'}]},busy:false,canCheck:true,evidence:null,onCheck:()=>{},onOpen:()=>{}});
  assert.match(html,/尚未完成可读点表与通道表的同版本核验/);assert.match(html,/aria-label="查看同名烟感核对详情 · detector"/);assert.match(html,/每页10台/);assert.match(html,/实际|现场验收/);
});


test('monitoring import is an explicit local preview action and cannot be applied without current evidence',()=>{
  const directory={schemaVersion:1,projectId:'p',stations:[],areas:[],equipment:[]};
  const html=render(MonitoringImport,{directory,evidence:null,editable:true,scopeKey:'p:d',onApply:()=>{}});
  assert.match(html,/批量导入专用监视接入清单/);assert.match(html,/已有槽改绑或解绑将整批拒绝/);assert.match(html,/disabled="">预览接入清单差异/);assert.doesNotMatch(html,/应用这|已发布|自动保存/);
});
