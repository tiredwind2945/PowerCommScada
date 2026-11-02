import {createScadaRequester} from '../../shared/http/scada-http.mjs';
import {validId} from '../identity/model.mjs';

// Resolve the sole authorized project before requesting a published point scope.
// An unavailable directory is never evidence that the project is unpublished.
export async function readCurrentProject({projectId = '', signal, request = createScadaRequester()} = {}) {
  let projects, more;
  try {
    const body = await request('/api/v1/projects?limit=2', {signal});
    if (body.schemaVersion !== '1' || !Array.isArray(body.projects)) throw Error('当前工程响应无法核验。');
    projects = body.projects; more = body.nextAfterProjectId;
  } catch (error) {
    if (error.status !== 403) throw error;
    // Runtime-only roles do not need engineering-directory permission.
    const body = await request('/api/v1/runtime/catalog/projects?purpose=realtime&limit=2', {signal});
    if (body.schemaVersion !== 1 || !Array.isArray(body.projects)) throw Error('当前工程响应无法核验。');
    projects = body.projects; more = body.nextAfterProjectId;
    if (!projects.length) throw Error('暂无可读取的运行工程，请联系工程管理员核验发布状态与访问权限。');
  }
  if (!projects.length) return null;
  if (projects.length !== 1 || more || !validId(projects[0]?.projectId)
      || (projectId && projects[0].projectId !== projectId)) throw Error('工程上下文异常，请重新核验当前工程。');
  const project = projects[0];
  if (!(project.activeRevisionId === null || validId(project.activeRevisionId))
      || !['active', 'pending_activation'].includes(project.status)) throw Error('当前工程状态无法核验，请联系工程管理员。');
  return project;
}
