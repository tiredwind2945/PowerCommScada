import {sameOriginApiPath} from '../features/common/same-origin.mjs';
import {instanceMessages} from './instance-entry.mjs';

function businessSwitchFailure(setting) {
  const reason=instanceMessages[setting.operationCode];
  return new HostError(reason ? `${reason} 已恢复原业务，可重新登录或重选。`
    : '所选业务启动失败，已恢复原业务，请核验当前业务后重新登录。', {code:'business_switch_failed'});
}

export class HostError extends Error {
  constructor(message, {status = 0, code = 'host_error'} = {}) {
    super(message); this.name = 'HostError'; this.status = status; this.code = code;
  }
}

export function createRequestScope() {
  let generation = 0, controller = new AbortController();
  return {
    get generation() { return generation; },
    get signal() { return controller.signal; },
    advance() { controller.abort(); controller = new AbortController(); return ++generation; },
    current(value) { return value === generation && !controller.signal.aborted; },
    close() { controller.abort(); generation += 1; },
  };
}

const authKinds = {forwardLocal: 'bearerToken', scada: 'sessionCookie'};
export function validateHost(payload, registry) {
  if (!payload || payload.schemaVersion !== '1' || payload.webContractVersion !== '1'
      || registry.webContractVersion !== '1' || payload.hostKind !== registry.hostKind
      || payload.authKind !== registry.authKind || authKinds[payload.hostKind] !== registry.authKind) {
    throw new HostError('Web 与当前服务的宿主或契约版本不匹配，请安装配套的 Web 资源。', {code: 'incompatible_web_host'});
  }
  return payload;
}

export function validateBusinessSetting(payload) {
  if (!payload || payload.schemaVersion !== '1' || typeof payload.writable !== 'boolean'
      || (payload.state === 'fixed' && payload.writable !== false)
      || !['fixed', 'unconfigured'].includes(payload.state)
      || (payload.state === 'fixed' && !['forward', 'auxiliary', 'central'].includes(payload.business))
      || (payload.state === 'unconfigured' && payload.business !== null)
      || (payload.reselectable !== undefined && typeof payload.reselectable !== 'boolean')
      || (payload.instanceManaged !== undefined && typeof payload.instanceManaged !== 'boolean')
      || (payload.instanceManaged === true && (typeof payload.version !== 'string' || !/^[1-9][0-9]{0,18}$/.test(payload.version) || BigInt(payload.version) > 9223372036854775807n
        || !['pending','completed','failed'].includes(payload.operationStatus)))
      || (payload.reselectable === true && (typeof payload.version !== 'string' || !/^(0|[1-9][0-9]{0,19})$/.test(payload.version) || BigInt(payload.version) > 18446744073709551615n))
      || (payload.runtimeReady !== undefined && typeof payload.runtimeReady !== 'boolean')
      || (payload.state === 'unconfigured' && payload.runtimeReady === true))
    throw new HostError('服务返回的业务设置无法核验。', {code: 'invalid_business_setting'});
  return payload;
}

export function validateContext(payload, registry) {
  if (payload?.systemInfoReadable !== undefined && typeof payload.systemInfoReadable !== 'boolean') throw new HostError('系统信息权限上下文无效。', {code:'invalid_web_context'});
  const authority = registry.hostKind === 'forwardLocal' ? 'localForward' : 'scadaProject';
  if (!payload || payload.schemaVersion !== '1' || payload.hostKind !== registry.hostKind
      || payload.configAuthority !== authority || !Array.isArray(payload.workspaces)
      || !Array.isArray(payload.modules) || !payload.modules.every(value => typeof value === 'string')) {
    throw new HostError('服务未返回有效的工作区上下文。', {code: 'invalid_web_context'});
  }
  const ids = new Set(), paths = new Set();
  for (const item of payload.workspaces) {
    if (!item || typeof item.id !== 'string' || !item.id || typeof item.name !== 'string'
        || !registry.workspacePaths.includes(item.entryPath) || ids.has(item.id) || paths.has(item.entryPath)) {
      throw new HostError('服务返回的工作区目录不受当前 Web 支持。', {code: 'invalid_web_context'});
    }
    ids.add(item.id); paths.add(item.entryPath);
    if (registry.hostKind === 'scada' && item.entryPath !== `/${item.id}`) {
      throw new HostError('工作区标识与入口不一致。', {code: 'invalid_web_context'});
    }
  }
  if (registry.hostKind === 'forwardLocal' && (payload.workspaces.length !== 1
      || payload.workspaces[0].id !== 'forward' || payload.workspaces[0].entryPath !== '/')) {
    throw new HostError('独立转发宿主必须提供唯一的本地工作区。', {code: 'invalid_web_context'});
  }
  if (payload.patrolUdpSimulation !== undefined) {
    const sim = payload.patrolUdpSimulation, id = value => typeof value === 'string' && /^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$/.test(value);
    if (registry.hostKind !== 'scada' || !sim || typeof sim !== 'object' || Array.isArray(sim)
        || Object.keys(sim).some(key => !['nodeId','projectId','remoteAddress','remotePort','simulatedInputDeclared'].includes(key))
        || (sim.simulatedInputDeclared !== undefined && typeof sim.simulatedInputDeclared !== 'boolean')
        || !id(sim.projectId) || !id(sim.nodeId) || sim.remoteAddress !== '127.0.0.1' || !Number.isInteger(sim.remotePort) || sim.remotePort<1 || sim.remotePort>65535)
      throw new HostError('服务返回的巡视模拟设置无法核验。', {code: 'invalid_web_context'});
  }
  return {...payload, modules: payload.modules.filter(id => registry.modules.includes(id))};
}

