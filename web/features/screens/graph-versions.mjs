import {createScadaRequester} from '../../shared/http/scada-http.mjs';
import {randomUuid} from '../../shared/crypto/browser-crypto.mjs';
import {validId,validVersion,validateDirectory} from '../equipment/model.mjs';
import {clearPendingWrite,rememberPendingWrite,withPendingWriteLock} from '../project/pending-write.mjs';
import {semanticEqual} from './common-selection-value.mjs';
import {validateScene} from './model.mjs';

const path='/api/v1/screens/versions';
const positive=v=>validVersion(v) && v!=='0';
const size=v=>new TextEncoder().encode(JSON.stringify(v)).length;
const check=(ok,message='图模版本信息不完整或与当前工程不符。')=>{if (!ok) throw Error(message);};
const validMeta=v=>!!v && validId(v.revisionId) && positive(v.revisionNumber) && positive(v.revisionRowVersion) &&
  (v.basedOnRevisionId===null || validId(v.basedOnRevisionId) && v.basedOnRevisionId!==v.revisionId) &&
  ['draft','published'].includes(v.status) && typeof v.changeNote==='string' && v.changeNote.length<=500 &&
  typeof v.updatedAtUtc==='string' && /Z$/.test(v.updatedAtUtc) && Number.isFinite(Date.parse(v.updatedAtUtc));

function header(body,projectId) {
  check(body?.schemaVersion===1 && body.projectId===projectId && positive(body.projectRowVersion) &&
    (body.activeRevisionId===null || validId(body.activeRevisionId)));
}

export function checkGraphScope(a,b) {
  check(a.projectId===b.projectId && a.projectRowVersion===b.projectRowVersion && a.activeRevisionId===b.activeRevisionId,
    '工程或生效版本已变化，请刷新版本列表。');
}

function detail(body,projectId,id) {
  header(body,projectId);
  check(validMeta(body.version) && body.version.revisionId===id &&
    (body.version.status==='published' || body.version.basedOnRevisionId===body.activeRevisionId) &&
    (body.activeRevisionId!==id || body.version.status==='published'));
  const {directory,directoryRowVersion,screens}=body;
  check(directory===null ? directoryRowVersion==='0' : positive(directoryRowVersion) &&
    directory?.projectId===projectId && size(directory)<=2*1024*1024 && !validateDirectory(directory).length,
    '版本中的设备目录无效。');
  check(Array.isArray(screens) && screens.length<=100);
  const ids=new Set();
  let bytes=0;
  for (const row of screens) {
    check(validId(row?.screenId) && positive(row.rowVersion) && !ids.has(row.screenId) &&
      row.scene?.screenId===row.screenId && row.scene.projectId===projectId &&
      !validateScene(row.scene).length,'版本中有重复或无效的画面。');
    const length=size(row.scene);
    bytes+=length;
    check(length<=2*1024*1024 && bytes<=16*1024*1024,'图模版本超出画面容量限制。');
    ids.add(row.screenId);
  }
  return body;
}

export function graphVersionClient({projectId,csrfToken},fetcher) {
  const request=createScadaRequester(fetcher,{timeoutMs:60000});
  const read=(params,signal)=>request(path+'?'+new URLSearchParams({projectId,...params}),{signal});
  return {
    async list(signal,cursor=null) {
      check(validId(projectId) && (cursor===null || positive(cursor)));
      const page=await read(cursor ? {beforeRevisionNumber:cursor} : {},signal);
      header(page,projectId);
      const {versions,nextBeforeRevisionNumber:next}=page;
      check(Array.isArray(versions) && versions.length<=50);
      const ids=new Set();
      let previous=cursor;
      for (const v of versions) {
        check(validMeta(v) && (!previous || BigInt(v.revisionNumber)<BigInt(previous)) && !ids.has(v.revisionId) &&
          (v.status==='published' || v.revisionId!==page.activeRevisionId && v.basedOnRevisionId===page.activeRevisionId));
        previous=v.revisionNumber;
        ids.add(v.revisionId);
      }
      check(next===null || versions.length && next===previous);
      return page;
    },
    async get(revisionId,signal,checkPublication=false) {
      check(validId(projectId) && validId(revisionId));
      const params=checkPublication?{revisionId,checkPublication:true}:{revisionId};
      const doc=detail(await read(params,signal),projectId,revisionId);
      if (checkPublication) {
        const result=doc.publicationCheck;
        check(doc.version.status==='draft' && typeof result?.ready==='boolean' &&
          typeof result.message==='string' && result.message.length<=500 &&
          (result.ready ? !result.message : !!result.message.trim()),'未取得完整的服务端发布校验结果。');
      }
      return doc;
    },
    async restore(input,signal) {
      check(input.projectId===projectId && validId(projectId));
      const result=await request(path,{method:'POST',headers:{'Content-Type':'application/json','X-CSRF-Token':csrfToken},
        body:JSON.stringify(input),signal});
      check(result?.schemaVersion===1 && result.projectId===projectId && validMeta(result.version) &&
        result.version.status==='draft' && result.version.revisionId===input.revisionId &&
        result.version.basedOnRevisionId===input.expectedActiveRevisionId && result.version.revisionRowVersion==='1',
        '回滚草稿回执待核验，请按原草稿号查询。');
      return result.version;
    }
  };
}

