// Adapter for the existing auxiliary demo only. This is not an activation or runtime API.
import {STORAGE_KEY,parseProject} from './project-setup-model.mjs';
const app = document.querySelector('#app');
function readContext() {
  const raw = localStorage.getItem(STORAGE_KEY);
  if (!raw || raw.length > 524288) throw new Error('No review context');
  const project = parseProject(raw), inputs = project?.reviewInputs, flow = inputs?.onboarding;
  const signature = JSON.stringify({name:project.name,channels:inputs?.channels,drawings:inputs?.drawings,review:inputs?.reviewOptions});
  if (project.scheme !== 'auxiliary' || flow?.kind !== 'ui-demo' || flow.previewConfirmed !== true || flow.signature !== signature) throw new Error('Review confirmation required');
  return project;
}
function showUnavailable() {
  const panel = document.createElement('section'); panel.className = 'review-gate-message';
  const title = document.createElement('h1'); title.textContent = '请先确认工程生成结果';
  const note = document.createElement('p'); note.textContent = '辅控流程预览需要有效的评审工程上下文与运行监控入口。';
  const link = document.createElement('a'); link.href = '/engineering'; link.textContent = '返回工程配置';
  panel.append(title,note,link); document.body.append(panel); if (app) app.hidden = true;
}
try {
  const response = await fetch('/api/v1/auth/me',{credentials:'same-origin',cache:'no-store'});
  if (!response.ok) throw new Error('Session unavailable');
  const session = await response.json();
  if (!session.availableWorkspaces?.some(item => item.id === 'ops' && item.entryPath === '/ops')) throw new Error('No ops entry');
  const project = readContext();
  const banner = document.createElement('aside'); banner.id = 'review-entry-banner'; banner.setAttribute('aria-label','工程流程演示');
  const title = document.createElement('strong'); title.textContent = project.name + ' · 模拟启用'; title.title = project.name;
  const note = document.createElement('span'); note.textContent = '内置示例数据，非点表生成；未连接现场。';
  const link = document.createElement('a'); link.href = '/engineering?review=detail'; link.textContent = '工程配置';
  banner.append(title,note,link); document.body.prepend(banner);
  document.documentElement.classList.remove('review-gated');
  document.title = project.name + ' · 辅控流程预览';
  if (!project.reviewInputs.drawings.length) {
    document.querySelector('[data-overview-layout="cards"]')?.click();
    if (typeof window.setDefaultModuleMode === 'function') window.setDefaultModuleMode('cards');
  }
  document.addEventListener('click',event => {
    if (!event.target.closest('.topbar .workspace [data-action="config"]')) return;
    event.preventDefault(); event.stopImmediatePropagation(); location.assign('/engineering?review=detail');
  },true);
  window.addEventListener('storage',event => {
    if (event.key !== STORAGE_KEY && event.key !== null) return;
    try { readContext(); } catch { location.assign('/engineering'); }
  });
} catch { showUnavailable(); }

