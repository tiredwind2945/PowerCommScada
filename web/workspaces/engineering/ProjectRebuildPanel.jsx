import React, {useEffect, useState} from 'react';
import {randomUuid} from '../../shared/crypto/browser-crypto.mjs';
import {createScadaRequester, pointIdPattern} from '../../shared/http/scada-http.mjs';
import {Dialog} from '../../shared/ui/engineering-ui.jsx';
import {clearPendingWrite, readPendingWrite, rememberPendingWrite, unknownWriteStatus, withPendingWriteLock} from '../../features/project/pending-write.mjs';
import './forward-backup.css';

const path = '/api/v1/engineering/project-rebuild';
const confirmationText = '重建工程';
const running = status => ['accepted', 'rebuilding'].includes(status);
const validOperationId = value => typeof value === 'string' && pointIdPattern.test(value);
const failureMessages = {
  REBUILD_AUTHORIZATION_CHANGED: '重建权限或登录会话已变化，请重新登录后核对。',
  REBUILD_EXTERNAL_NODE: '工程有实例外采集节点，请先处理这些节点的运行配置。',
  REBUILD_OPERATION_UNRESOLVED: '仍有发布或控制结果待处理，请先核对原操作。',
  REBUILD_PROJECT_CHANGED: '工程版本已变化，请重新读取工程配置。',
  REBUILD_STOP_FAILED: '未能确认采集和平台进程已停运。',
};

export function ProjectRebuildPanel({project, actorId, csrfToken, disabled, onPendingChange}) {
  const {projectId, activeRevisionId, rowVersion} = project;
  const key = `project-rebuild:${actorId}:${projectId}`;
  const [available, setAvailable] = useState(false);
  const [watchId, setWatchId] = useState('');
  const [submitting, setSubmitting] = useState(false);
  const [polling, setPolling] = useState(false);
  const [dialog, setDialog] = useState(false);
  const [confirmation, setConfirmation] = useState('');
  const [error, setError] = useState('');
  const [attempt, setAttempt] = useState(0);
  const locked = submitting || !!watchId;

  useEffect(() => {
    onPendingChange?.(locked);
    return () => onPendingChange?.(false);
  }, [locked, onPendingChange]);

  useEffect(() => {
    if (submitting) return;
    const controller = new AbortController();
    const request = createScadaRequester(undefined, {timeoutMs: 5000});
    const deadline = Date.now() + 180000;
    let timer;
    let record;
    try {
      record = readPendingWrite(key);
      if (record && !validOperationId(record.operationId)) throw Error('原重建操作编号无效，请联系管理员核对。');
    } catch (error) {
      setAvailable(true);
      setError(error.message);
      return;
    }
    const operationId = watchId || record?.operationId || '';
    if (operationId && !watchId) {
      setWatchId(operationId);
      return;
    }
    const query = new URLSearchParams({projectId});
    if (operationId) query.set('operationId', operationId);
    setPolling(!!operationId);
    function retry() {
      if (Date.now() < deadline) timer = setTimeout(check, 1200);
      else {
        setPolling(false);
        setError('重建结果尚待确认，请查询原操作。');
      }
    }
    async function check() {
      try {
        const result = await request(`${path}?${query}`, {signal: controller.signal});
        if (controller.signal.aborted) return;
        if (result.schemaVersion !== '1' || result.projectId !== projectId
            || !['idle','accepted','rebuilding','completed','failed'].includes(result.status)
            || (operationId && result.operationId !== operationId)
            || (result.status !== 'idle' && !validOperationId(result.operationId))) {
          throw Error('重建回执无法核验。');
        }
        setAvailable(true);
        if (running(result.status)) {
          setError('');
          if (operationId) retry();
          else setWatchId(result.operationId);
          return;
        }
        if (!operationId) return;
        if (record?.operationId === operationId) clearPendingWrite(key, record);
        if (result.status === 'completed') {
          window.location.replace('/engineering');
          return;
        }
        setWatchId('');
        setDialog(false);
        setPolling(false);
        setError(failureMessages[result.code] || '工程重建未完成，请重新读取工程状态。');
      } catch (error) {
        if (controller.signal.aborted) return;
        if (!operationId) return;
        if (error.code === 'REBUILD_OPERATION_NOT_FOUND') {
          if (record?.operationId === operationId) clearPendingWrite(key, record);
          setWatchId('');
          setPolling(false);
          setDialog(false);
          setError('未找到原重建操作，请重新读取工程后核对。');
        } else if (error.status === 401 || error.status === 403) {
          setPolling(false);
          setError('请重新登录并查询原重建操作。');
        } else retry();
      }
    }
    void check();
    return () => {controller.abort();clearTimeout(timer);};
  }, [projectId, key, watchId, submitting, attempt]);

  async function submit() {
    if (submitting || watchId || disabled || confirmation !== confirmationText) return;
    setSubmitting(true);
    setError('');
    try {
      await withPendingWriteLock(`project-rebuild:${projectId}`, async () => {
        const record = {operationId: `rebuild-${randomUuid()}`};
        rememberPendingWrite(key, record);
        try {
          await createScadaRequester()(path, {
            method: 'POST',
            headers: {'Content-Type': 'application/json', 'X-CSRF-Token': csrfToken},
            body: JSON.stringify({schemaVersion: '1', projectId, operationId: record.operationId,
              expectedProjectRowVersion: rowVersion, expectedActiveRevisionId: activeRevisionId || null,
              confirmation: confirmationText}),
          });
        } catch (error) {
          if (!unknownWriteStatus(error) && !error.invalidEvidence) {
            clearPendingWrite(key, record);
            throw error;
          }
        }
        setWatchId(record.operationId);
      });
    } catch (error) {
      setError(error.message || '工程重建请求未完成。');
    } finally {
      setSubmitting(false);
    }
  }

  if (!available && !watchId) return null;
  const close = () => {if (!locked) {setDialog(false);setConfirmation('');}};
  const feedback = error
    ? <p className="ps-backup-notice is-error" role="alert">{error}</p>
    : locked && <p className="ps-backup-notice" role="status">正在处理工程重建，服务会短暂中断。</p>;
  return <section className="ps-advanced-action">
    <div>
      <p>停运本机采集，删除工程配置和草稿，重新进入建站向导。</p>
      {!dialog && feedback}
    </div>
    {watchId && !polling && !submitting
      ? <button className="eg-button" type="button" onClick={() => setAttempt(value => value + 1)}>查询原操作</button>
      : <button className="eg-button ps-danger-button" type="button" disabled={disabled || locked}
          onClick={() => {setError('');setDialog(true);}}>重建工程</button>}
    {dialog && <Dialog title="重建工程" onClose={close} busy={locked} footer={<>
      <button className="eg-button" type="button" disabled={locked} onClick={close}>取消</button>
      {watchId ? <button className="eg-button" type="button" disabled={polling}
          onClick={() => setAttempt(value => value + 1)}>查询原操作</button>
        : <button className="eg-button ps-danger-button" type="button" disabled={disabled || submitting || confirmation !== confirmationText}
            onClick={() => void submit()}>确认重建</button>}
    </>}>
      <div className="ps-backup-dialog">
        <p>将停止本机采集、转发和监控，删除已发布配置和所有草稿。账号、历史记录和审计继续保留。需要保留工程配置时，请先导出 ZIP。</p>
        {!locked && <label className="ps-clear-confirmation">输入“重建工程”以确认
          <input value={confirmation} autoComplete="off" onChange={event => setConfirmation(event.target.value)} />
        </label>}
        {feedback}
      </div>
    </Dialog>}
  </section>;
}
