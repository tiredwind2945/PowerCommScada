#pragma once

#include "powercommscada/app/SessionHttpSecurity.h"
#include "powercommscada/app/TrustedRequestSource.h"
#include "powercommscada/identity/AuthenticationWorker.h"
#include "powercommscada/identity/audit/AuditEvent.h"
#include <QSet>
#include <optional>

namespace powercommscada::app {

/// Identity HTTP boundary: login, sessions, passwords and user directories.
/// Session/CSRF and public error rules are shared with the project API.
class AuthenticationHttpApi final
{
public:
    AuthenticationHttpApi(identity::BoundedAuthenticationWorker &worker,
                          AuthenticationHttpPolicy policy,
                          TrustedRequestSource source = TrustedRequestSource{},
                          QString simulationProject = {}, QString simulationNode = {}, quint16 simulationPort = 9300,
                          bool simulatedInputDeclared = false,
                          identity::audit::AuditEventRecorder auditRecorder = {},
                          std::optional<QSet<QString>> enabledModules = std::nullopt);

    QFuture<transport::HttpResponse> login(
        const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> currentSession(
        const transport::HttpRequest &request);
    static transport::HttpResponse webHost(const transport::HttpRequest &request);
    static transport::HttpResponse webBusiness(const transport::HttpRequest &request, QStringView configured);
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
    QString m_simulationProject;
    QString m_simulationNode;
    quint16 m_simulationPort;
    bool m_simulatedInputDeclared;
    identity::audit::AuditEventRecorder m_auditRecorder;
    std::optional<QSet<QString>> m_enabledModules;
    void recordLoginRejection(const transport::HttpRequest &,const QString &reason,
        quint64 inFlight=0,quint64 capacity=0) const;
};

} // namespace powercommscada::app
