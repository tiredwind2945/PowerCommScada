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
  SCADA_PLATFORM_STOPPED: '中心服务已停止，请检查运行日志并重启服务。',
  MYSQL_PLATFORM_START_FAILED: '平台启动失败，请检查本机数据库、账号、迁移及认证日志后重试。',
  FORWARD_EXECUTABLE_UNAVAILABLE: '缺少采集转发执行程序，请补齐安装后重试。',
  FORWARD_RUNTIME_STOPPED: '采集转发执行程序已停止，请检查运行日志后重试。',
  FORWARD_PLATFORM_STOPPED: '采集转发管理服务已停止，请检查运行日志后重试。',
};

// Startup status is read-only. Business/storage are installed before serving login.
export async function readInstanceState(request = fetch) {
  const response = await request('/api/v1/instance', {cache:'no-store', credentials:'same-origin'});
  if (!response.ok) throw Error('实例运行状态暂时无法核验。');
  const value = await response.json();
  if (value.schemaVersion !== '1' || value.version !== '1' || !businessNames[value.business]
      || !['selected','preparing','starting','running','failed'].includes(value.phase))
    throw Error('实例安装状态无法核验，请重新执行安装器。');
  return value;
}
