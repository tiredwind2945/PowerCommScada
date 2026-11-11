import {validateScene} from './model.mjs';

const validId = value => typeof value === 'string' && /^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$/.test(value);
const validVersion = value => typeof value === 'string' && /^(0|[1-9][0-9]{0,19})$/.test(value)
  && BigInt(value) <= 18446744073709551615n;
const clone = value => structuredClone(value);

/** A stopped install never implies that the already saved screens were rolled back. */
export class ScreenTemplateInstallError extends Error {
  constructor(message, {confirmedScreens = [], revisionRowVersion, failedScreenId = '',
    stage = 'preflight', resultUnknown = false, cause} = {}) {
    super(message, {cause});
    this.name = 'ScreenTemplateInstallError';
    this.confirmedScreens = clone(confirmedScreens);
    this.revisionRowVersion = revisionRowVersion;
    this.failedScreenId = failedScreenId;
    this.stage = stage;
    this.resultUnknown = resultUnknown;
  }
}

export function preflightScreenTemplatePack(pack, page, client) {
  if (!page || page.schemaVersion !== 1 || !validId(page.projectId) || !validId(page.revisionId)
    || !validVersion(page.revisionRowVersion) || !Array.isArray(page.screens)
    || page.screens.some(screen => !validId(screen?.screenId) || !validVersion(screen.rowVersion)))
    throw new Error('请先重新读取有效的工程画面列表。');
  if (!client || typeof client.save !== 'function') throw new Error('缺少画面保存客户端。');
  if (!pack || typeof pack.templateId !== 'string' || !pack.templateId.trim()
    || !validId(pack.homeScreenId) || !Array.isArray(pack.scenes) || !pack.scenes.length)
    throw new Error('模板套包或首页标识无效。');
  if (page.screens.length + pack.scenes.length > 100) throw new Error('工程画面总数不能超过 100 个。');
  const existing = new Set(page.screens.map(screen => screen.screenId));
  const ids = new Set();
  for (const scene of pack.scenes) {
    const errors = validateScene(scene);
    if (errors.length) throw new Error(`模板画面「${scene?.name || scene?.screenId || '未命名'}」无效：${errors[0]}`);
    if (scene.projectId !== page.projectId) throw new Error('模板画面与当前工程不一致。');
    if (ids.has(scene.screenId)) throw new Error(`模板画面 ID 重复：${scene.screenId}`);
    if (existing.has(scene.screenId)) throw new Error(`画面 ID 已存在：${scene.screenId}。请修改模板 ID 前缀后创建，已有画面不会被覆盖。`);
    ids.add(scene.screenId);
  }
  if (!ids.has(pack.homeScreenId)) throw new Error('模板首页不在套包中。');
  for (const scene of pack.scenes) for (const element of scene.elements)
    if (element.linkScreenId && !ids.has(element.linkScreenId))
      throw new Error(`画面「${scene.name}」的跳转目标不在模板套包中：${element.linkScreenId}`);
}

function checkSaved(result, scene, page) {
  if (!result || result.schemaVersion !== 1 || result.projectId !== page.projectId
    || result.revisionId !== page.revisionId || !validVersion(result.revisionRowVersion)
    || !validVersion(result.rowVersion) || !result.scene || result.scene.screenId !== scene.screenId
    || result.scene.projectId !== page.projectId || validateScene(result.scene).length)
    throw new Error('保存响应的画面、范围或版本无效，请重新读取核验。');
}

function abortIfRequested(signal) {
  if (signal?.aborted) {
    const error = new Error('模板创建已中断。');
    error.name = 'AbortError';
    throw error;
  }
}

/**
 * Production callers supply saveAtomic so every scene and navigation link is
 * committed together. The sequential fallback remains for legacy adapters and
 * their reconciliation fixtures; it never implies atomicity or publication.
 */
