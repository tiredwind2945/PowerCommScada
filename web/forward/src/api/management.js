import communicationInputs from "@powercomm/communication-inputs/v1";
import {sameOriginApiPath} from '../../../features/common/same-origin.mjs';

export class ManagementError extends Error {
  constructor(message, { code = "connection_failed", resource = null, traceId = null, status = 0 } = {}) {
    super(message);
    this.name = "ManagementError";
    Object.assign(this, { code, resource, traceId, status });
  }
}

export function classifyManagementReadErrors(failures) {
  let connectionError = null, queryError = null;
  for (const { resource, error } of failures) {
    const correctable = ["points", "logs"].includes(resource) && error.status === 400
      && ["INVALID_QUERY", "INVALID_PAGINATION"].includes(error.code);
    if (correctable) queryError ??= error;
    else connectionError ??= error;
  }
  return { connectionError, queryError };
}

export function createManagementClient(token, transport = globalThis.fetch, {onUnauthorized, onForbidden} = {}) {
  let lifecycle = new AbortController(), generation = 0;
  const dispose = () => {generation += 1; lifecycle.abort();};
  async function request(path, { method = "GET", body } = {}) {
    const started = generation, owner = lifecycle;
    const controller = new AbortController();
    const cancel = () => controller.abort();
    owner.signal.addEventListener('abort', cancel, {once: true});
    if (owner.signal.aborted) controller.abort();
    const timeout = setTimeout(() => controller.abort(), 10000);
    try {
      if (controller.signal.aborted) throw new DOMException('请求上下文已关闭', 'AbortError');
      const response = await transport(sameOriginApiPath(`/api/v1${path}`), {
        method,
        headers: {
          Accept: "application/json",
          Authorization: `Bearer ${token}`,
          ...(body === undefined ? {} : { "Content-Type": "application/json" }),
        },
        ...(body === undefined ? {} : { body: JSON.stringify(body) }),
        signal: controller.signal,
        cache: "no-store",
        credentials: "omit",
      });
      let payload;
      try {
        payload = await response.json();
      } catch {
        throw new ManagementError("服务未返回有效的管理接口响应。", { code: "invalid_response", status: response.status });
      }
      if (started !== generation || owner.signal.aborted) throw new DOMException('请求上下文已切换', 'AbortError');
      if (!response.ok) {
        if (response.status === 401) {dispose(); onUnauthorized?.();}
        if (response.status === 403) onForbidden?.();
        throw new ManagementError(payload.error?.message || `请求失败（HTTP ${response.status}）`, {
          ...payload.error, status: response.status,
        });
      }
      if (!payload || !Object.hasOwn(payload, "data")) {
        throw new ManagementError("管理接口响应缺少 data 字段。", { code: "invalid_response", status: response.status });
      }
      return payload.data;
    } catch (error) {
      if (error instanceof ManagementError) throw error;
      if (started !== generation || owner.signal.aborted) throw new DOMException('请求上下文已切换', 'AbortError');
      throw new ManagementError(error.name === "AbortError" ? "连接超时，请检查 Forwarder 服务。" : "无法连接 Forwarder，请检查服务和网络。");
    } finally {
      clearTimeout(timeout);
      owner.signal.removeEventListener('abort', cancel);
    }
  }
  const page = (path, offset, limit, filters = {}) => {
    const query = new URLSearchParams({ offset: String(offset), limit: String(limit) });
    for (const [key, value] of Object.entries(filters)) {
      if (value !== undefined && value !== null && value !== "") query.set(key, String(value));
    }
    return request(`${path}?${query}`);
  };
  return {
    beginScope: () => {dispose(); lifecycle = new AbortController();},
    dispose,
    system: async () => {
      const snapshot = await request("/system");
      if (snapshot.apiVersion !== "1") {
        throw new ManagementError("管理接口版本不兼容，请使用与 Forwarder 配套的 Web 管理端。", { code: "incompatible_api_version" });
      }
      return snapshot;
    },
    iec104Preview: async (body) => {
      if (!communicationInputs.port(body?.remotePort) || (!body?.acquisitionOnly && !body?.udpForward && !communicationInputs.port(body?.listenPort))
          || !communicationInputs.forwardCommonAddress(body?.remoteCommonAddress)
          || (!body?.acquisitionOnly && !body?.udpForward && !communicationInputs.forwardCommonAddress(body?.localCommonAddress))
          || (body?.udpForward && (!communicationInputs.port(body?.udpRemotePort) || !Number.isInteger(body?.stationId) || body.stationId < 0 || body.stationId > 65535))) {
        throw new ManagementError("请核对 IEC104 端口和公共地址。", { code: "invalid_iec104_parameters", resource: "config" });
      }
      return request("/config/iec104-preview", { method: "POST", body });
    },
    inspectIec61850Resource: (body) => request("/config/iec61850-resources/inspect", { method: "POST", body }),
    inspectPointImport: (body) => request("/config/point-imports/inspect", { method: "POST", body }),
    createPointImport: (body) => request("/config/point-imports", { method: "POST", body }),
    pointImportJob: (id) => request(`/config/point-imports/${encodeURIComponent(id)}`),
    pointImportRows: (id, offset = 0, limit = 25) => page(`/config/point-imports/${encodeURIComponent(id)}/rows`, offset, limit),
    pointImportErrors: (id, offset = 0, limit = 25) => page(`/config/point-imports/${encodeURIComponent(id)}/errors`, offset, limit),
    cancelPointImport: (id) => request(`/config/point-imports/${encodeURIComponent(id)}/cancel`, { method: "POST", body: {} }),
    commitPointImport: (id, expectedRevision) => request(`/config/point-imports/${encodeURIComponent(id)}/commit`, { method: "POST", body: { expectedRevision } }),
    importHistory: (offset = 0, limit = 25) => page("/config/import-history", offset, limit),
    diagnostics: () => request("/diagnostics"),
    metrics: () => request("/metrics"),
    configStatus: () => request("/config/status"),
    config: () => request("/config"),
    saveDraft: (expectedRevision, project) => request("/config/draft", { method: "PUT", body: { expectedRevision, project } }),
    validate: (revision) => request("/config/validate", { method: "POST", body: { revision } }),
    apply: (revision, expectedActiveRevision) => request("/config/apply", { method: "POST", body: { revision, expectedActiveRevision } }),
    rollback: (expectedActiveRevision) => request("/config/rollback", { method: "POST", body: { expectedActiveRevision } }),
    operation: (id) => request(`/operations/${encodeURIComponent(id)}`),
    channels: (offset = 0, limit = 100) => page("/channels", offset, limit),
    readBinding: (id, bindingId) => request(`/channels/${encodeURIComponent(id)}/commands`, { method: "POST", body: { command: "read", bindingId } }),
    command: (id, command) => request(`/channels/${encodeURIComponent(id)}/commands`, { method: "POST", body: { command } }),
    history: (offset = 0, limit = 50) => page("/config/history", offset, limit),
    configurationRevision: (revision) => request(`/config/history/${encodeURIComponent(revision)}`),
    restoreConfigurationDraft: (body) => request("/config/draft/restore", {method: "POST", body}),
    audit: (offset = 0, limit = 50) => page("/audit-events", offset, limit),
    logs: (offset = 0, limit = 50, filters = {}) => page("/logs", offset, limit, filters),
    points: (offset = 0, limit = 50, filters = {}) => page("/points", offset, limit, filters),
    eventQueueStatus: () => request("/event-queue/status"),
    forwardQueueStatus: () => request("/forward-queue"),
    forwardQueueScopes: (offset = 0, limit = 25) => page("/forward-queue/scopes", offset, limit),
    forwardQueueRecords: (scope, after = "0", limit = 25) => request(`/forward-queue/records?${new URLSearchParams({scope, after: String(after), limit: String(limit)})}`),
    forwardQueueDispositions: (offset = 0, limit = 25) => page("/forward-queue/dispositions", offset, limit),
    disposeForwardQueue: (body) => request("/forward-queue/dispositions", {method: "POST", body}),
    storage: () => request("/storage"),
    saveStoragePolicy: (body) => request("/storage/policy", { method: "PUT", body }),
    maintainStorage: (body) => request("/storage/maintenance", { method: "POST", body }),
    eventQueue: (after = "0", limit = 50) => request(`/event-queue?${new URLSearchParams({ after: String(after), limit: String(limit) })}`),
    eventsTicket: () => request("/events-ticket", { method: "POST", body: {} }),
  };
}

// Keep large project bodies out of polling, including when an editor holds unsaved work.
export function createConfigurationReader(client) {
  let cached = null;
  let pending = null;
  let generation = 0;
  const remember = (snapshot) => {
    if (Object.hasOwn(snapshot, "project")) {
      generation += 1;
      cached = { draftRevision: snapshot.draftRevision, project: snapshot.project };
    }
  };
  const fetchDraft = async () => {
    const request = ++generation;
    const snapshot = await client.config();
    if (request === generation) cached = { draftRevision: snapshot.draftRevision, project: snapshot.project };
    return snapshot;
  };
  return {
    remember,
    async readDraft({ active, status, editorRevision = null, modified = false, force = false }) {
      if (!force && (active !== "settings" || modified || editorRevision === status.draftRevision)) return null;
      if (!force && cached?.draftRevision === status.draftRevision) return { ...status, project: cached.project };
      // A confirmed reload starts a fresh request; an older background response
      // cannot replace its project cache when it eventually arrives.
      if (force) return fetchDraft();
      if (!pending) pending = fetchDraft().finally(() => { pending = null; });
      return pending;
    },
  };
}
