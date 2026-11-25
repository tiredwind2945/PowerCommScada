import {normalizeLightingScene,lightingSceneSummary,renderLightingSceneFields,validateLightingScene} from './lighting-scenes.mjs';
import {CONFIG_SECTIONS,CONFIG_STORAGE_KEY,cloneReview,createReviewProject,validateReviewRecord,evaluateReviewCondition} from './configuration-model.mjs';

export function createConfigurationWorkbench({root,window,listen,getContext,renderHost,closeOverlay,notify,modal,openDisplaySettings,openPosition,beforeOpen,onTryLightingScene,esc,icon}){
 const views=new Map(),saved=new Map();
 let active=false,section='alarms',selected='',search='',scope={},pane='判定规则',errors=[],returnHash='overview';
 const sectionInfo=()=>CONFIG_SECTIONS.find(item=>item.id===section);
 const context=()=>getContext();
 function load(){
  const ctx=context();
  if(views.has(ctx.siteId))return views.get(ctx.siteId);
  const baseline=createReviewProject(ctx.devices);let project=cloneReview(baseline);
  try{
   const stored=JSON.parse(window.localStorage.getItem(CONFIG_STORAGE_KEY)||'null');
   const candidate=stored?.schemaVersion===1?stored.projects?.[ctx.siteId]:null;
   if(candidate&&Number.isInteger(candidate.draftRevision)&&candidate.draftRevision>0){
    project.draftRevision=candidate.draftRevision;project.savedAt=typeof candidate.savedAt==='string'?candidate.savedAt:null;
    for(const item of CONFIG_SECTIONS.filter(item=>item.id!=='project')){
     if(Array.isArray(candidate[item.id])&&candidate[item.id].length<=200)project[item.id]=candidate[item.id].filter(record=>record&&typeof record.id==='string'&&record.id.length<100).map(record=>item.id==='lightingScenes'?normalizeLightingScene(record):Object.fromEntries(Object.entries(record).filter(([key,value])=>/^[a-zA-Z][a-zA-Z0-9]*$/.test(key)&&['string','number','boolean'].includes(typeof value))));
    }
   }
  }catch{}
  const view={project,baseline,dirty:false,removed:null};views.set(ctx.siteId,view);saved.set(ctx.siteId,JSON.stringify(project));return view;
 }
 function records(){return load().project[section]||[];}
 const device=id=>context().devices.find(item=>item.id===id);
 const deviceName=id=>device(id)?.name||'设备未配置';
 function visibleRecords(){return records().filter(record=>(!scope.deviceId||record.deviceId===scope.deviceId||record.targetId===scope.deviceId||section==='lightingScenes'&&record.targets?.some(target=>target.deviceId===scope.deviceId))&&(!scope.type||record.type===scope.type||section==='lightingScenes'&&scope.type==='light')&&(!search||`${record.name} ${record.deviceId?deviceName(record.deviceId):''}`.toLowerCase().includes(search.toLowerCase())));}
 function currentRecord(){const list=visibleRecords();return list.find(record=>record.id===selected)||list[0];}
 function routeHash(){const params=new URLSearchParams();if(scope.deviceId)params.set('device',scope.deviceId);if(scope.type)params.set('type',scope.type);return `/${sectionInfo().workspace}/${section}${params.size?'?'+params:''}`;}
 function focusHeading(){root.querySelector('.cfg-heading h1')?.focus({preventScroll:true});}
 function open(id='alarms',nextScope={}){
  if(!CONFIG_SECTIONS.some(item=>item.id===id))return;
  beforeOpen?.();
  if(!active)returnHash=window.location.hash.slice(1)||'overview';
  active=true;section=id;scope=nextScope;selected='';search='';pane='判定规则';errors=[];load();closeOverlay();
  window.location.hash=routeHash();renderHost();focusHeading();
 }
 function close(){if(!active){closeOverlay();return;}active=false;closeOverlay();window.location.hash=returnHash.startsWith('/')?'overview':returnHash;renderHost();}
 function restoreHash(redraw=true){
  const match=window.location.hash.slice(1).match(/^\/(engineering|ops)\/([A-Za-z]+)(?:\?(.*))?$/);
  if(!match){if(active){active=false;if(redraw)renderHost();}return;}
  if(!CONFIG_SECTIONS.some(item=>item.id===match[2]&&item.workspace===match[1]))return;
  const params=new URLSearchParams(match[3]||'');active=true;section=match[2];scope={deviceId:params.get('device')||'',type:params.get('type')||''};search='';errors=[];load();if(redraw)renderHost();
 }
 function markDirty(record){
  if(record)record.edited=true;load().dirty=JSON.stringify(load().project)!==saved.get(context().siteId);
  const label=root.querySelector('[data-config-dirty]');if(label){label.textContent=load().dirty?'有未保存更改':load().project.savedAt?'已保存至本机':'示例草稿';label.classList.toggle('is-dirty',load().dirty);}
 }
 function options(values,value){return values.map(item=>{const [id,label]=Array.isArray(item)?item:[item,item];return `<option value="${esc(id)}" ${String(id)===String(value)?'selected':''}>${esc(label)}</option>`;}).join('');}
 function field(record,key,label,{type='text',values,hint,min,max,wide=false,disabled=false}={}){
  const value=record[key]??'',attrs=`name="${key}" data-review-field="${key}" ${disabled?'disabled':''}`;
  const input=type==='textarea'?`<textarea ${attrs} rows="3" maxlength="600">${esc(value)}</textarea>`:values?`<select ${attrs}>${options(values,value)}</select>`:type==='checkbox'?`<label class="cfg-check"><input type="checkbox" ${attrs} ${value?'checked':''}>${esc(hint||label)}</label>`:`<input ${attrs} type="${type}" value="${esc(value)}" ${type==='text'?'maxlength="80"':''} ${min!==undefined?`min="${min}"`:''} ${max!==undefined?`max="${max}"`:''} ${type==='number'?'step="any"':''}>`;
  return `<div class="cfg-field ${wide?'is-wide':''}">${type!=='checkbox'?`<label for="cfg-${key}">${esc(label)}</label>`:''}${input.replace(attrs,`id="cfg-${key}" ${attrs}`)}${hint&&type!=='checkbox'?`<small>${esc(hint)}</small>`:''}</div>`;
 }
 function deviceChoices(types){return context().devices.filter(item=>types.includes(item.type)).map(item=>[item.id,`${item.name} · ${item.floor}F ${item.room}`]);}
 function deviceField(record,types,key='deviceId',label='关联设备'){return field(record,key,label,{values:[['','请选择设备'],...deviceChoices(types)],wide:true});}
 function nameField(record){return field(record,'name','名称',{wide:true});}
 function boolField(record){return field(record,'enabled','启用意图',{type:'checkbox',hint:section==='accessGrants'?'授权意图（草稿，不会签发凭证）':sectionInfo().workspace==='ops'?'计划启用（草稿，提交前不会执行）':'计划启用（草稿，发布前不会执行）',wide:true});}
 const dayChoices=['每天','工作日','周末'];
 function editorFields(record){
  const f=(key,label,opts)=>field(record,key,label,opts),basic=nameField(record);
  if(section==='lightingScenes')return renderLightingSceneFields(record,context().devices,{esc,icon});
  if(section==='alarms')return pane==='判定规则'?basic+deviceField(record,['sensor'])+f('metric','量测类型',{values:[['temperature','温度 / ℃'],['humidity','湿度 / %']]})+f('severity','告警等级',{values:['一般','严重','危急']})+f('upper','上限',{type:'number'})+f('lower','下限',{type:'number'})+f('deadband','恢复回差',{type:'number',min:0})+f('delay','判定延时 / 秒',{type:'number',min:0,max:3600})+boolField(record):basic+f('notification','提醒方式',{values:['站内提醒','只记录，不提醒'],wide:true})+f('maintenance','检修抑制方式',{values:['有期限的人工检修抑制','不允许检修抑制'],wide:true})+f('note','处置说明',{type:'textarea',wide:true,hint:'确认、搁置和检修属于运行操作；提醒配置不代替告警判定。'});
  if(section==='linkages')return basic+deviceField(record,['sensor'],'deviceId','触发量测设备')+f('metric','触发量测',{values:[['temperature','温度 / ℃'],['humidity','湿度 / %']]})+f('operator','比较关系',{values:['≥','≤']})+f('threshold','触发阈值',{type:'number'})+f('delay','持续时间 / 秒',{type:'number',min:0,max:3600})+deviceField(record,['fan','air','light','pump'],'targetId','动作设备')+f('action','设备动作',{values:device(record.targetId)?.type==='light'?['开启','关闭']:['启动','停止']})+f('failure','动作失败处理',{values:['停止后续动作并提示'],wide:true})+f('unknown','数据未知时',{values:['不执行并提示'],wide:true})+boolField(record);
  if(section==='equipment'){
   const isLight=record.type==='light',startScene=isLight&&record.startSceneId,endScene=isLight&&record.endSceneId;
   const scenes=[['','使用单回路动作'],...load().project.lightingScenes.map(scene=>[scene.id,scene.name])];
   return basic+f('type','设备类型',{values:[['air','空调'],['light','照明'],['fan','通风'],['pump','排水'],['dehumidifier','除湿'],['heater','采暖']].filter(([type])=>context().devices.some(device=>device.type===type))})+f('days','执行日期',{values:dayChoices})+
    ((!startScene||!endScene)?deviceField(record,[record.type],'deviceId',startScene||endScene?'单回路动作设备':'关联设备'):'')+f('start','开始时间',{type:'time'})+f('end','结束时间',{type:'time'})+f('crossDay','跨日',{type:'checkbox',hint:'结束时间为次日'})+f('priority','策略优先级',{type:'number',min:1,max:100})+
    (isLight?f('startSceneId','开始执行场景',{values:scenes,hint:'引用场景中的逐回路动作；留空使用单回路动作。'})+f('endSceneId','结束执行场景',{values:scenes,hint:'计划引用保存于草稿，定时执行尚未接入。'}):'')+
    (!startScene?f('startAction','开始动作',{values:isLight?['开启','关闭']:['启动','停止']}):'')+(!endScene?f('endAction','结束动作',{values:isLight?['关闭','恢复原自动策略']:['停止','恢复原自动策略']}):'')+boolField(record);
  }
  if(section==='security')return basic+deviceField(record,['door'])+f('zone','所属防区',{wide:true})+f('accessWindow','通行时段模板',{values:['工作日 08:00–18:00','每天 08:00–18:00','按专项授权时段'],wide:true})+f('armTime','计划布防时间',{type:'time'})+f('disarmTime','计划撤防时间',{type:'time'})+f('timeout','门开超时 / 秒',{type:'number',min:1,max:86400})+f('alarmResponse','异常处置',{values:['关联视频核实并提示','仅记录并提示']})+boolField(record);
  if(section==='inspectionTemplates')return basic+f('scope','巡检范围',{wide:true})+f('items','检查项目',{type:'textarea',wide:true})+f('criterion','判据与异常处理',{type:'textarea',wide:true});
  if(section==='reportTemplates')return basic+f('period','报表周期',{values:['日报','周报','月报']})+f('aggregation','统计维度',{values:['按站点与区域汇总','按设备类型汇总']})+f('metrics','统计指标',{type:'textarea',wide:true})+f('quality','缺数与质量口径',{values:['坏质量与缺数单列','仅统计有效数据并标注覆盖率'],wide:true});
  if(section==='accessGrants')return basic+f('person','通行人员')+f('credential','凭证标识',{hint:'仅填写演示凭证，不用于现场鉴权。'})+deviceField(record,['door'],'deviceId','授权门禁')+f('validFrom','有效期开始',{type:'datetime-local'})+f('validTo','有效期结束',{type:'datetime-local'})+f('reason','授权事由',{type:'textarea',wide:true})+boolField(record);
  const templates=section==='inspectionPlans'?load().baseline.inspectionTemplates:load().baseline.reportTemplates;
  return basic+f('templateId','引用模板',{values:templates.map(template=>[template.id,`${template.name} · R12 示例基线`]),wide:true,hint:'运行计划引用示例已发布基线；新建草稿模板发布前不能用于任务。'})+f('days','计划日期',{values:dayChoices})+f('time','计划时间',{type:'time'})+(section==='inspectionPlans'?f('owner','负责班组',{wide:true}):f('format','输出方式',{values:['浏览器预览'],wide:true}))+boolField(record);
 }
 function summary(record){
  if(section==='lightingScenes')return lightingSceneSummary(record);
  if(section==='alarms')return `${record.metric==='humidity'?'湿度':'温度'} ${record.lower!==''?record.lower:'—'}–${record.upper!==''?record.upper:'—'}${record.metric==='humidity'?'%':'℃'} · 延时 ${record.delay}s`;
  if(section==='linkages')return `${deviceName(record.deviceId)} → ${deviceName(record.targetId)}`;
  if(section==='equipment')return `${record.days} ${record.start}–${record.end}${record.crossDay?'（次日）':''}`;
  if(section==='security')return `${record.zone} · 门开超时 ${record.timeout}s`;
  if(section==='accessGrants')return `${record.person} · ${deviceName(record.deviceId)}`;
  if(['inspectionPlans','reportPlans'].includes(section))return `${record.days} ${record.time} · 引用 R12 示例模板`;
  return section==='inspectionTemplates'?record.scope:`${record.period} · ${record.aggregation}`;
 }
 function sidebar(){
  const workspace=sectionInfo().workspace,items=CONFIG_SECTIONS.filter(item=>item.workspace===workspace&&!item.parent);
  return `<aside class="cfg-sidebar"><div class="cfg-project">${icon('building')}<div><strong>${esc(context().siteName)}</strong><small>辅控评审工程</small></div></div><nav aria-label="${workspace==='engineering'?'工程配置':'运维作业'}导航">${[...new Set(items.map(item=>item.group))].map(group=>`<div class="cfg-nav-group"><p>${group}</p>${items.filter(item=>item.group===group).map(item=>`<button data-review-route="${item.id}" class="${(sectionInfo().parent||section)===item.id?'active':''}" ${(sectionInfo().parent||section)===item.id?'aria-current="page"':''}>${icon(item.icon)}${item.label}</button>`).join('')}</div>`).join('')}</nav><div class="cfg-sidebar-bottom"><button class="button" data-review-back>${icon('arrow')}返回运行画面</button><small>本地交互评审 · 不连接现场</small></div></aside>`;
 }
 function versionBar(){
  const {project,dirty}=load();return `<div class="cfg-versionbar"><div><span>工程草稿</span><strong>D${project.draftRevision}</strong><small data-config-dirty class="${dirty?'is-dirty':''}">${dirty?'有未保存更改':project.savedAt?'已保存至本机':'示例草稿'}</small></div><div><span>已发布</span><strong>R12 <small>示例基线</small></strong></div><div><span>实际生效</span><strong class="cfg-not-connected">未接入</strong></div>${project.savedAt?`<time>本机保存 ${esc(project.savedAt)}</time>`:''}</div>`;
 }
 const descriptions={lightingScenes:'为每个回路选择开启、关闭或保持现状，组成可手动执行的照明场景。',alarms:'在同一处维护越限判定、恢复条件与处置提醒。',linkages:'配置触发条件与关联动作，发布前核对数据质量和失败处理。',equipment:'按设备维护定时计划；即时设定与长期策略分别管理。',security:'维护门禁与防区关系、通行时段和布撤防策略。',inspectionTemplates:'维护巡检范围、检查项目及复核判据。',reportTemplates:'维护报表指标、统计维度和数据质量口径。',accessGrants:'按人员、门禁和有效期管理通行授权草稿。',inspectionPlans:'引用示例已发布模板安排巡视，查看项目与执行要求。',reportPlans:'引用示例已发布模板安排报表生成，并预览快照结构。',project:'管理工程显示与位置，业务策略从左侧分类进入。'};
 function note(){if(section==='lightingScenes')return '保存仅更新本机场景草稿；加入首页试用需单独操作，实际生效与定时执行仍未接入。';return sectionInfo().workspace==='engineering'?'保存只更新本机评审草稿；发布、现场授权与自动执行尚未接入。':section==='accessGrants'?'演示授权仅保存到本机，不签发凭证，不下发门禁；软件账号权限由统一权限管理维护。':'计划仅保存为本机评审草稿，任务执行器尚未接入，不会自动巡检或生成报表。';}
 function relatedLinks(){
  const map={security:['accessGrants','通行管理'],accessGrants:['security','安防策略'],inspectionTemplates:['inspectionPlans','巡检管理'],reportTemplates:['reportPlans','报表中心'],inspectionPlans:['inspectionTemplates','巡检模板'],reportPlans:['reportTemplates','报表配置']};
  const target=map[section];return target?`<button class="button" data-review-route="${target[0]}">${target[1]} ${icon('arrow')}</button>`:'';
 }
 function projectContent(){return `<section class="panel cfg-project-content"><div class="panel-head"><h2>工程基础设置</h2><span class="muted small">原有评审功能保留</span></div><div class="cfg-project-cards"><button data-review-display>${icon('grid')}<strong>模块与页面</strong><span>选择当前工程展示模块，设置默认外观。</span>${icon('arrow')}</button><button data-review-position>${icon('pin')}<strong>位置配置</strong><span>在站区与楼层位置视图中调整设备位置。</span>${icon('arrow')}</button><button data-review-route="alarms">${icon('alarm')}<strong>业务策略</strong><span>维护告警、联动、设备定时与安防规则。</span>${icon('arrow')}</button></div></section>`;}
 function content(){
  if(section==='project')return projectContent();
  const list=visibleRecords(),record=currentRecord();if(record)selected=record.id;
  return `<div class="cfg-master-detail"><section class="panel cfg-records" aria-label="${sectionInfo().label}列表"><div class="cfg-list-toolbar"><label class="cfg-search">${icon('search')}<input type="search" placeholder="搜索名称或设备" aria-label="搜索${sectionInfo().label}" value="${esc(search)}" data-review-search></label><button class="button" data-review-new>${icon('plus')}新建</button>${load().removed?.section===section?'<button class="link-button" data-review-undo>撤销移除</button>':''}</div>${scope.deviceId||scope.type?`<div class="cfg-scope"><span>${scope.deviceId?esc(deviceName(scope.deviceId)):esc({air:'空调',light:'照明',pump:'排水',fan:'通风'}[scope.type]||scope.type)}</span><button class="link-button" data-review-clear-scope>查看全部</button></div>`:''}<div class="cfg-record-list">${list.map(item=>`<button class="cfg-record ${item.id===selected?'active':''}" data-review-select="${esc(item.id)}" aria-pressed="${item.id===selected}"><span class="cfg-record-heading"><strong>${esc(item.name)}</strong><small class="${item.edited?'is-draft':''}">${item.edited?'草稿修改':'示例基线'}</small></span><span>${esc(summary(item))}</span><small>${section==='lightingScenes'?'手动场景草稿': ['inspectionTemplates','reportTemplates'].includes(section)?'模板草稿':item.enabled?'启用意图已勾选':'停用意图'} · ${section==='lightingScenes'?'未自动执行':section==='accessGrants'?'未下发门禁':sectionInfo().workspace==='engineering'?'待授权发布':'任务未接入执行'}</small></button>`).join('')||'<div class="cfg-empty">当前范围暂无记录，可新建评审草稿。</div>'}</div><div class="cfg-list-note">${icon('info')}选中一条记录，在右侧编辑；切换页面会保留未保存修改。</div></section><section class="panel cfg-editor" aria-label="${sectionInfo().label}编辑">${record?`<div class="panel-head"><div><span class="cfg-overline">${esc(sectionInfo().group)}</span><h2>${esc(record.name)}</h2></div><div class="cfg-editor-head-actions"><span class="cfg-draft-pill">评审草稿</span><button class="link-button cfg-remove" data-review-remove>移除记录</button></div></div>${section==='alarms'?`<div class="cfg-pane-tabs" role="tablist" aria-label="告警配置内容">${['判定规则','处置与通知'].map(label=>`<button role="tab" aria-selected="${pane===label}" data-review-pane="${label}">${label}</button>`).join('')}</div>`:''}<div class="cfg-editor-scroll">${errors.length?`<div class="cfg-errors" role="alert">${errors.map(error=>`<p>${esc(error)}</p>`).join('')}</div>`:''}<form class="cfg-form" data-review-form="${esc(record.id)}" aria-label="${esc(sectionInfo().label)}表单">${editorFields(record)}</form><div class="cfg-editor-context"><strong>关联与运行入口</strong><p>${section==='lightingScenes'?'保存后可加入首页试用；试用快照刷新后清空。':section==='equipment'&&record.type==='light'&&(record.startSceneId||record.endSceneId)?esc('开始：'+(load().project.lightingScenes.find(scene=>scene.id===record.startSceneId)?.name||'单回路动作')+' · 结束：'+(load().project.lightingScenes.find(scene=>scene.id===record.endSceneId)?.name||'单回路动作')):record.deviceId?esc(deviceName(record.deviceId))+' · '+esc(device(record.deviceId)?.room||'设备不在当前目录'):sectionInfo().workspace==='ops'?'计划引用 R12 示例基线；草稿模板不会自动替换任务引用。':'模板保存后仍需完成工程检查与授权发布。'}</p>${record.deviceId&&!(section==='equipment'&&record.type==='light'&&record.startSceneId&&record.endSceneId)?`<button class="link-button" data-review-locate="${esc(record.deviceId)}">返回运行查看设备 ${icon('arrow')}</button>`:''}${section==='linkages'?'<button class="button" data-review-evaluate>条件试算</button>':''}${['inspectionTemplates','inspectionPlans'].includes(section)?'<button class="button" data-review-inspection>预览检查项目</button>':''}${['reportTemplates','reportPlans'].includes(section)?'<button class="button" data-review-report>预览报表</button>':''}</div></div><div class="cfg-editor-caption">${icon('info')}编辑此处不会改变首页量测、告警或设备运行状态。</div>`:'<div class="cfg-empty">请选择记录，或新建一条配置。</div>'}</section></div>`;
 }
 function html(){
  const info=sectionInfo();return `<main class="review-workspace" aria-label="${info.workspace==='engineering'?'工程配置工作台':'运行作业工作台'}">${sidebar()}<div class="cfg-main"><div class="cfg-heading"><div><div class="cfg-breadcrumb">${info.workspace==='engineering'?'工程配置':'运行监控'} / ${info.group}</div><h1 tabindex="-1">${info.label}</h1><p>${descriptions[section]}</p></div><div class="cfg-heading-actions">${relatedLinks()}<button class="button" data-review-back>返回运行画面</button></div></div>${versionBar()}<div class="cfg-review-note">${icon('info')}${note()}</div>${['equipment','lightingScenes'].includes(section)?`<nav class="cfg-section-tabs" aria-label="设备策略分类"><button data-review-route="lightingScenes" ${section==='lightingScenes'?'aria-current="page"':''}>照明场景</button><button data-review-route="equipment" ${section==='equipment'?'aria-current="page"':''}>定时计划</button></nav>`:''}${content()}<footer class="cfg-footer"><p>配置对象与当前站点绑定，保存草稿与实际生效分别呈现。</p><div><button class="button" data-review-check>检查草稿</button><button class="button primary" data-review-save>保存${section==='accessGrants'?'授权':info.workspace==='ops'?'计划':''}草稿</button>${section==='lightingScenes'?'<button class="button primary" data-review-scene-try>加入首页试用</button>':''}<button class="button" disabled title="评审原型未接入授权发布与现场执行">${info.workspace==='engineering'?'发布到现场':'提交执行'}</button></div></footer></div></main>`;
 }
 function validateAll(){
  const ctx=context(),view=load(),issues=[];
  for(const info of CONFIG_SECTIONS.filter(item=>item.id!=='project')){
   const ids=new Set();
   for(const record of view.project[info.id]){
    if(ids.has(record.id))issues.push(`${info.label}：存在重复记录标识。`);ids.add(record.id);
    for(const error of validateReviewRecord(info.id,record,ctx.devices,view.baseline,view.project))issues.push(`${info.label} / ${record.name||'未命名'}：${error}`);
   }
  }
  return issues;
 }
 function save(){
  const issues=validateAll();
  if(issues.length){errors=issues;renderHost();notify('草稿仍有待修正项，尚未保存。');return false;}
  const view=load(),next=cloneReview(view.project);next.draftRevision++;next.savedAt=new Date().toLocaleString('zh-CN',{hour12:false});
  try{
   let stored;try{stored=JSON.parse(window.localStorage.getItem(CONFIG_STORAGE_KEY)||'null');}catch{}
   const projects=stored?.schemaVersion===1&&stored.projects&&typeof stored.projects==='object'?stored.projects:{};
   window.localStorage.setItem(CONFIG_STORAGE_KEY,JSON.stringify({schemaVersion:1,projects:{...projects,[context().siteId]:next}}));
   view.project=next;view.dirty=false;saved.set(context().siteId,JSON.stringify(next));errors=[];renderHost();notify('评审草稿已保存至本机，运行配置未改变。');return true;
  }catch{notify('本机保存失败，修改仍保留在当前页面，请勿刷新。');return false;}
 }
 function addRecord(){
  const ctx=context(),defaults=createReviewProject(ctx.devices),record=cloneReview(defaults[section]?.[0]||null);
  if(!record){notify('当前站点缺少该类配置所需的设备，请先核对工程设备目录。');return;}
  record.id=`review-${section}-${window.crypto.randomUUID()}`;record.name=`新建${sectionInfo().label}`;record.edited=true;record.enabled=false;
  if(section==='lightingScenes'){record.targets=ctx.devices.filter(device=>device.type==='light').map(device=>({deviceId:device.id,action:'keep'}));record.description='';record.favorite=true;}
  if(scope.deviceId){if(Object.hasOwn(record,'deviceId'))record.deviceId=scope.deviceId;if(section==='equipment')record.type=device(scope.deviceId)?.type||record.type;}
  if(scope.type){record.type=scope.type;record.deviceId=ctx.devices.find(device=>device.type===scope.type)?.id||'';}
  if(section==='equipment'){record.startAction=record.type==='light'?'开启':'启动';record.endAction=record.type==='light'?'关闭':'恢复原自动策略';}
  records().push(record);selected=record.id;search='';errors=[];markDirty(record);renderHost();root.querySelector('[data-review-field="name"]')?.focus();
 }
 function readField(target){
  const form=target.closest('[data-review-form]'),record=records().find(item=>item.id===form?.dataset.reviewForm),key=target.dataset.reviewField;if(!record||!key||target.disabled)return;
  const value=target.type==='checkbox'?target.checked:target.type==='number'?(target.value===''?'':Number(target.value)):target.value;
  if(record[key]===value)return;record[key]=value;errors=[];
  if(key==='type'){
   record.deviceId=context().devices.find(device=>device.type===value)?.id||'';
   record.startAction=value==='light'?'开启':'启动';record.endAction=value==='light'?'关闭':'恢复原自动策略';record.startSceneId='';record.endSceneId='';
   if(scope.deviceId||scope.type){scope={};window.location.hash=routeHash();}
  }
  if(key==='deviceId'&&scope.deviceId){scope.deviceId=value;window.location.hash=routeHash();}
  if(section==='linkages'&&key==='targetId')record.action=device(value)?.type==='light'?'开启':'启动';
  markDirty(record);
 }
 function previewReport(){
  const record=currentRecord();if(!record)return;
  const list=context().devices,groups=[...new Set(list.map(device=>device.module))],valid=list.filter(item=>context().getQuality(item).valid);
  modal('报表结构预览 · 演示快照',`<p class="cfg-preview-note">${esc(record.name)} · 以下为当前演示快照，展示报表结构；不是实际日报、周期统计或巡检结论。</p><div class="cfg-preview-metrics"><span>目录设备 <b>${list.length}</b></span><span>有效数据 <b>${valid.length}</b></span><span>数据未知 <b>${list.length-valid.length}</b></span></div><div class="table-wrap"><table><thead><tr><th>模块</th><th>设备</th><th>有效</th><th>未知</th></tr></thead><tbody>${groups.map(module=>{const items=list.filter(item=>item.module===module),known=items.filter(item=>context().getQuality(item).valid).length;return `<tr><td>${esc(context().moduleLabel(module))}</td><td>${items.length}</td><td>${known}</td><td>${items.length-known}</td></tr>`;}).join('')}</tbody></table></div><p class="cfg-preview-note">缺数与坏质量单列；本原型未接入历史统计、后台生成或导出任务。</p>`, '<button class="button" data-action="close">关闭预览</button>');
 }
 function previewInspection(){
  const record=currentRecord(),template=section==='inspectionTemplates'?record:load().baseline.inspectionTemplates.find(item=>item.id===record?.templateId);if(!template)return;
  modal('巡检项目预览',`<p class="cfg-preview-note">${esc(template.name)} · 仅预览模板，不创建执行结果。</p><dl class="facts"><div><dt>巡视范围</dt><dd>${esc(template.scope)}</dd></div><div><dt>检查项目</dt><dd>${esc(template.items)}</dd></div><div><dt>判据</dt><dd>${esc(template.criterion)}</dd></div></dl><p class="cfg-preview-note">任务下发、视频巡视与现场执行尚未接入。</p>`, '<button class="button" data-action="close">关闭预览</button>');
 }
 listen(root,'submit',event=>{if(event.target.matches('[data-review-form]'))event.preventDefault();});
 listen(root,'keydown',event=>{
  const target=event.target.closest('[data-review-pane]');if(!target||!['ArrowLeft','ArrowRight','Home','End'].includes(event.key))return;
  event.preventDefault();pane=event.key==='Home'?'判定规则':event.key==='End'?'处置与通知':pane==='判定规则'?'处置与通知':'判定规则';renderHost();root.querySelector(`[data-review-pane="${pane}"]`)?.focus({preventScroll:true});
 });
 listen(root,'input',event=>{if(event.target.dataset.reviewField)readField(event.target);});
 listen(root,'change',event=>{
  const field=event.target;if(!field.dataset.reviewField)return;readField(field);
  if(['type','targetId','metric','deviceId','startSceneId','endSceneId'].includes(field.dataset.reviewField)){const key=field.dataset.reviewField;renderHost();root.querySelector(`[data-review-field="${key}"]`)?.focus({preventScroll:true});}
 });
 function updateSearch(target){search=target.value;renderHost();const input=root.querySelector('[data-review-search]');input?.focus({preventScroll:true});}
 listen(root,'input',event=>{if(event.target.hasAttribute('data-review-search')&&!event.isComposing)updateSearch(event.target);});
 listen(root,'compositionend',event=>{if(event.target.hasAttribute('data-review-search'))updateSearch(event.target);});
 listen(root,'click',event=>{
  const target=event.target.closest('[data-scene-action]');
  if(target&&section==='lightingScenes'&&!target.disabled){
   const record=currentRecord();if(!record)return;const targets=new Map((record.targets||[]).map(item=>[item.deviceId,item]));
   targets.set(target.dataset.sceneDevice,{deviceId:target.dataset.sceneDevice,action:target.dataset.sceneAction});record.targets=[...targets.values()];markDirty(record);errors=[];
   for(const button of target.parentElement.querySelectorAll('button')){const selected=button===target;button.classList.toggle('active',selected);button.setAttribute('aria-pressed',String(selected));}return;
  }
  const trial=event.target.closest('[data-review-scene-try]');
  if(trial&&section==='lightingScenes'){
   const record=currentRecord();if(!record)return;errors=validateLightingScene(record,context().devices);
   if(errors.length){renderHost();return;}
   if(load().dirty){notify('请先保存场景草稿，再加入首页试用。');root.querySelector('[data-review-save]')?.focus();return;}
   onTryLightingScene?.(cloneReview(record));returnHash='overview';close();notify('已加入本页模拟场景；点击首页场景按钮可试用，现场配置未改变。');return;
  }
  const el=event.target.closest('[data-review-route],[data-review-back],[data-review-new],[data-review-select],[data-review-pane],[data-review-save],[data-review-check],[data-review-clear-scope],[data-review-evaluate],[data-review-report],[data-review-inspection],[data-review-display],[data-review-position],[data-review-locate],[data-review-remove],[data-review-undo]');
  if(!el||el.disabled)return;
  if(el.hasAttribute('data-review-route')){open(el.dataset.reviewRoute,{deviceId:el.dataset.reviewDevice||'',type:el.dataset.reviewType||''});return;}
  if(el.hasAttribute('data-review-back')){close();return;}
  if(el.hasAttribute('data-review-select')){selected=el.dataset.reviewSelect;errors=[];renderHost();root.querySelector('.cfg-editor h2')?.scrollIntoView({block:'nearest'});return;}
  if(el.hasAttribute('data-review-pane')){pane=el.dataset.reviewPane;errors=[];renderHost();root.querySelector(`[data-review-pane="${pane}"]`)?.focus({preventScroll:true});return;}
  if(el.hasAttribute('data-review-remove')){
   const record=currentRecord();if(!record)return;const index=records().findIndex(item=>item.id===record.id);
   load().removed={section,record:cloneReview(record),index};records().splice(index,1);selected='';markDirty();renderHost();notify('记录已从草稿移除，可点击撤销移除。');return;
  }
  if(el.hasAttribute('data-review-undo')){
   const removed=load().removed;if(!removed||removed.section!==section)return;records().splice(removed.index,0,removed.record);selected=removed.record.id;load().removed=null;markDirty();renderHost();return;
  }
  if(el.hasAttribute('data-review-new')){addRecord();return;}
  if(el.hasAttribute('data-review-save')){save();return;}
  if(el.hasAttribute('data-review-clear-scope')){scope={};search='';window.location.hash=routeHash();renderHost();return;}
  if(el.hasAttribute('data-review-check')){
   const issues=validateAll();
   modal('评审草稿检查',`<div class="cfg-check-result ${issues.length?'has-errors':''}"><strong>${issues.length?'发现待修正项':'本地字段与引用检查通过'}</strong><p>检查仅覆盖演示字段及设备引用，不是服务端工程校验或发布授权。</p>${issues.length?`<ul>${issues.map(issue=>`<li>${esc(issue)}</li>`).join('')}</ul>`:'<p>运行配置、控制资格与实际生效状态均未改变。</p>'}</div>`,'<button class="button" data-action="close">关闭检查</button>');return;
  }
  if(el.hasAttribute('data-review-evaluate')){
   const record=currentRecord(),issues=validateReviewRecord(section,record,context().devices,load().baseline);
   if(issues.length){errors=issues;renderHost();return;}
   const result=evaluateReviewCondition(record,context().devices,context().getQuality);
   modal('联动条件试算',`<div class="cfg-check-result"><strong>${{unknown:'待同步',matched:'满足条件',unmatched:'未满足条件'}[result.state]}</strong><p>${esc(result.text)}</p><p>关联动作：${esc(deviceName(record.targetId))} / ${esc(record.action)}。本次不会下发命令。</p></div>`,'<button class="button" data-action="close">关闭试算</button>');return;
  }
  if(el.hasAttribute('data-review-report')){previewReport();return;}
  if(el.hasAttribute('data-review-inspection')){previewInspection();return;}
  if(el.hasAttribute('data-review-display')){openDisplaySettings();return;}
  if(el.hasAttribute('data-review-position')){close();openPosition();return;}
  if(el.hasAttribute('data-review-locate')){const id=el.dataset.reviewLocate;close();context().openDevice(id);}
 });
 listen(window,'hashchange',()=>restoreHash());
 listen(window,'beforeunload',event=>{if([...views.values()].some(view=>view.dirty)){event.preventDefault();event.returnValue='';}});
 return {get active(){return active;},get workspace(){return active?sectionInfo().workspace:'ops';},open,close,html,restoreHash};
}