export async function installScreenTemplatePack({pack, page, client, signal, onProgress, onSaved, saveAtomic}) {
  let input, currentPage;
  try {
    preflightScreenTemplatePack(pack, page, client);
    input = clone(pack);
    currentPage = clone(page);
  } catch (cause) {
    throw new ScreenTemplateInstallError(`模板套包校验失败：${cause.message || '输入无效。'}`, {
      revisionRowVersion: page?.revisionRowVersion, cause
    });
  }
  if (saveAtomic) {
    try {
      const result=await saveAtomic(input.scenes,currentPage.revisionRowVersion,signal);
      const details=input.scenes.map((scene,i)=>({schemaVersion:1,projectId:page.projectId,revisionId:page.revisionId,revisionRowVersion:result.revisionRowVersion,rowVersion:result.screens[i].rowVersion,scene}));
      for(const detail of details)await onSaved?.(clone(detail));
      return {page:{...page,revisionRowVersion:result.revisionRowVersion,screens:[...page.screens,...details.map(d=>({screenId:d.scene.screenId,name:d.scene.name,rowVersion:d.rowVersion}))]},home:details.find(d=>d.scene.screenId===input.homeScreenId)};
    }catch(cause){throw new ScreenTemplateInstallError('整套画面保存未完成，请查询原操作号',{stage:cause.screenBatchNotSubmitted?'preflight':'create',resultUnknown:!cause.screenBatchNotSubmitted&&![400,401,403,409,413,422].includes(cause.status),cause});}
  }
  const confirmed = new Map();
  const savedDetails = new Map();

  async function saveOne(scene, expectedScreenRowVersion, stage, completed, total) {
    let dispatched = false, acknowledged = false;
    try {
      abortIfRequested(signal);
      await onProgress?.({stage, completed, total, screenId: scene.screenId, name: scene.name});
      abortIfRequested(signal);
      dispatched = true;
      const result = await client.save(clone(scene), expectedScreenRowVersion,
        currentPage.revisionRowVersion, signal);
      checkSaved(result, scene, currentPage);
      const detail = clone(result);
      const summary = {screenId: scene.screenId, name: detail.scene.name, rowVersion: detail.rowVersion};
      confirmed.set(scene.screenId, summary);
      savedDetails.set(scene.screenId, detail);
      currentPage = {...currentPage, revisionRowVersion: detail.revisionRowVersion,
        screens: [...currentPage.screens.filter(screen => screen.screenId !== scene.screenId), summary]};
      acknowledged = true;
      await onSaved?.(clone(detail));
      await onProgress?.({stage, completed: completed + 1, total, screenId: scene.screenId, name: scene.name});
    } catch (cause) {
      const status = cause?.status;
      const resultUnknown = dispatched && !acknowledged
        && (cause?.name === 'AbortError' || status === 0 || status >= 500 || !Number.isInteger(status));
      const progress = confirmed.size ? `已确认保存 ${confirmed.size} 个画面，草稿已保留。` : '尚未确认保存任何画面。';
      const next = resultUnknown
        ? '当前画面的保存结果待核验，请重新读取工程画面列表核对后再编辑，勿重复创建。'
        : '请重新读取核验；已保存画面的跳转可在现有编辑器中补全。';
      throw new ScreenTemplateInstallError(`模板创建停止：${stage === 'create' ? '创建' : '补全跳转'}「${scene.name}」失败。${progress}${next}`, {
        confirmedScreens: [...confirmed.values()], revisionRowVersion: currentPage.revisionRowVersion,
        failedScreenId: scene.screenId, stage, resultUnknown, cause
      });
    }
  }

  for (const [index, scene] of input.scenes.entries()) {
    const unlinked = clone(scene);
    delete unlinked.navigation;
    for (const element of unlinked.elements) delete element.linkScreenId;
    await saveOne(unlinked, '0', 'create', index, input.scenes.length);
  }
  const linked = input.scenes.filter(scene => scene.elements.some(element => element.linkScreenId));
  for (const [index, scene] of linked.entries())
    await saveOne(scene, confirmed.get(scene.screenId).rowVersion, 'link', index, linked.length);

  return {page: currentPage, home: savedDetails.get(input.homeScreenId)};
}
