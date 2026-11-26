import test from 'node:test';
import assert from 'node:assert/strict';
import React from 'react';
import {renderToStaticMarkup} from 'react-dom/server';
import {build} from 'esbuild';
import {createRequire} from 'node:module';
import {mkdtemp,writeFile,rm} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {join,basename} from 'node:path';
import {pathToFileURL} from 'node:url';
import {publicationDeniedMessage} from '../features/project/publication-recovery.mjs';
const require=createRequire(import.meta.url);
const output=await build({entryPoints:['web/workspaces/engineering/ProjectSetup.jsx','web/workspaces/engineering/PublishedConfiguration.jsx','web/workspaces/engineering/AcquisitionChannels.jsx','web/features/points/CompactPointEditor.jsx','web/shared/ui/TablePagination.jsx'].map(p=>new URL('../../'+p,import.meta.url).pathname),bundle:true,write:false,define:{'import.meta.glob':'testAssets'},banner:{js:'const testAssets=()=>({});'},outdir:'unused',format:'esm',platform:'node',loader:{'.css':'empty','.svg':'text','.html':'text','.png':'dataurl'},logLevel:'silent',plugins:[{name:'react',setup(b){b.onResolve({filter:/^react(?:-dom)?(?:\/.*)?$/},args=>({path:pathToFileURL(require.resolve(args.path)).href,external:true}));}}]});
const dir=await mkdtemp(join(tmpdir(),'setup-business-'));let ProjectSetup,PublishedConfigurationContent,AcquisitionChannels,CompactPointEditor,TablePagination;
try{for(const f of output.outputFiles)await writeFile(join(dir,basename(f.path).replace(/\.js$/,'.mjs')),f.text);({ProjectSetup}=await import(pathToFileURL(join(dir,'ProjectSetup.mjs'))));({PublishedConfigurationContent}=await import(pathToFileURL(join(dir,'PublishedConfiguration.mjs'))));({AcquisitionChannels}=await import(pathToFileURL(join(dir,'AcquisitionChannels.mjs'))));({CompactPointEditor}=await import(pathToFileURL(join(dir,'CompactPointEditor.mjs'))));({TablePagination}=await import(pathToFileURL(join(dir,'TablePagination.mjs'))));}finally{await rm(dir,{recursive:true,force:true});}
const render=(Component,props)=>renderToStaticMarkup(React.createElement(Component,props));
test('forward backup entry supports an empty project and a saved draft',()=>{
 const empty=render(ProjectSetup,{context:{business:'forward',visible:true,project:{projectId:'p',name:'新工程',status:'pending_activation',rowVersion:'1'},drafts:[]}});
 assert.match(empty,/导入配置/);
 const draft=render(ProjectSetup,{context:{business:'forward',visible:true,revisionId:'draft',project:{projectId:'p',name:'工程',status:'pending_activation'}}});
 assert.match(draft,/配置备份与导入/);
 assert.match(draft,/ps-channel-toolbar-actions[^]*配置备份与导入[^]*批量导入/);
 const published=render(ProjectSetup,{context:{business:'forward',visible:true,project:{projectId:'p',name:'工程',status:'active',activeRevisionId:'published'}}});
 assert.match(published,/配置备份与导入/);
 const choices=render(ProjectSetup,{context:{business:'forward',visible:true,project:{projectId:'p',name:'工程',status:'active',activeRevisionId:'published'},drafts:[{revisionId:'draft-1',revisionNumber:1},{revisionId:'draft-2',revisionNumber:2}]}});
 assert.match(choices,/配置备份与导入/);
 const auxiliary=render(ProjectSetup,{context:{business:'auxiliary',visible:true,revisionId:'draft',project:{projectId:'p',name:'工程',status:'pending_activation'}}});
 assert.doesNotMatch(auxiliary,/配置备份与导入/);
});
test('forward setup starts in the selected business without choices, CAD or other business labels',()=>{
 const html=render(ProjectSetup,{context:{business:'forward',visible:true,revisionId:'draft',onRuntime:()=>{},project:{projectId:'p',name:'采集工程',status:'active',activeRevisionId:'published'}}});
 assert.doesNotMatch(html,/<h1>采集配置<\/h1>|填写点表和采集地址|转发可在采集运行后单独配置/);assert.match(html,/点表/);assert.doesNotMatch(html,/>保存草稿<\/button>/);assert.match(html,/>保存并生效<\/button>/);assert.doesNotMatch(html,/进入转发配置/);
 assert.doesNotMatch(html,/转发协议|接收端 IP 地址|本机监听 IP/);
 assert.match(html,/还没有采集通道/);assert.match(html,/添加采集通道/);
 assert.match(html,/aria-label="采集通道"/);assert.doesNotMatch(html,/转发区域/);
 assert.match(html,/添加采集通道/);assert.doesNotMatch(html,/添加转发目标/);
 assert.doesNotMatch(html,/aria-label="采集来源 1"|aria-label="转发目标 1"/);
 assert.doesNotMatch(html,/为此装置追加点表/);
 assert.match(html,/批量导入/);assert.doesNotMatch(html,/批量采集|当前采集装置/);
 assert.doesNotMatch(html,/更多采集装置|管理采集装置/);
  assert.doesNotMatch(html,/选择业务类型|更换业务类型|辅控系统|集控系统|CAD 文件|ps-cad|监视画面/);
  assert.doesNotMatch(html,/存储历史数据/);
  assert.doesNotMatch(html,/本业务只提供实时数据/);
  assert.doesNotMatch(html,/历史库及相关功能不启用/);
  assert.doesNotMatch(html,/ps-footer/);
  assert.doesNotMatch(html,/重新读取已保存资料|查看实时数据/);
  const published=render(ProjectSetup,{context:{business:'forward',visible:true,singlePage:true,onRuntime:()=>{},project:{projectId:'p',name:'采集工程',status:'active',activeRevisionId:'published'}}});
  assert.doesNotMatch(published,/查看实时数据/);
  assert.match(published,/修改工程配置/);
});
test('an unresolved publication explains why setup is locked and offers task review',()=>{
 const html=render(ProjectSetup,{context:{business:'forward',visible:true,locked:true,publicationRecovery:{publicationId:'previous-task',phase:'unknown',message:'节点实际配置尚未确认，修改和发布暂时不可用。',status:'实际状态未知'},project:{projectId:'p',name:'采集工程',status:'pending_activation'}}});
 assert.match(html,/原发布任务状态/);assert.match(html,/修改和发布暂时不可用/);
 assert.match(html,/<button type="button" class="eg-button primary" disabled="">.*添加采集通道<\/button>/);
 assert.match(html,/<button type="button">查看发布进度<\/button>/);
  assert.match(html,/disabled=""[^>]*>保存并生效/);
  assert.doesNotMatch(html,/存储历史数据/);
});
test('publication permission denial leaves configuration editing available and offers permission recheck',()=>{
 const html=render(ProjectSetup,{context:{business:'forward',visible:true,publicationDenied:true,publicationRecovery:{phase:'read_denied',message:publicationDeniedMessage},project:{projectId:'p',name:'采集工程',status:'pending_activation'}}});
 assert.match(html,/<button type="button" class="eg-button primary">.*添加采集通道<\/button>/);
 assert.match(html,/仍可按已有权限编辑配置/);
 assert.match(html,/<button type="button">重新核验发布权限<\/button>/);
 assert.match(html,/disabled=""[^>]*>保存并生效/);
});
test('central setup explains the shared draft workflow without a second business selection',()=>{
 const html=render(ProjectSetup,{context:{business:'central',visible:true,project:{projectId:'p',name:'集控工程',status:'pending_activation'}}});
 assert.doesNotMatch(html,/配置采集、转发和一次接线图|配置工程资料/);
 assert.match(html,/还没有采集通道/);
 assert.match(html,/<button type="button" class="eg-button primary">.*添加采集通道<\/button>/);
 assert.doesNotMatch(html,/aria-label="采集来源 1"/);
 assert.doesNotMatch(html,/大批量点表检查与候选提交|ps-central-batch|分批检查/);
 assert.doesNotMatch(html,/CAD|DXF|DWG|ps-cad|ps-central-drawings/);
 assert.doesNotMatch(html,/通道参数与点表映射|<label>通道名称<input|<label>采集协议<select><option/);
 assert.doesNotMatch(html,/>保存草稿<\/button>/);
 assert.match(html,/>保存并生效<\/button>/);
 assert.doesNotMatch(html,/选择业务类型|更换业务类型/);
});
test('every business draft exposes shared point maintenance within acquisition setup',()=>{
 for(const business of ['forward','auxiliary','central']){
 const html=render(ProjectSetup,{context:{business,visible:true,revisionId:'draft',project:{projectId:'p',name:'工程',status:'active',activeRevisionId:'published'}}});
 assert.match(html,/aria-label="采集配置内容"/);
 assert.match(html,/>采集点维护<\/button>/);
 assert.match(html,/aria-label="高级配置"/);
 assert.doesNotMatch(html,/>状态含义预设<\/button>/);
 assert.doesNotMatch(html,/设置状态含义预设|engineering-state-defaults-action/);
 assert.doesNotMatch(html,/aria-label="采集点维护"/);
 }
});
test('legacy unspecified business retains selection while forward published overview excludes auxiliary modules',()=>{
 const html=render(ProjectSetup,{context:{visible:true,project:{projectId:'p',name:'工程',status:'pending_activation'}}});
 assert.match(html,/选择业务类型/);assert.match(html,/辅控系统/);
 const published=render(PublishedConfigurationContent,{business:'forward',data:{channels:[],points:[]}});
 assert.match(published,/查看采集配置与点表/);assert.doesNotMatch(published,/辅控模块|查看站点与设备/);
});

