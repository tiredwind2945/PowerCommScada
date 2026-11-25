import {businessNames} from './business-context.mjs';

export const instanceMessages = {
  MYSQL_CONFIGURATION_REQUIRED: '请先准备本机 MySQL 及平台配置，再重试启动。',
  LOCAL_MYSQL_CONFIGURATION_REQUIRED: '辅控和集控需要有效的本机 MySQL 配置。',
  MYSQL_DRIVER_UNAVAILABLE: '平台缺少 MySQL 驱动，请补齐所选业务的运行依赖后重试。',
  LOCAL_MYSQL_UNAVAILABLE: '本机 MySQL 未运行或无法连接，请启动数据库后重试。',
  MYSQL_CONFIGURATION_INVALID: '平台配置无法核验，请修正后重试。',
  MYSQL_CREDENTIALS_UNAVAILABLE: '平台凭据文件无法核验，请检查本机凭据配置后重试。',
  MYSQL_CREDENTIALS_REQUIRED: '所选业务尚未配置数据库账号凭据，请先完成本机数据库初始化。',
  IDENTITY_CREDENTIALS_REQUIRED: '所选业务的认证密钥尚未配置，请先完成本机平台初始化。',
  MYSQL_SERVER_PROGRAM_REQUIRED: '本机尚未安装 MySQL 服务程序，请通过安装器补齐运行环境后重试。',
  MANAGED_MYSQL_PREPARATION_FAILED: '业务数据库准备未完成，请检查本机安装日志后重试。',
  MANAGED_MYSQL_START_FAILED: '业务数据库未能启动，请检查本机运行日志后重试。',
  MYSQL_PLATFORM_START_FAILED: '平台启动失败，请检查本机数据库、账号、迁移及认证日志后重试。',
  FORWARD_EXECUTABLE_UNAVAILABLE: '缺少采集转发执行程序，请补齐安装后重试。',
  FORWARD_RUNTIME_STOPPED: '采集转发执行程序已停止，请检查运行日志后重试。',
  FORWARD_PLATFORM_STOPPED: '采集转发管理服务已停止，请检查运行日志后重试。',
};

// Opening the existing login page only reads SQLite state. The submitted
// business becomes durable before any platform startup or authentication.
export function createInstanceEntry({request, token, authenticate, operationId,
  onState = () => {}, active = () => true, pause = () => new Promise(resolve => setTimeout(resolve, 800))}) {
  let originalOperation;
  const read = async () => {
    const response = await request('/api/v1/instance', {cache:'no-store', credentials:'same-origin'});
    if (!response.ok) throw Error('实例设置暂时无法核验，请刷新后读取原状态。');
    const value = await response.json();
    if (value.schemaVersion !== '1' || (typeof value.version !== 'string' || !/^(0|[1-9][0-9]{0,18})$/.test(value.version) || BigInt(value.version) > 9223372036854775807n)
      || (value.version === '0' && (value.business !== null || value.phase !== 'unconfigured'))
      || (value.version !== '0' && !businessNames[value.business])) throw Error('实例设置无法核验。');
    if (active()) onState(value);
    return value;
  };
  const mutate = async (path, body) => {
    const response = await request(path, {method:'POST', credentials:'same-origin',
      headers:{'Content-Type':'application/json', 'X-Instance-Token':token || ''}, body:JSON.stringify(body)});
    if (!response.ok) throw Error('设置提交未完成，请查询原状态后重试。');
    return response.json();
  };
  const ready = async business => {
    try {
      const response = await request('/api/v1/web/business', {cache:'no-store', credentials:'same-origin'});
      if (!response.ok) return false;
      const value = await response.json();
      return value.state === 'fixed' && value.business === business && value.runtimeReady !== false;
    } catch { return false; }
  };
  const wait = async business => {
    for (let attempt = 0; active() && attempt < 250; attempt++) {
      if (await ready(business)) return;
      let value;
      try { value = await read(); } catch {}
      if (value) {
        if (value.business !== business) throw Error('业务选择已变化，请刷新核验。');
        if (value.phase === 'failed') throw Error(instanceMessages[value.code] || '启动失败，请检查实例运行日志后重试。');
      }
      await pause();
    }
    throw Error('启动状态暂时无法核验，请刷新查询原状态。');
  };
  return {read, wait, async login({username, secret, business}) {
    if (!businessNames[business]) throw Error('请选择要使用的业务。');
    // After switching listeners, a wrong-password retry uses the business
    // runtime directly; the setup API is no longer present.
    if (!await ready(business)) {
      let state = await read();
      if (state.version === '0') {
        originalOperation ||= operationId();
        try {
          const value = await mutate('/api/v1/instance/business', {schemaVersion:'1',business,expectedVersion:'0',operationId:originalOperation});
          if (value.version !== '1' || value.business !== business || value.operationId !== originalOperation)
            throw Error('业务选择结果无法核验。');
          state = value;
        } catch (error) {
          // Resolve an uncertain write from its durable original receipt.
          const value = await read();
          if (value.version !== '1' || value.business !== business || value.operationId !== originalOperation) throw error;
          state = value;
        }
      }
      if (state.business !== business) throw Error('业务选择已变化，请刷新核验。');
      if (active()) onState(state);
      if (state.phase === 'failed') await mutate('/api/v1/instance/start', {schemaVersion:'1'});
      await wait(business);
    }
    if (!active()) throw new DOMException('页面已离开', 'AbortError');
    // Credentials stay in this submit invocation, never in SQLite/browser
    // storage or in the business-selection request.
    return authenticate(username, secret);
  }};
}
