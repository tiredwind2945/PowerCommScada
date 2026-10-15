// UI-only onboarding scenarios. Never parse files, grant authority, or activate a real project.
export const REVIEW_SCENARIOS = Object.freeze({
  ready:'条件齐全，直接进入（演示）',
  connection:'需要补充通道参数（演示）',
  mapping:'需要确认点位映射（演示）'
});
export function normalizeReviewOptions(value) {
  return {
    scenario:Object.hasOwn(REVIEW_SCENARIOS,value?.scenario) ? value.scenario : 'ready',
    connectionConfirmed:value?.connectionConfirmed === true,
    mappingUnit:['celsius','percent'].includes(value?.mappingUnit) ? value.mappingUnit : '',
    mappingConfirmed:value?.mappingConfirmed === true
  };
}
export function inputSignature(draft) { return JSON.stringify(draft); }
export function reviewPlan(draft, scheme) {
  const issues = [];
  const channels = draft.channels;
  if (!channels.length) issues.push({id:'channels',label:'尚未配置采集来源',help:'至少添加一条通道和一份点表。',target:'channels'});
  for (const channel of channels) {
    if (!channel.name.trim() || !channel.files.length) issues.push({id:'files-' + channel.id,label:(channel.name || '未命名通道') + '缺少点表资料',help:'补充通道名称并选择点表；本轮只记录文件清单。',target:'channels',channelId:channel.id});
  }
  if (draft.review.scenario === 'connection' && !draft.review.connectionConfirmed && channels[0]) {
    issues.push({id:'connection',label:'核对采集通道的连接参数',help:'请补齐或核对通信协议、装置地址和端口，再确认此项。此缺项为评审场景。',target:'channels',channelId:channels[0].id});
  }
  if (draft.review.scenario === 'mapping' && !draft.review.mappingConfirmed) {
    issues.push({id:'mapping',label:'确认一项示例点位映射',help:'示例温度点的单位待确认。不是从所选点表解析出的真实问题。',target:'channels',channelId:channels[0]?.id});
  }
  return {
    schemaVersion:1,kind:'ui-demo',scheme,issues,
    channelCount:channels.length,fileCount:channels.reduce((sum,channel) => sum + channel.files.length,0),
    drawingCount:draft.drawings.length,signature:inputSignature(draft)
  };
}
export function quickPage(state, ui) {
  const {esc,icon,btn,pill,heading,notice,sizeLabel} = ui;
  const {draft,scheme,project,error,conflict} = state;
  const groups = draft.channels.length ? draft.channels.map((channel,index) => '<section class="quick-source"><div class="quick-source-heading"><strong>采集来源 ' + (index + 1) + '</strong>' + btn('移除','quick-remove-channel','data-id="' + channel.id + '"','small') + '</div><div class="field-grid"><label class="field" for="quick-name-' + channel.id + '">通道名称<input id="quick-name-' + channel.id + '" type="text" maxlength="128" data-quick-channel="' + channel.id + '" data-field="name" value="' + esc(channel.name) + '" placeholder="例如：动环采集通道"></label><label class="field" for="quick-vendor-' + channel.id + '">厂家 / 采集装置 <span>选填</span><input id="quick-vendor-' + channel.id + '" type="text" maxlength="128" data-quick-channel="' + channel.id + '" data-field="vendor" value="' + esc(channel.vendor) + '" placeholder="例如：厂家 A"></label></div><div class="quick-file-line"><div>' + (channel.files.length ? channel.files.map(file => '<span class="quick-file-chip">' + icon('points') + '<span>' + esc(file.name) + '</span><button type="button" class="icon-button" data-action="quick-remove-file" data-channel="' + channel.id + '" data-id="' + file.id + '" aria-label="移除' + esc(file.name) + '">' + icon('close') + '</button></span>').join('') : '<span class="muted">尚未选择点表，可一次选择多份文件</span>') + '</div>' + btn(channel.files.length ? '继续添加点表' : '选择点表文件','quick-points','data-id="' + channel.id + '"','small') + '</div></section>').join('') : '<div class="empty-inline">按采集装置添加来源，每条通道可以关联多份厂家点表。</div>';
  const cad = draft.drawings.length ? draft.drawings.map(file => '<span class="quick-file-chip">' + icon('copy') + '<span>' + esc(file.name) + '</span><button type="button" class="icon-button" data-action="remove-drawing" data-id="' + file.id + '" aria-label="移除' + esc(file.name) + '">' + icon('close') + '</button></span>').join('') : '<p class="muted">没有 CAD 也能继续，先使用设备列表与卡片视图。</p>';
  return '<div class="quick-page">' + heading(scheme.name + '工程配置','先准备采集来源，生成结果后再决定是否需要详细配置。',btn('详细配置','open-details')) +
    '<ol class="quick-progress" aria-label="工程初始化步骤"><li class="done">1 选择方案</li><li aria-current="step">2 简洁配置</li><li>3 确认生成结果</li></ol>' +
    notice('网页流程演示：不读取所选文件，生成结果由下方“评审场景”演示，不代表真实解析或运行。') +
    (error ? '<p class="workspace-error" role="alert">' + esc(error) + '</p>' : '') +
    (conflict ? '<div class="notice warning"><p>工程记录已在其他页面改变。请重新读取，当前输入暂时保留。</p>' + btn('重新读取','reload','','small') + '</div>' : '') +
    '<section class="panel quick-basics"><div class="panel-body"><div class="quick-basics-row"><label class="field" for="quick-project-name">工程名称 <span>必填</span><input id="quick-project-name" type="text" maxlength="64" value="' + esc(draft.name) + '" placeholder="例如：北山站辅控工程" aria-describedby="quick-help"></label><div class="quick-scheme">' + icon(scheme.icon) + '<span>' + scheme.name + '方案</span>' + (!project ? '<button type="button" class="text-button" data-action="choose-type">更换方案</button>' : '') + '</div></div><p id="quick-help" class="muted">名称、采集来源与点表先填，设备空间和业务策略可以后续完善。</p></div></section>' +
    '<section class="panel secondary-panel"><div class="panel-heading"><div><h2>采集来源与点表</h2><p class="muted">一个工程可有多条通道，每条通道可有多份点表。</p></div>' + btn('添加采集通道','quick-add-channel','','small') + '</div><div class="panel-body quick-sources">' + groups + '</div></section>' +
    '<section class="panel secondary-panel"><div class="panel-heading"><div><h2>CAD 底图 <span class="muted">可选</span></h2><p class="muted">设备位置可以稍后调整，不阻塞进入预览。</p></div>' + btn(draft.drawings.length ? '添加 CAD 文件' : '选择 CAD 文件','choose-drawings','','small') + '</div><div class="panel-body quick-cad">' + cad + '</div></section>' +
    '<details class="quick-review-tools"><summary>评审场景 · 仅用于体验流程分支</summary><div class="field-grid"><label class="field" for="review-scenario">演示检查结果<select id="review-scenario">' + Object.entries(REVIEW_SCENARIOS).map(([id,label]) => '<option value="' + id + '" ' + (draft.review.scenario === id ? 'selected' : '') + '>' + label + '</option>').join('') + '</select></label><div><p class="muted">示例资料与所选文件互不混淆，所有读数仍来自内置演示数据。</p>' + btn('使用示例资料','sample-inputs','','small') + '</div></div></details>' +
    '<div class="quick-actions"><p class="muted">无需在首次配置时填完全部工程内容。</p><div>' + btn('保存草稿','save','' + (!draft.name.trim() ? 'disabled' : '')) + btn('生成并检查','generate','','primary') + '</div></div></div>';
}
export function resultPage(state, ui) {
  const {esc,icon,btn,pill,heading,notice} = ui;
  const {report,scheme,acknowledged,canMonitor} = state;
  const blocked = report.issues.length > 0;
  const summary = [['采集通道',report.channelCount,'条'],['点表文件',report.fileCount,'份'],['可选底图',report.drawingCount,'份']];
  const issues = report.issues.map((issue,index) => '<li class="task-row"><span class="task-index">' + (index + 1) + '</span><div><strong>' + esc(issue.label) + '</strong><p>' + esc(issue.help) + '</p></div>' + btn('去补齐','repair','data-issue="' + issue.id + '"','small primary') + '</li>').join('');
  const auxiliary = report.scheme === 'auxiliary';
  return '<div class="quick-page">' + heading('生成结果',blocked ? '有 ' + report.issues.length + ' 项需要补充，已填资料会继续保留。' : '此演示场景没有阻断项，可以确认后进入预览。',btn('返回简洁配置','quick')) +
    '<ol class="quick-progress" aria-label="工程初始化步骤"><li class="done">1 选择方案</li><li class="done">2 简洁配置</li><li aria-current="step">3 确认生成结果</li></ol>' +
    notice('以下为流程演示结果：未解析点表、未生成真实设备或画面，也未核验现场连接。') +
    '<div class="result-summary">' + summary.map(([label,value,unit]) => '<div class="stat-card"><div class="stat-top">' + label + '</div><div class="stat-value">' + value + '<span>' + unit + '</span></div><p>按本次填写的文件清单统计</p></div>').join('') + '</div>' +
    '<section class="panel"><div class="panel-heading"><h2>' + (blocked ? '需要补齐的事项' : '生成摘要') + '</h2>' + pill(blocked ? '待补齐' : '演示条件已满足',blocked ? 'warning' : '') + '</div>' +
    (blocked ? '<ol class="task-list">' + issues + '</ol>' : '<div class="panel-body"><ul class="result-checks"><li>' + icon('check') + '<span>通道与点表清单已保存，设备模板匹配通过（演示）。</span></li><li>' + icon('check') + '<span>业务页面已准备为内置示例预览，未从文件提取实际点位。</span></li><li>' + icon('check') + '<span>' + (report.drawingCount ? '底图转换和设备定位可后续完善。' : '未提供 CAD，预览先采用设备卡片与列表。') + '</span></li><li>' + icon('info') + '<span>控制与联动保持关闭，不连接现场或对外转发。</span></li></ul></div>') +
    '</section><div class="result-bottom">' + (blocked ? '<p class="muted">点击问题可以直达对应配置，无需重建工程或重新选择文件。</p><div>' + btn('进入完整工作台','open-details') + btn('重新检查','generate','','primary') + '</div>' :
      '<div><label class="review-ack"><input type="checkbox" id="review-acknowledge" ' + (acknowledged ? 'checked' : '') + '>我已核对上述演示摘要；模拟启用不会连接现场。</label><p class="muted">' + (auxiliary ? (canMonitor ? '接下来进入辅控演示页面，示例设备读数与所选点表无关。' : '当前会话没有运行监控入口，可保留草稿继续配置。') : '本轮以辅控为预览目标，转发与集控继续在工程工作台配置。') + '</p></div><div>' + btn('继续详细配置','open-details') + btn(auxiliary ? '确认并启用（演示）' : '确认并进入工作台',auxiliary ? 'enter-runtime' : 'open-details',(!acknowledged || (auxiliary && !canMonitor)) ? 'disabled' : '','primary') + '</div>') + '</div></div>';
}
export function repairPanel(draft, ui) {
  const {esc,btn,pill} = ui;
  if (draft.review.scenario === 'connection' && !draft.review.connectionConfirmed) {
    return '<section class="panel repair-panel"><div class="panel-heading"><h2>当前待补事项：核对通道连接参数</h2>' + pill('演示缺项','warning') + '</div><div class="panel-body"><p class="muted">在下方“连接参数”中填写或核对协议、地址和端口，确认后重新检查。本轮只核对表单，不连接装置。</p>' + btn('确认通道参数并重新检查','resolve-connection','','primary') + '</div></section>';
  }
  if (draft.review.scenario === 'mapping' && !draft.review.mappingConfirmed) {
    return '<section class="panel repair-panel"><div class="panel-heading"><h2>当前待补事项：确认示例点位映射</h2>' + pill('演示缺项','warning') + '</div><div class="panel-body"><p class="muted">示例点 P-DEMO-001「控制室温度」的单位待确认。该点不来自所选点表。</p><div class="repair-fields"><label class="field" for="mapping-unit">示例温度点单位<select id="mapping-unit"><option value="">请选择</option><option value="celsius" ' + (draft.review.mappingUnit === 'celsius' ? 'selected' : '') + '>摄氏度 ℃</option><option value="percent" ' + (draft.review.mappingUnit === 'percent' ? 'selected' : '') + '>百分比 %</option></select></label>' + btn('确认映射并重新检查','resolve-mapping','','primary') + '</div></div></section>';
  }
  return '';
}
