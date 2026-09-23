#pragma once

#include "powercommscada/app/TrustedRequestSource.h"
#include "powercommscada/identity/AuthenticationWorker.h"
#include "powercommscada/transport/HttpTypes.h"

#include <QFuture>
#include <QSet>

namespace powercommscada::app {

struct AuthenticationHttpPolicy
{
    QSet<QString> allowedOrigins;
    qsizetype maximumLoginBodyBytes = 16 * 1024;
};

/// 人机认证 HTTP 边界。只负责严格请求解析、同源/CSRF、Cookie 和公开错误映射；
/// 用户、授权、会话状态仍由身份工作线程中的应用服务判定。
class AuthenticationHttpApi final
{
public:
    AuthenticationHttpApi(identity::BoundedAuthenticationWorker &worker,
                          AuthenticationHttpPolicy policy,
                          TrustedRequestSource source = TrustedRequestSource{});

    QFuture<transport::HttpResponse> login(
        const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> currentSession(
        const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> logout(
        const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> changePassword(
        const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> lookupUser(
        const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> listUsers(
        const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> listProjects(
        const transport::HttpRequest &request);

    static QByteArray sessionCookieName();

private:
    bool originAllowed(const transport::HttpRequest &request) const;

    identity::BoundedAuthenticationWorker &m_worker;
    AuthenticationHttpPolicy m_policy;
    TrustedRequestSource m_source;
};

}  // namespace powercommscada::app