export function sameGraphContent(left,right) {
  if (left.projectId!==right.projectId || !semanticEqual(left.directory,right.directory) ||
      left.screens.length!==right.screens.length) return false;
  const byId=new Map(right.screens.map(r=>[r.screenId,r.scene]));
  return left.screens.every(r=>semanticEqual(r.scene,byId.get(r.screenId)));
}

export function assertGraphUnchanged(review,latest) {
  checkGraphScope(review,latest);
  const versions=new Map(review.screens.map(r=>[r.screenId,r.rowVersion]));
  check(semanticEqual(review.version,latest.version) && review.directoryRowVersion===latest.directoryRowVersion &&
    latest.screens.every(r=>versions.get(r.screenId)===r.rowVersion) && sameGraphContent(review,latest),
    '图模版本已变化，请重新读取并校验。');
}

const key=c=>'powercomm.graphRestore.v1:'+JSON.stringify([c.actorUserId,c.projectId]);
export function pendingGraphRestore(context,storage=globalThis.localStorage) {
  if (!context?.actorUserId || !context.projectId || !storage) return null;
  try {
    const raw=storage.getItem(key(context));
    if (!raw) return null;
    const r=JSON.parse(raw);
    check(r.schemaVersion===1 && r.projectId===context.projectId && validId(r.revisionId) &&
      validId(r.sourceRevisionId) && validId(r.expectedActiveRevisionId) && positive(r.expectedSourceRowVersion) &&
      positive(r.expectedProjectRowVersion));
    return r;
  } catch {return {invalid:true};}
}

// Creation has a unique draft ID. Never repeat a write to learn whether it
// succeeded, or infer success from the active pointer or a similarly named draft.
async function verify(client,intent,signal,scope,storage) {
  const [draft,source]=await Promise.all([client.get(intent.revisionId,signal),client.get(intent.sourceRevisionId,signal)]);
  signal.throwIfAborted();
  checkGraphScope(draft,source);
  check(draft.version.status==='draft' && draft.version.revisionId===intent.revisionId &&
    draft.version.revisionRowVersion==='1' &&
    draft.version.basedOnRevisionId===intent.expectedActiveRevisionId &&
    source.version.status==='published' && source.version.revisionId===intent.sourceRevisionId &&
    source.version.revisionRowVersion===intent.expectedSourceRowVersion && sameGraphContent(source,draft),
    '新草稿与历史图模不一致，请核查原草稿号。');
  clearPendingWrite(scope,intent,storage,null);
  return draft;
}

export async function restoreGraphDraft({client,context,source,changeNote,signal,storage=globalThis.localStorage,locks}) {
  check(validId(context.actorUserId) && context.projectId===source.projectId &&
    source.version.status==='published' && validId(source.activeRevisionId) &&
    changeNote.trim() && changeNote.trim().length<=500,'请选择已发布版本并填写回滚说明。');
  const scope=key(context);
  return withPendingWriteLock(scope,async()=>{
    const latest=await client.get(source.version.revisionId,signal);
    assertGraphUnchanged(source,latest);
    signal.throwIfAborted();
    const intent={schemaVersion:1,projectId:source.projectId,revisionId:'graph-'+randomUuid(),
      sourceRevisionId:source.version.revisionId,expectedActiveRevisionId:source.activeRevisionId,
      expectedSourceRowVersion:source.version.revisionRowVersion,expectedProjectRowVersion:source.projectRowVersion};
    rememberPendingWrite(scope,intent,storage);
    try {await client.restore({...intent,changeNote:changeNote.trim()},signal);}
    catch (error) {
      if ([400,401,403,404,409,413,422].includes(error.status)) clearPendingWrite(scope,intent,storage,null);
      throw error;
    }
    return verify(client,intent,signal,scope,storage);
  },locks);
}

export function reconcileGraphDraft({client,context,signal,storage=globalThis.localStorage,locks}) {
  const scope=key(context);
  return withPendingWriteLock(scope,()=>{
    const intent=pendingGraphRestore(context,storage);
    check(intent && !intent.invalid,'无可核验的回滚草稿号，请检查保存记录。');
    return verify(client,intent,signal,scope,storage);
  },locks);
}