test('three businesses default to the same acquisition surface and auxiliary modelling is explicit',()=>{
 for(const business of ['forward','auxiliary','central']){
  const html=render(ProjectSetup,{context:{business,visible:true,project:{projectId:'p',name:'工程',status:'pending_activation'}}});
  assert.match(html,/aria-label="采集配置"/);assert.match(html,/还没有采集通道/);
  assert.doesNotMatch(html,/辅控工程快捷设置|选择 CAD 或 PDF 图纸/);
  assert.doesNotMatch(html,/资料辅助建模/);
  assert.match(html,/aria-label="高级配置"/);
 }
 const extension=render(ProjectSetup,{context:{business:'auxiliary',auxiliarySetup:true,visible:true,project:{projectId:'p',name:'工程',status:'pending_activation'}}});
 assert.match(extension,/辅控工程快捷设置/);
});

test('auxiliary specialist settings do not add tabs to the shared acquisition page',()=>{
 const context={business:'auxiliary',visible:true,revisionId:'draft',project:{projectId:'p',name:'工程',status:'active'}};
 assert.doesNotMatch(render(ProjectSetup,{context:{...context,canOpenEquipment:true}}),/>设备与点位绑定<\/button>/);
 assert.doesNotMatch(render(ProjectSetup,{context}),/>设备与点位绑定<\/button>/);
 assert.match(render(ProjectSetup,{context:{...context,canOpenEquipment:true,locked:true}}),/aria-label="高级配置" disabled/);
});


