import {STORAGE_KEY, SCHEMES, parseProject, validateName, projectStatus} from './project-setup-model.mjs';
import {normalizeReviewOptions, inputSignature, reviewPlan, quickPage, resultPage, repairPanel} from './project-setup-quick.mjs';

// This module edits a browser-only review copy. File contents and business APIs are never used.
const $ = selector => document.querySelector(selector);
const esc = value => String(value ?? '').replace(/[&<>"']/g, char => ({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[char]));
const icon = name => '<img src="/assets/engineering-icons/' + name + '.svg" alt="">';
const homeIcon = name => '<img src="/assets/home/' + name + '.svg" alt="">';
const btn = (label, action, extra = '', kind = '') => '<button type="button" class="setup-button ' + kind + '" data-action="' + action + '" ' + extra + '>' + label + '</button>';
const pill = (text, kind = 'neutral') => '<span class="pill ' + kind + '">' + esc(text) + '</span>';
const notice = text => '<div class="notice">' + homeIcon('info') + '<p>' + text + '</p></div>';
const text = (value, limit = 128) => typeof value === 'string' ? value.slice(0, limit) : '';
const validId = value => typeof value === 'string' && /^[a-zA-Z0-9-]{1,64}$/.test(value) ? value : crypto.randomUUID();
const sizeLabel = size => size < 1024 ? size + ' B' : size < 1048576 ? (size / 1024).toFixed(1) + ' KB' : (size / 1048576).toFixed(1) + ' MB';
const forwardOnly = document.body.dataset.reviewProduct === 'FORWARD';
const allowedSchemes = forwardOnly ? ['forward'] : Object.keys(SCHEMES);
const views = [
  ['overview','工程概览','gear'], ['channels','采集与点表','points'],
  ['space','设备与空间','devices'], ['screens','画面配置','copy'],
  ['rules','规则策略','gear'], ['forwarding','转发配置','forward'], ['publish','检查与发布','check']
].filter(([id]) => !forwardOnly || ['overview','channels','forwarding','publish'].includes(id));
const state = {project:null,draft:null,baseline:'',raw:null,canEnter:false,loadFailed:false,view:'overview',channelId:null,error:'',busy:false,conflict:false,checked:false,entry:'detail',quickScheme:'',report:null,acknowledged:false,previewConfirmed:false,canMonitor:false};
const modal = {editing:false,step:1,scheme:'',baseline:'',busy:false};
let pendingLeave = null;
let pendingConfirm = null;
let replacingFile = null;

function announce(message) {
  clearTimeout(announce.timer);
  $('#setup-announcement').textContent = message;
  announce.timer = setTimeout(() => { $('#setup-announcement').textContent = ''; }, 5500);
}
function fileMeta(value) {
  return value && typeof value.name === 'string' && Number.isFinite(value.size) && value.size >= 0
    ? {id:validId(value.id),name:value.name.slice(0,512),size:value.size,sample:value.sample === true} : null;
}
function normalize(project) {
  const saved = project.reviewInputs;
  const channels = Array.isArray(saved?.channels) ? saved.channels.filter(value => value && typeof value === 'object').map((value,index) => ({
    id:validId(value.id),name:text(value.name) || '采集通道 ' + (index + 1),vendor:text(value.vendor),
    protocol:['','iec104','modbus-tcp','iec61850','other'].includes(value.protocol) ? value.protocol : '',
    host:text(value.host),port:text(value.port,16),files:Array.isArray(value.files) ? value.files.map(fileMeta).filter(Boolean) : []
  })) : [];
  const legacyCAD = fileMeta(saved?.cad);
  const drawings = Array.isArray(saved?.drawings) ? saved.drawings.map(value => {
    const file = fileMeta(value);
    return file ? {...file,location:text(value.location),screen:text(value.screen)} : null;
  }).filter(Boolean) : legacyCAD ? [{...legacyCAD,location:'',screen:''}] : [];
  return {name:project.name,channels,drawings,review:normalizeReviewOptions(saved?.reviewOptions)};
}
function readProject() {
  const raw = localStorage.getItem(STORAGE_KEY);
  if (raw && raw.length > 524288) throw new Error('Oversized review data');
  const project = parseProject(raw);
  if (project && !allowedSchemes.includes(project.scheme)) throw new Error('Unavailable scheme');
  return {project,raw};
}
function resetDraft() {
  state.draft = state.project ? normalize(state.project) : null;
  state.baseline = JSON.stringify(state.draft);
  if (!state.draft?.channels.some(channel => channel.id === state.channelId)) state.channelId = state.draft?.channels[0]?.id || null;
  state.error = ''; state.checked = false;
}
function dirty() { return Boolean(state.draft) && JSON.stringify(state.draft) !== state.baseline; }
function countFiles() { return state.draft.channels.reduce((sum, channel) => sum + channel.files.length,0); }
function savedTime() {
  return state.project?.reviewSavedAt && Number.isFinite(Date.parse(state.project.reviewSavedAt))
    ? new Date(state.project.reviewSavedAt).toLocaleString('zh-CN',{hour12:false}) : '尚无本轮保存记录';
}
function activeChannel() { return state.draft.channels.find(channel => channel.id === state.channelId); }
function refreshDirty() {
  const changed = dirty();
  if (state.report && state.draft && state.report.signature !== inputSignature(state.draft)) {
    state.report = null; state.acknowledged = false; state.previewConfirmed = false;
    renderNav(); document.querySelectorAll('[data-action="return-runtime"]').forEach(button => { button.hidden = true; });
  }
  if (changed) { clearTimeout(announce.timer); $('#setup-announcement').textContent = ''; }
  const badge = $('#draft-badge');
  if (badge) { badge.textContent = changed ? '有未保存修改' : '评审草稿'; badge.className = 'pill ' + (changed ? 'warning' : 'neutral'); }
  document.querySelectorAll('[data-action="save"]').forEach(button => { button.disabled = !changed || state.busy || state.conflict; });
  const editBar = $('#edit-bar'); if (editBar) editBar.hidden = !changed;
}
function load() {
  try {
    const result = readProject(); state.project = result.project; state.raw = result.raw;
    state.loadFailed = false; state.conflict = false; resetDraft(); restoreFlow();
  } catch { state.loadFailed = true; }
  render();
}
function renderNav() {
  $('#sidebar-project').textContent = state.project ? state.project.name + ' · ' + SCHEMES[state.project.scheme].name + '方案' : '尚未创建当前工程';
  if (['quick','result'].includes(state.entry)) {
    $('#engineering-nav').innerHTML = '<button class="nav-button" type="button" data-action="quick" ' + (state.entry === 'quick' ? 'aria-current="page"' : '') + '>' + icon('gear') + '简洁配置</button><button class="nav-button" type="button" data-action="show-result" ' + (state.entry === 'result' ? 'aria-current="page"' : '') + (!state.report ? ' disabled' : '') + '>' + icon('check') + '生成结果</button><button class="nav-button" type="button" data-action="open-details">' + icon('points') + '详细配置</button>';
    $('#review-tools').hidden = !state.canEnter; return;
  }
  $('#engineering-nav').innerHTML = views.map(([id,label,asset]) => '<button type="button" class="nav-button" data-view="' + id + '" ' + (id === state.view ? 'aria-current="page"' : '') + (!state.project || state.loadFailed ? ' disabled' : '') + '>' + icon(asset) + '<span>' + label + '</span></button>').join('');
  $('#review-tools').hidden = !state.canEnter;
}
function heading(title, help, action = '') {
  return '<div class="view-heading"><div><h1 tabindex="-1" id="view-title">' + title + '</h1><p>' + help + '</p></div>' + action + '</div>';
}
function empty(title, help, image, action = '') {
  return '<div class="panel empty-state">' + homeIcon(image) + '<h2>' + title + '</h2><p>' + help + '</p>' + action + '</div>';
}
function projectBar() {
  return '<div class="project-bar"><div class="project-identity"><p class="breadcrumb">工程配置 / 当前工程</p><div class="project-title"><strong>' + esc(state.project.name) + '</strong>' + pill(SCHEMES[state.project.scheme].name + '方案') + '<span id="draft-badge" class="pill neutral">评审草稿</span></div></div><div class="project-actions">' +
    '<details class="more-menu"><summary class="setup-button">工程操作' + icon('down') + '</summary><div class="menu-popover"><button type="button" data-action="quick">快捷配置</button><button type="button" data-action="project-info">工程基本信息</button><button type="button" data-action="package">工程包导入 / 导出</button><button type="button" data-action="backup">完整备份</button></div></details>' +
    btn('保存草稿','save','id="save-draft" disabled') + btn('重新生成检查','generate','','primary') + '</div></div>';
}
function overview() {
  const channels = state.draft.channels.length, files = countFiles(), drawings = state.draft.drawings.length;
  const stats = [
    ['采集通道',channels,'个',channels ? '已录入通道，连接待核验' : '从第一条采集通道开始','forward'],
    ['点表文件',files,'份',files ? '文件仅已选择，尚未解析' : '按通道添加厂家点表','points'],
    ['空间底图',drawings,'份',drawings ? '位置关联与转换待完成' : '可选，可稍后补充','devices'],
    ['设备与画面','—','','尚未建模或组态','copy']
  ].map(([label,value,unit,help,asset]) => '<div class="stat-card"><div class="stat-top">' + label + icon(asset) + '</div><div class="stat-value">' + value + '<span>' + unit + '</span></div><p>' + help + '</p></div>').join('');
  const tasks = [
    ['channels','配置采集通道与点表',channels ? channels + ' 条通道、' + files + ' 份文件；下一步核对来源与点表。' : '添加采集来源，再按通道选择一份或多份点表。',channels ? '继续配置' : '添加通道'],
    ...(!forwardOnly ? [['space','整理设备与空间','补充站区、楼层和设备归属，底图可稍后加入。','进入配置'],['screens','完善监控画面','关联空间底图，后续确认设备图元与点位绑定。','查看画面']] : [['forwarding','配置转发去向与映射','在公共采集点基础上配置输出目标与转发策略。','查看入口']]),
    ['publish','检查配置并确认发布','草稿保存后单独检查，发布与节点实际生效分别核对。','查看待办']
  ].map(([target,title,help,label],index) => '<li class="task-row"><span class="task-index">' + (index + 1) + '</span><div><strong>' + title + '</strong><p>' + help + '</p></div>' + btn(label,target === 'channels' && !channels ? 'add-channel' : 'goto','data-target="' + target + '"','small') + '</li>').join('');
  return heading('工程概览','从待办开始逐步完善工程；随时保存草稿，配置完成后再检查发布。',state.previewConfirmed && currentScheme() === 'auxiliary' && state.canMonitor ? btn('进入辅控预览','return-runtime','','primary') : '') + '<div class="stats-grid">' + stats + '</div><div class="overview-grid"><section class="panel"><div class="panel-heading"><h2>接下来配置什么</h2><span>按实际进度继续</span></div><ol class="task-list">' + tasks + '</ol></section><section class="panel"><div class="panel-heading"><h2>工程摘要</h2>' + btn('编辑信息','project-info','','small') + '</div><div class="panel-body"><dl class="summary-list"><div><dt>工程名称</dt><dd>' + esc(state.project.name) + '</dd></div><div><dt>初始方案</dt><dd>' + SCHEMES[state.project.scheme].name + '</dd></div><div><dt>工程状态</dt><dd>' + projectStatus(state.project.status) + '</dd></div><div><dt>最近保存</dt><dd>' + esc(savedTime()) + '</dd></div><div><dt>发布与节点版本</dt><dd>尚未核验</dd></div></dl><p class="panel-note">当前为网页评审草稿。保存不会自动解析文件、建立采集连接或改变运行配置。</p></div></section></div>';
}
function inputField(label, field, value, placeholder, extra = '', limit = 128) {
  return '<label class="field" for="field-' + field + '">' + label + '<input id="field-' + field + '" type="text" maxlength="' + limit + '" data-field="' + field + '" value="' + esc(value) + '" placeholder="' + esc(placeholder) + '" ' + extra + '></label>';
}
function channelsView() {
  const channel = activeChannel();
  const list = '<section class="panel channel-list-panel"><div class="panel-heading"><h2>通道目录</h2><span>' + state.draft.channels.length + ' 条</span></div><div class="channel-list">' +
    (state.draft.channels.length ? state.draft.channels.map(item => '<button class="channel-select" type="button" data-action="select-channel" data-id="' + item.id + '" aria-pressed="' + (item.id === state.channelId) + '">' + icon('forward') + '<span><strong data-channel-label="' + item.id + '">' + esc(item.name || '未命名通道') + '</strong><small>' + esc(item.vendor || '厂家 / 装置待补充') + '</small><small>' + item.files.length + ' 份点表 · 待配置</small></span></button>').join('') : '<p class="muted">尚无采集通道</p>') +
    '</div><p class="channel-list-note">一条通道对应一个采集来源，同一通道可关联多份点表。</p></section>';
  let detail;
  if (!channel) detail = empty('先添加一条采集通道','按实际采集装置组织通道，厂家不同的点表可以分别配置。','gear',btn('添加采集通道','add-channel','','primary'));
  else {
    const files = channel.files.length ? '<ul class="file-list">' + channel.files.map(file => '<li class="file-row">' + icon('points') + '<div><span class="file-name">' + esc(file.name) + '</span><small>' + sizeLabel(file.size) + ' · 尚未解析</small></div>' + pill('未解析') + '<button type="button" class="text-button" data-action="replace-file" data-id="' + file.id + '" aria-label="替换' + esc(file.name) + '">替换</button><button type="button" class="icon-button" data-action="remove-file" data-id="' + file.id + '" aria-label="移除' + esc(file.name) + '">' + icon('close') + '</button></li>').join('') + '</ul>' : '<div class="empty-inline">尚未选择点表。可一次选择多份文件，或之后继续补充。</div>';
    const protocols = [['','稍后配置'],['iec104','IEC 104'],['modbus-tcp','Modbus TCP'],['iec61850','IEC 61850'],['other','其他协议']];
    detail = '<section class="panel"><div class="panel-heading"><h2 id="channel-detail-title">' + esc(channel.name || '未命名通道') + '</h2>' + btn('移除通道','remove-channel','','small danger-text') + '</div><div class="detail-section"><div class="section-title"><h3>基本信息</h3>' + pill('配置中') + '</div><div class="field-grid">' + inputField('通道名称','name',channel.name,'例如：消防采集通道','data-scope="channel"') + inputField('厂家 / 采集装置 <span>选填</span>','vendor',channel.vendor,'例如：厂家 A 动环装置','data-scope="channel"') + '</div></div><div class="detail-section"><div class="section-title"><h3>点表文件 <span class="muted">可多选</span></h3>' + btn('选择点表文件','choose-points','','small') + '</div>' + files + '<p class="muted">只记录文件名称与大小，不上传、解析或生成点位。</p><div class="import-steps"><ol><li><strong>1 选择文件</strong>按本通道整理</li><li><strong>2 字段映射</strong>待设计</li><li><strong>3 校验与差异</strong>待设计</li><li><strong>4 确认导入</strong>待设计</li></ol><p>更新点表时，从原文件的“替换”入口继续。正式导入需先确认差异，保留既有点身份与人工配置。</p></div></div><div class="detail-section"><details class="connection-details"><summary>连接参数<span>可稍后补充，不会建立连接</span></summary><div class="field-grid"><label class="field" for="channel-protocol">通信协议<select id="channel-protocol" data-field="protocol" data-scope="channel">' + protocols.map(([value,label]) => '<option value="' + value + '" ' + (channel.protocol === value ? 'selected' : '') + '>' + label + '</option>').join('') + '</select></label>' + inputField('装置地址','host',channel.host,'IP 地址或主机名','data-scope="channel"') + inputField('端口','port',channel.port,'按协议填写','data-scope="channel" inputmode="numeric"',16) + '</div></details></div></section>';
  }
  return heading('采集与点表','先选通道，再编辑参数与点表；切换通道会保留尚未保存的输入。',btn(icon('plus') + '添加采集通道','add-channel','','primary')) + notice('文件选择与实际导入分开。当前仅评审通道、文件清单和配置步骤，不显示已解析点数或连接成功。') + repairPanel(state.draft,flowUI()) + '<div class="channel-layout">' + list + detail + '</div>';
}
function spaceView() {
  const drawings = state.draft.drawings;
  const content = drawings.length ? '<div class="drawing-list">' + drawings.map(file => '<article class="drawing-card"><div class="drawing-top">' + homeIcon('buildings') + '<div><strong>' + esc(file.name) + '</strong><p>' + sizeLabel(file.size) + ' · 尚未转换</p></div>' + pill('待关联') + '<button class="icon-button" type="button" data-action="remove-drawing" data-id="' + file.id + '" aria-label="移除' + esc(file.name) + '">' + icon('close') + '</button></div><div class="drawing-fields field-grid"><label class="field" for="location-' + file.id + '">所属站区 / 楼层 <span>位置标注</span><input id="location-' + file.id + '" type="text" maxlength="128" data-drawing="' + file.id + '" data-field="location" value="' + esc(file.location) + '" placeholder="例如：控制楼 / 一层"></label><label class="field" for="screen-' + file.id + '">关联画面 <span>选填</span><input id="screen-' + file.id + '" type="text" maxlength="128" data-drawing="' + file.id + '" data-field="screen" value="' + esc(file.screen) + '" placeholder="例如：一层设备平面图"></label></div></article>').join('') + '</div>' : empty('按空间添加底图','可为不同站区、楼层分别选择 CAD，再标注所属位置；没有图纸也可以继续配置。','buildings',btn('选择 CAD 文件','choose-drawings','','primary'));
  return heading('设备与空间','设备归属与画面位置分别配置；CAD 底图是可选参考。') + '<div class="space-top"><h2>空间底图 <span class="muted">' + drawings.length + ' 份</span></h2>' + (drawings.length ? btn('添加 CAD 文件','choose-drawings') : '') + '</div>' + content + '<section class="panel secondary-panel"><div class="panel-heading"><h2>区域与设备模型</h2>' + pill('尚未配置') + '</div><div class="panel-body"><p class="muted">后续在这里建立站点、区域与设备，并绑定已有逻辑点。本轮可评审底图文件与位置标注，尚未建立真实区域或设备关系。</p>' + btn('先配置采集与点表','goto','data-target="channels"','small') + '</div></section>';
}
function screensView() {
  return heading('画面配置','围绕区域和设备配置监控画面，保留可编辑的布局与点位绑定。') + (state.draft.drawings.length
    ? notice('已有 ' + state.draft.drawings.length + ' 份底图文件，尚未转换或生成画面。') + '<div class="screen-grid">' + state.draft.drawings.map(file => '<article class="screen-card">' + homeIcon('monitor') + '<h2>' + esc(file.screen || '待关联画面') + '</h2>' + pill('待组态') + '<p>底图：' + esc(file.name) + '<br>位置：' + esc(file.location || '尚未标注') + '</p>' + btn('查看底图配置','goto','data-target="space"','small') + '</article>').join('') + '</div>'
    : empty('尚未配置监控画面','可以先整理设备与空间，添加可选底图，再进行设备定位与画面组态。','monitor',btn('进入设备与空间','goto','data-target="space"','primary')));
}
function rulesView() {
  const items = [['告警规则','状态、阈值、延时及恢复条件，绑定明确的逻辑点。'],['历史策略','选择记录点、采样方式和保留策略。'],['计算与联动','明确输入、计算关系与触发条件。'],['控制策略','单独授权与确认，控制默认关闭。']];
  return heading('规则策略','按设备与点位逐步完善业务策略，草稿保存不代表规则生效。') + notice('本轮展示配置分区与状态，不创建或执行真实规则。') + '<div class="rule-grid">' + items.map(([title,help]) => '<section class="rule-card">' + icon('gear') + '<h2>' + title + '</h2>' + pill(title === '控制策略' ? '默认关闭' : '尚未配置') + '<p>' + help + '</p><span class="muted">编辑流程待设计</span></section>').join('') + '</div>';
}
function forwardingView() {
  return heading('转发配置','复用现有采集点，配置输出去向、目标映射与转发策略。') + empty('尚未配置转发去向','后续分别维护目标通道、点位映射和质量策略；当前原型不建立对外连接或发送数据。','gear',btn('查看采集来源','goto','data-target="channels"','primary'));
}
function publishView() {
  const channels = state.draft.channels.length, files = countFiles();
  const checks = [
    ['工程基本信息','名称已填写','表单已填'],
    ['采集通道',channels + ' 条；连接状态尚未核验',channels ? '待核验' : '待配置'],
    ['点表与来源',files + ' 份文件；尚未解析',files ? '待解析' : '待配置'],
    ...(!forwardOnly ? [['设备与画面','模型、绑定与画面尚未配置','待配置'],['规则策略','按需配置，控制默认关闭','待配置']] : []),
    ['正式配置校验','本轮未执行正式校验','未执行']
  ];
  return heading('检查与发布','分别核对草稿、已发布版本和节点实际版本，保存不会自动生效。',btn('预览检查清单','preview-check')) +
    '<div class="version-grid"><section class="version-card"><h2>当前草稿</h2><strong>' + (dirty() ? '有未保存修改' : '本浏览器评审副本') + '</strong><p>' + esc(savedTime()) + '</p></section><section class="version-card"><h2>已发布版本</h2><strong>尚未核验</strong><p>未读取正式工程的发布版本。</p></section><section class="version-card"><h2>节点实际版本</h2><strong>尚未核验</strong><p>未连接采集节点，不能判断生效状态。</p></section></div>' +
    (state.checked ? '<div class="notice warning"><p>检查清单预览已更新。点表解析、设备绑定与正式校验仍待完成，本次不能发布。</p></div>' : '') +
    '<section class="panel"><div class="panel-heading"><h2>发布前待办</h2>' + pill('尚未具备发布条件','warning') + '</div><ul class="check-list">' + checks.map(([label,help,status]) => '<li class="check-row"><strong>' + label + '</strong><span>' + help + '</span>' + pill(status) + '</li>').join('') + '</ul><div class="publish-bottom"><p>本原型仅展示检查步骤，不创建发布任务或下发配置。</p><button type="button" class="setup-button primary" disabled>确认发布</button></div></section>';
}
function render() {
  renderNav(); const main = $('#setup-main'); main.setAttribute('aria-busy','false');
  if (!state.canEnter || state.loadFailed) {
    main.innerHTML = heading(state.loadFailed ? '暂时无法读取工程' : '无法进入工程配置','读取失败不会被当作没有工程，原有记录不会被覆盖。') + empty('请检查会话或工程记录','可以重新读取当前状态。','info',btn('重新读取','reload','','primary')); return;
  }
  if (state.entry === 'quick' && state.draft) {
    main.innerHTML = quickPage({project:state.project,draft:state.draft,scheme:SCHEMES[currentScheme()],error:state.error,conflict:state.conflict},flowUI()); refreshDirty(); return;
  }
  if (state.entry === 'result' && state.report) {
    main.innerHTML = resultPage({draft:state.draft,scheme:SCHEMES[currentScheme()],report:state.report,acknowledged:state.acknowledged,canMonitor:state.canMonitor},flowUI()); return;
  }
  if (!state.project) {
    main.innerHTML = heading('工程配置','先准备基础资料，再按检查结果完善配置。') + '<section class="setup-empty">' + homeIcon('buildings') + '<h2>开始配置你的工程</h2><p>选择方案，填写名称并添加点表，<br>先生成并检查，需要时再补齐详细配置。</p>' + btn('开始配置','start','','primary') + '<ol class="setup-preview-steps"><li><span>1</span>选择方案</li><li><span>2</span>简洁配置</li><li><span>3</span>确认结果</li></ol></section>'; return;
  }
  const content = {overview,channels:channelsView,space:spaceView,screens:screensView,rules:rulesView,forwarding:forwardingView,publish:publishView};
  main.innerHTML = projectBar() + (state.conflict ? '<div class="notice warning conflict-banner"><p>工程记录已在其他页面改变。请核对最新记录后继续，当前输入暂时保留。</p>' + btn('重新读取','reload','','small') + '</div>' : '') + (state.error ? '<div class="workspace-error" role="alert">' + esc(state.error) + '</div>' : '') +
    '<div id="view-content">' + content[state.view]() + '</div><div id="edit-bar" class="edit-bar" hidden><p>有未保存修改 · 切换配置模块前请保存或放弃</p><div>' + btn('撤销未保存修改','discard') + btn('保存草稿','save','','primary') + '</div></div>';
  refreshDirty();
}
function changeView(view) {
  if (!views.some(([id]) => id === view) || state.view === view) return;
  guardWorkspace(() => { state.entry = 'detail'; state.view = view; state.checked = false; render(); $('#setup-main').scrollTop = 0; $('#view-title')?.focus({preventScroll:true}); });
}
function askLeave(action, save, discard, creation = false) {
  pendingLeave = {action,save,discard};
  $('#leave-title').textContent = creation ? '工程尚未创建' : '还有未保存的修改';
  $('#leave-dialog .dialog-heading p').textContent = creation ? '可以继续创建，或放弃已填写的内容。' : '保存草稿后再离开，或放弃本次修改。';
  $('#leave-save').hidden = creation;
  $('#leave-stay').textContent = creation ? '继续创建' : '继续编辑';
  $('#leave-discard').textContent = creation ? '放弃创建' : '放弃修改';
  $('#leave-dialog').showModal(); $('#leave-stay').focus();
}
function guardWorkspace(action) {
  if (dirty()) askLeave(action, saveDraft, () => resetDraft()); else action();
}
async function saveDraft() {
  if (!state.draft || state.busy) return false;
  const validation = validateName(state.draft.name);
  if (validation.error) { state.error = validation.error; render(); $('#quick-project-name')?.focus(); return false; }
  state.draft.name = validation.name;
  const invalid = state.draft.channels.find(channel => !channel.name.trim());
  if (invalid) { state.error = '请填写通道名称，或移除不需要的通道。'; render(); $('#field-name')?.focus(); return false; }
  state.busy = true; refreshDirty();
  try {
    const commit = () => {
      const current = readProject();
      if (current.raw !== state.raw || (state.project && current.project?.projectId !== state.project.projectId) || (!state.project && current.project)) { state.conflict = true; throw new Error('Changed'); }
      const base = state.project || {reviewSchemaVersion:1,projectId:crypto.randomUUID(),scheme:state.quickScheme,status:'draft',createdAt:new Date().toISOString()};
      if (!allowedSchemes.includes(base.scheme)) throw new Error('Scheme required');
      const onboarding = {schemaVersion:1,kind:'ui-demo',stage:state.entry,signature:state.report?.signature || '',previewConfirmed:state.previewConfirmed};
      const updated = {...base,name:state.draft.name,reviewInputs:{...(base.reviewInputs || {}),channels:state.draft.channels,drawings:state.draft.drawings,reviewOptions:state.draft.review,onboarding},reviewSavedAt:new Date().toISOString()};
      const serialized = JSON.stringify(updated);
      if (serialized.length > 524288) throw new Error('Too large');
      localStorage.setItem(STORAGE_KEY,serialized);
      if (localStorage.getItem(STORAGE_KEY) !== serialized) throw new Error('Unconfirmed');
      state.project = updated; state.raw = serialized; state.baseline = JSON.stringify(state.draft); state.error = '';
    };
    if (navigator.locks) await navigator.locks.request(STORAGE_KEY,commit); else commit();
    render(); announce('评审草稿已保存。文件未解析，运行配置未改变。'); return true;
  } catch {
    state.error = state.conflict ? '记录已变化，未覆盖其他页面的修改。请重新读取后继续。' : '保存失败，输入已保留。请检查浏览器存储后重试。';
    render(); return false;
  } finally { state.busy = false; refreshDirty(); }
}
function flowUI() { return {esc,icon,btn,pill,heading,notice,sizeLabel}; }
function currentScheme() { return state.project?.scheme || state.quickScheme; }
function restoreFlow() {
  state.report = null; state.acknowledged = false; state.previewConfirmed = false;
  state.entry = state.project?.status === 'draft' ? 'quick' : 'detail';
  if (!state.project) { state.entry = 'detail'; return; }
  state.quickScheme = state.project.scheme;
  const saved = state.project.reviewInputs?.onboarding;
  if (saved?.kind === 'ui-demo' && saved.signature === inputSignature(state.draft)) {
    state.report = reviewPlan(state.draft,currentScheme());
    state.previewConfirmed = saved.previewConfirmed === true && !state.report.issues.length;
    state.entry = saved.stage === 'result' ? 'result' : saved.stage === 'detail' || saved.stage === 'preview' ? 'detail' : 'quick';
  } else if (saved?.stage === 'detail') state.entry = 'detail';
  const requested = new URLSearchParams(location.search).get('review');
  if (requested === 'detail') state.entry = 'detail';
  if (requested === 'quick') state.entry = 'quick';
  if (requested === 'detail' || requested === 'quick') {
    const url = new URL(location.href); url.searchParams.delete('review'); history.replaceState(null,'',url);
  }
}
function beginQuick(scheme) {
  state.quickScheme = scheme;
  if (!state.draft) {
    state.draft = {name:'',channels:[],drawings:[],review:normalizeReviewOptions(null)};
    state.draft.channels.push(makeChannel()); state.baseline = JSON.stringify(state.draft);
  }
  state.entry = 'quick'; state.report = null; state.acknowledged = false; state.previewConfirmed = false; state.error = '';
  finishProjectDialog(); render(); $('#setup-main').scrollTop = 0; $('#quick-project-name')?.focus();
}
async function generateReview() {
  const validation = validateName(state.draft?.name || '');
  if (validation.error) { state.error = validation.error; state.entry = 'quick'; render(); $('#quick-project-name')?.focus(); return; }
  state.draft.name = validation.name;
  if (!state.draft.channels.length || !countFiles()) { state.error = '请添加采集通道并选择点表，或使用评审示例资料。'; state.entry = 'quick'; render(); return; }
  state.report = reviewPlan(state.draft,currentScheme()); state.acknowledged = false; state.previewConfirmed = false; state.entry = 'result';
  if (await saveDraft()) { $('#setup-main').scrollTop = 0; $('#view-title')?.focus({preventScroll:true}); }
  else { state.entry = 'quick'; render(); }
}
async function openDetails(issue) {
  if (!state.draft) return;
  const before = state.entry; state.entry = 'detail';
  if (!await saveDraft()) { state.entry = before; render(); return; }
  state.view = issue?.target || 'overview'; state.channelId = issue?.channelId || state.channelId;
  render(); $('#setup-main').scrollTop = 0;
  if (issue?.id === 'connection') { $('.connection-details').open = true; $('#field-host')?.focus(); }
  else if (issue?.id === 'mapping') $('#mapping-unit')?.focus();
  else $('#view-title')?.focus({preventScroll:true});
}
function useSampleInputs() {
  const install = () => {
    state.draft.channels = [
      {id:crypto.randomUUID(),name:'动环采集通道',vendor:'示例厂家 A',protocol:'iec104',host:'192.0.2.10',port:'2404',files:[{id:crypto.randomUUID(),name:'示例-动环点表.xlsx',size:2048,sample:true}]},
      {id:crypto.randomUUID(),name:'消防采集通道',vendor:'示例厂家 B',protocol:'modbus-tcp',host:'192.0.2.20',port:'502',files:[{id:crypto.randomUUID(),name:'示例-消防点表.xlsx',size:1536,sample:true}]}
    ];
    state.draft.review.connectionConfirmed = false; state.draft.review.mappingConfirmed = false; state.draft.review.mappingUnit = '';
    state.channelId = state.draft.channels[0].id; state.report = null; state.error = ''; render();
    announce('已载入示例文件清单，仅用于演示流程，不包含实际点表内容。');
  };
  if (state.draft.channels.length) confirmAction('替换为评审示例资料？','将替换本次草稿的通道与点表清单；已保存副本在再次保存前保持不变。','载入示例',install);
  else install();
}
async function enterRuntimeReview() {
  if (currentScheme() !== 'auxiliary' || !state.canMonitor || !state.acknowledged || !state.report || state.report.issues.length || state.report.signature !== inputSignature(state.draft)) return;
  state.previewConfirmed = true; state.entry = 'preview';
  if (await saveDraft()) location.assign('/review/auxiliary/');
  else { state.entry = 'result'; render(); announce(state.error || '保存失败，请重试。'); }
}
function resolveReviewIssue(kind) {
  if (kind === 'connection') {
    const channel = state.draft.channels[0];
    if (!channel || !channel.protocol || !channel.host.trim() || !/^[0-9]{1,5}$/.test(channel.port) || Number(channel.port) < 1 || Number(channel.port) > 65535) {
      state.error = '请填写协议、装置地址和有效端口，再确认示例通道参数。'; render(); $('.connection-details').open = true; $('#field-host')?.focus(); return;
    }
    state.draft.review.connectionConfirmed = true;
  } else {
    if (state.draft.review.mappingUnit !== 'celsius') { state.error = '示例温度点需要选择摄氏度 ℃，请核对后再确认。'; render(); $('#mapping-unit')?.focus(); return; }
    state.draft.review.mappingConfirmed = true;
  }
  generateReview();
}
function showInfo(kind) {
  const info = kind === 'package' ? ['工程包导入 / 导出','配置迁移入口 · 本轮仅评审入口位置','<ul><li>完整工程包：配置、用户与授权、画面资源、版本及附件。</li><li>导入先检查与预览，确认后登记待启用工程。</li><li>导入不自动替换当前运行配置，启用另行确认。</li></ul><p>本轮不读取、生成或下载实际工程包。</p>']
    : ['完整备份','运行数据恢复入口 · 本轮仅评审入口位置','<p>完整备份在工程配置与资源之外，包含备份边界内已保留的历史、SOE、告警及确认状态、控制记录与审计。</p><p>本轮不执行备份、恢复或现场动作。</p>'];
  $('#info-title').textContent = info[0]; $('#info-description').textContent = info[1]; $('#info-content').innerHTML = info[2];
  document.querySelector('.more-menu')?.removeAttribute('open'); $('#info-dialog').showModal(); $('#info-done').focus();
}
function confirmAction(title, description, label, action) {
  pendingConfirm = action; $('#confirm-title').textContent = title; $('#confirm-description').textContent = description; $('#confirm-action').textContent = label;
  $('#confirm-dialog').showModal(); $('#confirm-cancel').focus();
}
function modalValue() { return JSON.stringify({scheme:modal.scheme,name:$('#project-name').value}); }
function modalDirty() { return $('#project-dialog').open && modalValue() !== modal.baseline; }
function updateModal() {
  const first = !modal.editing && modal.step === 1;
  $('#creation-steps').hidden = modal.editing; $('#scheme-step').hidden = !first; $('#name-step').hidden = first;
  $('#previous-step').hidden = first || modal.editing; $('#next-step').hidden = !first; $('#submit-project').hidden = first;
  $('#next-step').disabled = !modal.scheme;
  $('#step-one').toggleAttribute('aria-current',first); $('#step-two').toggleAttribute('aria-current',!first);
  (first ? $('#step-one') : $('#step-two')).setAttribute('aria-current','step');
  $('#creation-next').hidden = modal.editing; $('#submit-project').textContent = modal.editing ? '保存基本信息' : '创建并进入工作台';
  if (modal.scheme) {
    const scheme = SCHEMES[modal.scheme];
    $('#selected-scheme').innerHTML = icon(scheme.icon) + '<strong>' + scheme.name + '方案</strong><span>' + scheme.subtitle + '</span>';
    $('#project-name').placeholder = '例如：' + scheme.example;
  }
  $('#project-error').textContent = ''; $('#project-name').removeAttribute('aria-invalid');
  $('#project-dialog').scrollTop = 0;
}
function openProject(editing) {
  modal.editing = editing; modal.step = editing ? 2 : 1; modal.scheme = editing ? state.project.scheme : ''; modal.busy = false;
  $('#project-form').reset(); $('#project-name').value = editing ? state.project.name : '';
  $('#project-dialog-title').textContent = editing ? '工程基本信息' : '创建当前工程';
  $('#project-dialog-help').textContent = editing ? '修改名称不改变工程身份与已有配置。' : '选择后进入简洁配置页面，添加点表与可选底图。';
  if (!editing) $('#next-step').textContent = '开始简洁配置';
  $('#scheme-options').innerHTML = allowedSchemes.map(key => {
    const scheme = SCHEMES[key]; return '<label class="scheme-option"><input type="radio" name="scheme" value="' + key + '"><span class="scheme-content">' + icon(scheme.icon) + '<strong>' + scheme.name + '</strong><span>' + scheme.subtitle + '</span><small>' + scheme.description + '</small></span></label>';
  }).join('');
  updateModal(); modal.baseline = modalValue(); $('#project-dialog').showModal();
  (editing ? $('#project-name') : $('#scheme-options input'))?.focus();
}
function finishProjectDialog() { $('#project-dialog').close(); $('#project-name').value = ''; $('#save-draft')?.focus(); }
function closeProject() {
  if (modal.busy) return;
  if (modalDirty()) askLeave(() => finishProjectDialog(), submitProject, () => {}, !modal.editing);
  else finishProjectDialog();
}
async function submitProject(event) {
  event?.preventDefault();
  if (modal.busy || (!modal.editing && modal.step !== 2)) return false;
  const validation = validateName($('#project-name').value);
  if (validation.error) { $('#project-error').textContent = validation.error; $('#project-name').setAttribute('aria-invalid','true'); $('#project-name').focus(); return false; }
  modal.busy = true; $('#submit-project').disabled = true;
  try {
    if (modal.editing) {
      const previousName = state.draft.name; state.draft.name = validation.name;
      if (!await saveDraft()) { state.draft.name = previousName; $('#project-error').textContent = state.error || '无法保存基本信息。'; return false; }
    } else {
      const commit = () => {
        const current = readProject();
        if (current.project) { state.project = current.project; state.raw = current.raw; resetDraft(); return; }
        const project = {reviewSchemaVersion:1,projectId:crypto.randomUUID(),name:validation.name,scheme:modal.scheme,status:'draft',createdAt:new Date().toISOString()};
        const serialized = JSON.stringify(project); localStorage.setItem(STORAGE_KEY,serialized);
        if (localStorage.getItem(STORAGE_KEY) !== serialized) throw new Error('Unconfirmed');
        state.project = project; state.raw = serialized; resetDraft();
      };
      if (navigator.locks) await navigator.locks.request(STORAGE_KEY,commit); else commit();
      state.view = 'overview'; state.loadFailed = false; render();
      announce('已进入当前工程工作台，可以分步配置。尚未发布。');
    }
    finishProjectDialog(); $('#view-title')?.focus({preventScroll:true}); return true;
  } catch { $('#project-error').textContent = '无法创建评审工程，已填写内容保留，请重试。'; return false; }
  finally { modal.busy = false; $('#submit-project').disabled = false; }
}
function pick(input) { input.value = ''; input.click(); }
function makeChannel() {
  let number = state.draft.channels.length + 1;
  while (state.draft.channels.some(channel => channel.name === '采集通道 ' + number)) number += 1;
  return {id:crypto.randomUUID(),name:'采集通道 ' + number,vendor:'',protocol:'',host:'',port:'',files:[]};
}
function perform(action, button) {
  if (action === 'start') { const current = readProject(); if (current.project) load(); else openProject(false); }
  else if (action === 'goto') changeView(button.dataset.target);
  else if (action === 'quick') guardWorkspace(() => { state.entry = 'quick'; render(); $('#setup-main').scrollTop = 0; });
  else if (action === 'show-result' && state.report) { state.entry = 'result'; render(); }
  else if (action === 'open-details') openDetails();
  else if (action === 'generate') generateReview();
  else if (action === 'sample-inputs') useSampleInputs();
  else if (action === 'choose-type') openProject(false);
  else if (action === 'repair') openDetails(state.report?.issues.find(issue => issue.id === button.dataset.issue));
  else if (action === 'resolve-connection') resolveReviewIssue('connection');
  else if (action === 'resolve-mapping') resolveReviewIssue('mapping');
  else if (action === 'enter-runtime') enterRuntimeReview();
  else if (action === 'return-runtime' && state.previewConfirmed && state.canMonitor && state.report?.signature === inputSignature(state.draft)) location.assign('/review/auxiliary/');
  else if (action === 'quick-add-channel') { const channel = makeChannel(); state.draft.channels.push(channel); render(); $('#quick-name-' + channel.id)?.focus(); }
  else if (action === 'quick-points') { state.channelId = button.dataset.id; pick($('#point-file-input')); }
  else if (action === 'quick-remove-channel') { state.draft.channels = state.draft.channels.filter(channel => channel.id !== button.dataset.id); state.channelId = state.draft.channels[0]?.id || null; render(); }
  else if (action === 'quick-remove-file') { const channel = state.draft.channels.find(item => item.id === button.dataset.channel); if (channel) channel.files = channel.files.filter(file => file.id !== button.dataset.id); render(); }
  else if (action === 'save') saveDraft();
  else if (action === 'reload') guardWorkspace(() => initialize());
  else if (action === 'project-info') guardWorkspace(() => openProject(true));
  else if (action === 'package' || action === 'backup') showInfo(action);
  else if (action === 'discard') confirmAction('撤销未保存修改？','恢复到上次保存的评审草稿，当前未保存的输入将被丢弃。','撤销修改',() => { resetDraft(); render(); });
  else if (action === 'add-channel') {
    const channel = makeChannel(); state.view = 'channels'; state.draft.channels.push(channel); state.channelId = channel.id; render(); $('#field-name')?.focus(); $('#field-name')?.select();
  } else if (action === 'select-channel') { state.channelId = button.dataset.id; render(); }
  else if (action === 'remove-channel') {
    const channel = activeChannel(); if (!channel) return;
    confirmAction('移除这条通道？','从评审草稿中移除“' + channel.name + '”及其文件清单；保存前可撤销，不影响现场。','移除通道',() => { state.draft.channels = state.draft.channels.filter(item => item.id !== channel.id); state.channelId = state.draft.channels[0]?.id || null; render(); });
  } else if (action === 'choose-points') pick($('#point-file-input'));
  else if (action === 'replace-file') { replacingFile = {channelId:state.channelId,fileId:button.dataset.id}; pick($('#point-replace-input')); }
  else if (action === 'remove-file') { const channel = activeChannel(); channel.files = channel.files.filter(file => file.id !== button.dataset.id); render(); }
  else if (action === 'choose-drawings') pick($('#drawing-file-input'));
  else if (action === 'remove-drawing') { state.draft.drawings = state.draft.drawings.filter(file => file.id !== button.dataset.id); render(); }
  else if (action === 'preview-check') { state.checked = true; render(); }
}
$('#setup-main').addEventListener('click',event => {
  const button = event.target.closest('button[data-action]'); if (!button || button.disabled) return;
  try { perform(button.dataset.action,button); } catch { announce('无法完成操作，原记录已保留，请重新读取。'); }
});
$('#engineering-nav').addEventListener('click',event => { const button = event.target.closest('button'); if (!button || button.disabled) return; if (button.dataset.view) changeView(button.dataset.view); else perform(button.dataset.action,button); });
$('#setup-main').addEventListener('input',event => {
  const input = event.target;
  if (input.id === 'review-acknowledge') { state.acknowledged = input.checked; render(); $('#review-acknowledge')?.focus(); return; }
  if (input.id === 'quick-project-name') state.draft.name = input.value;
  else if (input.id === 'review-scenario') { state.draft.review = {...normalizeReviewOptions({scenario:input.value})}; }
  else if (input.id === 'mapping-unit') { state.draft.review.mappingUnit = input.value; state.draft.review.mappingConfirmed = false; }
  else if (input.dataset.quickChannel) {
    const channel = state.draft.channels.find(item => item.id === input.dataset.quickChannel);
    if (!channel || !['name','vendor'].includes(input.dataset.field)) return;
    channel[input.dataset.field] = input.value;
  }
  else if (input.dataset.scope === 'channel') {
    const channel = activeChannel(); if (!channel || !['name','vendor','protocol','host','port'].includes(input.dataset.field)) return;
    channel[input.dataset.field] = input.value;
    if (['protocol','host','port'].includes(input.dataset.field)) state.draft.review.connectionConfirmed = false;
    if (input.dataset.field === 'name') {
      $('#channel-detail-title').textContent = channel.name || '未命名通道';
      document.querySelector('[data-channel-label="' + channel.id + '"]').textContent = channel.name || '未命名通道';
    }
  } else if (input.dataset.drawing) {
    const drawing = state.draft.drawings.find(file => file.id === input.dataset.drawing);
    if (!drawing || !['location','screen'].includes(input.dataset.field)) return;
    drawing[input.dataset.field] = input.value;
  } else return;
  state.error = ''; state.checked = false; refreshDirty();
});
$('#point-file-input').addEventListener('change',event => {
  const channel = activeChannel(); if (!channel) return;
  for (const file of event.target.files) {
    if (!channel.files.some(item => item.name === file.name && item.size === file.size)) channel.files.push({id:crypto.randomUUID(),name:file.name,size:file.size,sample:false});
  }
  render();
});
$('#point-replace-input').addEventListener('change',event => {
  const file = event.target.files[0], target = replacingFile; replacingFile = null; if (!file || !target) return;
  const channel = state.draft.channels.find(item => item.id === target.channelId);
  const index = channel?.files.findIndex(item => item.id === target.fileId);
  if (index >= 0) channel.files[index] = {id:target.fileId,name:file.name,size:file.size,sample:false};
  render();
});
$('#drawing-file-input').addEventListener('change',event => {
  for (const file of event.target.files) state.draft.drawings.push({id:crypto.randomUUID(),name:file.name,size:file.size,sample:false,location:'',screen:''});
  render();
});
$('#scheme-options').addEventListener('change',event => { if (allowedSchemes.includes(event.target.value)) { modal.scheme = event.target.value; $('#next-step').disabled = false; } });
$('#next-step').addEventListener('click',() => { if (modal.scheme) beginQuick(modal.scheme); });
$('#previous-step').addEventListener('click',() => { modal.step = 1; updateModal(); $('#scheme-options input:checked')?.focus(); });
$('#project-form').addEventListener('submit',submitProject);
$('#project-name').addEventListener('input',() => { $('#project-error').textContent = ''; $('#project-name').removeAttribute('aria-invalid'); });
$('#close-project').addEventListener('click',closeProject); $('#cancel-project').addEventListener('click',closeProject);
$('#project-dialog').addEventListener('cancel',event => { event.preventDefault(); closeProject(); });
$('#leave-stay').addEventListener('click',() => { pendingLeave = null; $('#leave-dialog').close(); });
$('#leave-dialog').addEventListener('cancel',() => { pendingLeave = null; });
$('#leave-discard').addEventListener('click',() => { const pending = pendingLeave; pendingLeave = null; $('#leave-dialog').close(); if (pending) { pending.discard(); pending.action(); } });
$('#leave-save').addEventListener('click',async() => { const pending = pendingLeave; pendingLeave = null; $('#leave-dialog').close(); if (pending && await pending.save()) pending.action(); });
$('#confirm-cancel').addEventListener('click',() => { pendingConfirm = null; $('#confirm-dialog').close(); });
$('#confirm-dialog').addEventListener('cancel',() => { pendingConfirm = null; });
$('#confirm-action').addEventListener('click',() => { const action = pendingConfirm; pendingConfirm = null; $('#confirm-dialog').close(); action?.(); });
$('#close-info').addEventListener('click',() => $('#info-dialog').close()); $('#info-done').addEventListener('click',() => $('#info-dialog').close());
document.querySelectorAll('[data-leave-link]').forEach(link => link.addEventListener('click',event => { if (dirty()) { event.preventDefault(); guardWorkspace(() => location.assign(link.getAttribute('href'))); } }));
$('#logout').addEventListener('click',() => guardWorkspace(async() => {
  $('#logout').disabled = true;
  try { const response = await fetch('/api/v1/auth/logout',{method:'POST',credentials:'same-origin'}); if (!response.ok) throw new Error('Logout'); location.assign('/login'); }
  catch { $('#logout').disabled = false; announce('退出失败，请重试。'); }
}));
$('#reset-review').addEventListener('click',() => {
  if (!state.canEnter) return;
  $('#review-tools').removeAttribute('open');
  confirmAction('重置本地评审工程？','仅清除本浏览器的评审副本，不影响其他原型、正式工程或运行配置。','重置评审副本',() => {
    try { localStorage.removeItem(STORAGE_KEY); state.view = 'overview'; load(); announce('已返回首次配置入口。'); }
    catch { announce('重置失败，原记录保留。'); }
  });
});
window.addEventListener('beforeunload',event => { if (dirty() || modalDirty()) { event.preventDefault(); event.returnValue = ''; } });
window.addEventListener('storage',event => {
  if (event.key !== STORAGE_KEY && event.key !== null) return;
  if (dirty() || modalDirty()) { state.conflict = true; announce('工程记录已在其他页面改变，当前输入已保留。'); if (!$('#project-dialog').open) render(); }
  else load();
});
async function initialize() {
  try {
    const response = await fetch('/api/v1/auth/me',{credentials:'same-origin',cache:'no-store'});
    if (response.status === 401) { location.assign('/login'); return; }
    if (!response.ok) throw new Error('Session unavailable');
    const session = await response.json();
    state.canMonitor = Array.isArray(session.availableWorkspaces) && session.availableWorkspaces.some(item => item.id === 'ops' && item.entryPath === '/ops');
    state.canEnter = Array.isArray(session.availableWorkspaces) && session.availableWorkspaces.some(item => item.id === 'engineering' && item.entryPath === '/engineering');
    $('#session-name').textContent = session.user?.displayName || '示例用户'; $('#logout').disabled = false;
    if (!state.canEnter) { render(); return; } load();
  } catch { state.canEnter = false; render(); }
}
initialize();
