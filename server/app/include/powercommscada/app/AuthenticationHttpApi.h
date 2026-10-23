#pragma once

#include "powercommscada/app/SessionHttpSecurity.h"
#include "powercommscada/app/TrustedRequestSource.h"
#include "powercommscada/identity/AuthenticationWorker.h"

namespace powercommscada::app {

/// Identity HTTP boundary: login, sessions, passwords and user directories.
/// Session/CSRF and public error rules are shared with the project API.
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
    static transport::HttpResponse webHost(const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> webContext(const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> logout(
        const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> changePassword(
        const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> lookupUser(
        const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> listUsers(
        const transport::HttpRequest &request);
    static QByteArray sessionCookieName();

private:
    identity::BoundedAuthenticationWorker &m_worker;
    AuthenticationHttpPolicy m_policy;
    TrustedRequestSource m_source;
};

} // namespace powercommscada::app