export function validateSession(payload) {
  if (!payload || payload.schemaVersion !== '1' || typeof payload.user?.userId !== 'string'
      || typeof payload.user?.username !== 'string' || typeof payload.authzVersion !== 'string'
      || typeof payload.csrfToken !== 'string' || !payload.csrfToken) {
    throw new HostError('身份服务返回了无效的会话。', {code: 'invalid_session'});
  }
  return payload;
}

export function minimumPasswordCharacters(session) {
  const value = session?.minimumPasswordCharacters;
  return Number.isInteger(value) && value >= 15 && value <= 128 ? value : 15;
}

export function createHostClient(registry, {transport = globalThis.fetch, scope = createRequestScope(), runtimeRetryMs = 250} = {}) {
  async function request(path, {method = 'GET', body, session, anonymous = false} = {}) {
    const generation = scope.generation;
    const owner = scope.signal, controller = new AbortController();
    const cancel = () => controller.abort();
    owner.addEventListener('abort', cancel, {once: true});
    if (owner.aborted) controller.abort();
    const timeout = setTimeout(cancel, 10000);
    try {
    const response = await transport(sameOriginApiPath(path), {
      method, credentials: registry.authKind === 'sessionCookie' ? 'same-origin' : 'omit', cache: 'no-store', signal: controller.signal,
      headers: {Accept: 'application/json', ...(body === undefined ? {} : {'Content-Type': 'application/json'}),
        ...(!anonymous && registry.authKind === 'bearerToken' && session?.token ? {Authorization: `Bearer ${session.token}`} : {}),
        ...(method !== 'GET' && session?.csrfToken ? {'X-CSRF-Token': session.csrfToken} : {})},
      ...(body === undefined ? {} : {body: JSON.stringify(body)}),
    });
    let payload;
    try { payload = await response.json(); } catch { throw new HostError('服务未返回有效的 JSON。', {status: response.status, code: 'invalid_response'}); }
    // Some transports can finish after abort. Such replies never restore an old session.
    if (!scope.current(generation)) throw new DOMException('请求上下文已经切换', 'AbortError');
    if (!response.ok) throw new HostError(payload?.message || payload?.error?.message || `请求失败（HTTP ${response.status}）`, {status: response.status, code: payload?.code || payload?.error?.code});
    return payload;
    } finally {clearTimeout(timeout); owner.removeEventListener('abort', cancel);}
  }
  async function waitForBusinessRuntime(setting) {
    if (setting.state !== 'fixed' || setting.runtimeReady !== false) return setting;
    const generation = scope.generation, deadline = Date.now() + (setting.instanceManaged ? 210000 : 30000);
    while (Date.now() < deadline) {
      await new Promise((resolve, reject) => {
        const signal = scope.signal;
        const cancel = () => {clearTimeout(timer); signal.removeEventListener('abort', cancel); reject(new DOMException('请求上下文已经切换', 'AbortError'));};
        const timer = setTimeout(() => {signal.removeEventListener('abort', cancel); resolve();}, runtimeRetryMs);
        signal.addEventListener('abort', cancel, {once:true});
        if (signal.aborted) cancel();
      });
      if (!scope.current(generation)) throw new DOMException('请求上下文已经切换', 'AbortError');
      try {
        const current = validateBusinessSetting(await request('/api/v1/web/business', {anonymous:true}));
        if (current.instanceManaged && current.operationStatus === 'failed' && current.operationId === setting.operationId)
          throw businessSwitchFailure(current);
        if (current.state !== 'fixed' || current.business !== setting.business || (setting.version !== undefined && current.version !== setting.version))
          throw new HostError('已提交业务与服务运行配置不一致，请重新登录核验。', {code:'business_runtime_mismatch'});
        if (current.runtimeReady !== false) return current;
      } catch (error) {
        if (error.name === 'AbortError' || error.status && error.status < 500 || ['business_runtime_mismatch','business_switch_failed'].includes(error.code)) throw error;
      }
    }
    throw new HostError('业务已保存，后台服务暂未就绪，请重新登录核验；不会重复提交。', {code:'business_runtime_unavailable'});
  }
  return {
    discover: async () => validateHost(await request('/api/v1/web/host', {anonymous: true}), registry),
    businessSetting: async () => {
      if (registry.hostKind === 'forwardLocal') return {schemaVersion:'1',state:'fixed',business:'forward',writable:false};
      try {return await waitForBusinessRuntime(validateBusinessSetting(await request('/api/v1/web/business', {anonymous:true})));}
      catch (error) {if (error.status === 404) return registry.hostKind === 'forwardLocal' ? {schemaVersion:'1',state:'fixed',business:'forward',writable:false} : {schemaVersion:'1',state:'unconfigured',business:null,writable:false}; throw error;}
    },
    initializeBusiness: async (session, business, operationId) => {
      const generation=scope.generation;
      let setting;
      try {
        setting = validateBusinessSetting(await request('/api/v1/web/business', {method:'POST', session,
          body:{schemaVersion:'1',business,expectedVersion:'0',operationId}}));
      } catch (error) {
        if (!scope.current(generation)) throw error;
        // Never repeat an uncertain mutation. Resolve only the original operation.
        if (error.status === 409) setting = validateBusinessSetting(await request('/api/v1/web/business', {anonymous:true}));
        else if (!error.status || error.status >= 500) {
          try {setting = validateBusinessSetting(await request(`/api/v1/web/business/operation?${new URLSearchParams({operationId})}`, {session}));}
          catch {throw new HostError('业务选择结果暂时无法核验，请重新登录读取服务设置；不会重复提交。', {code:'business_selection_unknown'});}
        } else throw error;
      }
      return waitForBusinessRuntime(setting);
    },
    reselectBusiness: async (session, business, expectedVersion, operationId) => {
      if (typeof expectedVersion !== 'string' || !/^[1-9][0-9]{0,19}$/.test(expectedVersion) || BigInt(expectedVersion) >= 18446744073709551615n)
        throw new HostError('业务版本无法核验，请刷新登录页。', {code:'invalid_business_setting'});
      const generation=scope.generation;
      let setting;
      try {
        setting=validateBusinessSetting(await request('/api/v1/web/business/reselect', {method:'POST',session,
          body:{schemaVersion:'1',business,expectedVersion,operationId}}));
      } catch (error) {
        if (!scope.current(generation)) throw error;
        if (error.status && error.status < 500) throw error;
        try {setting=validateBusinessSetting(await request(`/api/v1/web/business/operation?${new URLSearchParams({operationId})}`, {session}));}
        catch {
          // A successful process switch invalidates the old runtime's session.
          // Public state may confirm only this exact durable operation receipt.
          try {setting=validateBusinessSetting(await request('/api/v1/web/business', {anonymous:true}));
            if (!setting.instanceManaged) throw Error();}
          catch {throw new HostError('业务选择结果暂时无法核验，请重新登录读取服务设置；不会重复提交。', {code:'business_selection_unknown'});}
        }
      }
      const version=String(BigInt(expectedVersion)+1n);
      if (setting.instanceManaged && setting.operationId === operationId && setting.operationStatus === 'failed')
        throw businessSwitchFailure(setting);
      if (setting.operationId !== operationId || setting.operationBusiness !== business || setting.operationVersion !== version
          || setting.state !== 'fixed' || setting.business !== business || setting.version !== version)
        throw new HostError('业务设置已变化，请重新核验后选择；不会重复提交。', {code:'business_runtime_mismatch'});
      return waitForBusinessRuntime(setting);
    },
    context: async (session, projectId) => validateContext(await request('/api/v1/web/context' + (projectId ? `?${new URLSearchParams({projectId})}` : ''), {session}), registry),
    restore: async () => validateSession(await request('/api/v1/auth/me')),
    login: async (username, password) => validateSession(await request('/api/v1/auth/login', {method: 'POST', anonymous: true, body: {schemaVersion: '1', username, password}})),
    logout: session => request('/api/v1/auth/logout', {method: 'POST', session}),
    password: (session, currentPassword, newPassword) => request('/api/v1/auth/password', {method: 'POST', session, body: {schemaVersion: '1', currentPassword, newPassword}}),
  };
}

export function contextSignature(context) {
  return JSON.stringify([context?.authzVersion, context?.configAuthority, context?.workspaces, context?.modules, context?.patrolUdpSimulation, context?.systemInfoReadable]);
}

export function createContextRevalidator({client, scope, getSession, getContext, onChange, onUnauthorized, onError}) {
  let closed = false, pending = null;
  return {
    refresh() {
      if (closed || !getSession()) return Promise.resolve();
      if (pending) return pending;
      const session = getSession(), generation = scope.generation;
      const current = () => !closed && scope.current(generation) && getSession() === session;
      pending = (async () => {
        try {
          const context = await client.context(session);
          if (!current()) return false;
          if (contextSignature(context) !== contextSignature(getContext())) {await onChange(context, current); return false;}
          return true;
        } catch (error) {
          if (!current()) return;
          if (error.status === 401) onUnauthorized();
          else if (error.name !== 'AbortError') onError?.(error);
        } finally {pending = null;}
      })();
      return pending;
    },
    close() {closed = true;},
  };
}
