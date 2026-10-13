#pragma once

#include "powercommscada/app/AppConfig.h"
#include "powercommscada/app/SecretProvider.h"
#include "powercommscada/identity/AuthenticationWorker.h"

#include <memory>

namespace powercommscada::app {

/// 创建尚未启动的 MySQL 认证工作线程。具体 Repository、密码执行器和认证服务
/// 均由工作线程内的工厂创建并由返回的后端对象持有。
std::unique_ptr<identity::BoundedAuthenticationWorker>
createMySqlAuthenticationWorker(
    const AppConfig::IdentitySettings &settings,
    std::shared_ptr<const ISecretProvider> secrets,
    QString *error = nullptr);

/// 显式本机维护入口。实例身份服务必须停止；口令只通过部署 SecretRef 读取。
bool recoverMySqlAdministrator(const AppConfig::IdentitySettings &settings,
    const ISecretProvider &secrets, QStringView passwordSecretRef,
    quint64 expectedRowVersion, QString *error = nullptr);
bool inspectMySqlAdministrator(const AppConfig::IdentitySettings &settings,
    const ISecretProvider &secrets, identity::UserAccount *account, QString *error = nullptr);

}  // namespace powercommscada::app