test('channel table has a single add action, labelled row operations and visible connection defaults',()=>{
 const html=render(AcquisitionChannels,{sources:[{channelId:'channel-1',name:'装置一',protocolId:'iec104',remoteAddress:'192.0.2.10',port:2404,commonAddress:1,files:[{name:'点表.csv'}]}],limit:100,sourceRef(){}});
 assert.equal((html.match(/>添加采集通道<\/button>/g)||[]).length,1);
 assert.match(html,/<table/);assert.match(html,/scope="col"/);assert.match(html,/aria-label="编辑装置一"/);assert.match(html,/aria-label="移除装置一"/);
 assert.match(html,/2404/);assert.match(html,/公共地址/);assert.doesNotMatch(html,/重命名|展开|收起/);
});
test('compact point entry uses channel names and exposes the default TI without requiring a second selection',()=>{
 const value={id:'point-new',name:'',type:'single_point',unit:'',inputs:[{bindingId:'binding-new',channelId:'channel-1',ioa:'',typeId:1,enabled:true}],historyPolicy:null};
 const props={value,editing:false,canSave:true,channelOptions:[{id:'channel-1',name:'装置一'}]};
 const fixed=render(CompactPointEditor,{...props,fixedChannelId:'channel-1'});
 assert.match(fixed,/ps-point-channel-context">装置一/);assert.doesNotMatch(fixed,/channel-1|所属通道|高级版本核验/);
 assert.match(fixed,/点名称/);assert.match(fixed,/采集地址（IOA）/);assert.match(fixed,/TI 1/);assert.doesNotMatch(fixed,/单位（选填）/);
 const all=render(CompactPointEditor,{...props,channelOptions:[...props.channelOptions,{id:'channel-2',name:'装置二'}]});assert.match(all,/<option value="channel-1" selected="">装置一<\/option>/);
 const analog=render(CompactPointEditor,{...props,value:{...value,type:'analog',inputs:[{...value.inputs[0],typeId:13}]}});assert.match(analog,/单位（选填）/);assert.match(analog,/TI 13/);
});


test('table pagination exposes total, first/previous/next/last, page size and a labelled quick jump',()=>{
 const html=render(TablePagination,{pageNumber:200,pageSize:50,totalCount:10000,totalPages:200,onPageSize:()=>{}});
 assert.match(html,/共 10,000 点/);assert.match(html,/9,951–10,000/);assert.match(html,/每页条数/);assert.match(html,/跳转页码/);
 for(const label of ['首页','上一页','下一页','末页'])assert.match(html,new RegExp('aria-label="'+label+'"'));
 assert.match(html,/aria-label="末页"[^>]*disabled/);assert.doesNotMatch(html,/aria-label="上一页"[^>]*disabled/);
 const empty=render(TablePagination,{pageNumber:1,pageSize:50,totalCount:0,totalPages:1});assert.match(empty,/共 0 点/);assert.match(empty,/aria-label="跳转页码"[^>]*disabled/);
});


test('single-project acquisition shares one save-and-apply action across all businesses',()=>{
 for(const [business,localForward] of [['forward',true],['forward',false],['auxiliary',false],['central',false]]){
  const html=render(ProjectSetup,{context:{business,localForward,visible:true,revisionId:'draft',project:{projectId:'p',name:'工程名称不应成为页面标题',status:'active',activeRevisionId:'published'}}});
  assert.doesNotMatch(html,/工程名称不应成为页面标题|ps-project-name|选择工程/);
  assert.doesNotMatch(html,/>保存草稿<\/button>|>检查与发布<\/button>/);assert.equal((html.match(/>保存并生效<\/button>/g)||[]).length,1);
 }
});
