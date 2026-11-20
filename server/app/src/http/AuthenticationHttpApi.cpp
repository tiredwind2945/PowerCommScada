#include "powercommscada/app/AuthenticationHttpApi.h"
#include "powercommscada/app/SystemInfoService.h"
#include "powercommscada/app/AuthenticationHttpMapping.h"
#include "powercommscada/app/SecretProvider.h"

#include <QJsonArray>
#include <QCoreApplication>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QLoggingCategory>
#include <QRegularExpression>
#include <QUuid>
#include <QCryptographicHash>

Q_LOGGING_CATEGORY(lcAuthenticationAudit, "scada.security.authentication")

namespace powercommscada::app {
using namespace session_http;
namespace {

identity::audit::AuditContext auditContext(const transport::HttpRequest &request,QString source = {})
{
    identity::audit::AuditContext result;
    result.requestId=request.requestId.isEmpty()?QUuid::createUuid().toString(QUuid::WithoutBraces):request.requestId;
    result.sourceId=source.isEmpty()?(request.peerAddress.isEmpty()?QStringLiteral("transport"):QStringLiteral("peer:")+request.peerAddress):QStringLiteral("trusted:")+source;
    return result;
}

QJsonObject workspaceJson(const identity::WorkspaceDefinition &workspace)
{
    return QJsonObject{
        {QStringLiteral("id"), workspace.id},
        {QStringLiteral("name"), workspace.displayName},
        {QStringLiteral("entryPath"), workspace.entryPath},
        {QStringLiteral("icon"), workspace.icon},
        {QStringLiteral("displayOrder"), workspace.displayOrder},
    };
}

QJsonObject userDirectoryJson(const identity::UserAccount &user)
{
    return QJsonObject{
        {QStringLiteral("userId"), user.userId},
        {QStringLiteral("username"), user.username},
        {QStringLiteral("displayName"), user.displayName},
        {QStringLiteral("enabled"), user.enabled},
        {QStringLiteral("passwordChangeRequired"), false},
        {QStringLiteral("authzVersion"), QString::number(user.authzVersion)},
        {QStringLiteral("rowVersion"), QString::number(user.rowVersion)},
    };
}

QJsonObject sessionJson(const identity::UserAccount &user,
                        const identity::AuthorizationSnapshot &authorization,
                        const identity::SessionRecord &session,
                        const identity::WorkspaceAccessResult &workspaceAccess,
                        QByteArrayView csrfToken,int minimumPasswordCharacters)
{
    QJsonArray workspaces;
    for (const auto &workspace : workspaceAccess.availableWorkspaces)
        workspaces.append(workspaceJson(workspace));
    return QJsonObject{
        {QStringLiteral("schemaVersion"), QStringLiteral("1")},
        {QStringLiteral("user"),
         QJsonObject{{QStringLiteral("userId"), user.userId},
                     {QStringLiteral("username"), user.username},
                     {QStringLiteral("displayName"), user.displayName},
                     {QStringLiteral("passwordChangeRequired"), false}}},
        {QStringLiteral("authzVersion"),
         QString::number(authorization.authzVersion)},
        {QStringLiteral("session"),
         QJsonObject{{QStringLiteral("idleExpiresAt"),
                      session.idleExpiresAtUtc.toString(Qt::ISODateWithMs)},
                     {QStringLiteral("absoluteExpiresAt"),
                      session.absoluteExpiresAtUtc.toString(Qt::ISODateWithMs)}}},
        {QStringLiteral("availableWorkspaces"), workspaces},
        {QStringLiteral("minimumPasswordCharacters"),minimumPasswordCharacters},
        {QStringLiteral("csrfToken"),
         QString::fromLatin1(csrfToken.data(), csrfToken.size())},
    };
}

std::optional<identity::AuthenticationRequest> parseLoginRequest(
    const transport::HttpRequest &request, qsizetype maximumBodyBytes,
    QString sourceKey)
{
    if (!contentTypeIsJson(request) || request.body.isEmpty()
        || request.body.size() > maximumBodyBytes) {
        return std::nullopt;
    }
    QJsonParseError parseError{};
    const QJsonDocument document = QJsonDocument::fromJson(
        request.body, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return std::nullopt;
    const QJsonObject object = document.object();
    static const QSet<QString> allowed{
        QStringLiteral("schemaVersion"), QStringLiteral("username"),
        QStringLiteral("password"), QStringLiteral("returnPath")};
    for (auto iterator = object.constBegin(); iterator != object.constEnd();
         ++iterator) {
        if (!allowed.contains(iterator.key()))
            return std::nullopt;
    }
    const QJsonValue schemaVersion = object.value(QStringLiteral("schemaVersion"));
    const QJsonValue username = object.value(QStringLiteral("username"));
    const QJsonValue password = object.value(QStringLiteral("password"));
    const QJsonValue returnPath = object.value(QStringLiteral("returnPath"));
    if (!schemaVersion.isString()
        || schemaVersion.toString() != QStringLiteral("1")
        || !username.isString() || !password.isString()
        || (!returnPath.isUndefined() && !returnPath.isString())) {
        return std::nullopt;
    }
    return identity::AuthenticationRequest{
        username.toString(), password.toString(), std::move(sourceKey),
        returnPath.toString(), {}};
}

transport::HttpResponse successfulLogout()
{
    auto response = transport::HttpResponse::json(
        QJsonObject{{QStringLiteral("schemaVersion"), QStringLiteral("1")},
                    {QStringLiteral("loggedOut"), true}});
    addClearedCookies(&response);
    disableCaching(&response);
    return response;
}

std::optional<identity::PasswordChangeRequest> parsePasswordChangeRequest(
    const transport::HttpRequest &request, qsizetype maximumBodyBytes,
    QString rawToken)
{
    if (!contentTypeIsJson(request) || request.body.isEmpty()
        || request.body.size() > maximumBodyBytes)
        return std::nullopt;
    QJsonParseError error{};
    const QJsonDocument document = QJsonDocument::fromJson(request.body, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject())
        return std::nullopt;
    const QJsonObject object = document.object();
    static const QSet<QString> allowed{
        QStringLiteral("schemaVersion"), QStringLiteral("currentPassword"),
        QStringLiteral("newPassword")};
    for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
        if (!allowed.contains(it.key()))
            return std::nullopt;
    }
    if (object.value(QStringLiteral("schemaVersion")).toString()
            != QStringLiteral("1")
        || !object.value(QStringLiteral("currentPassword")).isString()
        || !object.value(QStringLiteral("newPassword")).isString())
        return std::nullopt;
    return identity::PasswordChangeRequest{
        std::move(rawToken),
        object.value(QStringLiteral("currentPassword")).toString(),
        object.value(QStringLiteral("newPassword")).toString(), {}};
}

std::optional<QPair<QString, QString>> parseUserLookupQuery(
    const transport::HttpRequest &request)
{
    if (!request.body.isEmpty() || request.query.isEmpty()
        || request.query.size() > 160) return std::nullopt;
    const QStringList fields = request.query.split(u'&', Qt::KeepEmptyParts);
    if (fields.size() != 2) return std::nullopt;
    QString projectId;
    QString userId;
    for (const QString &field : fields) {
        if (field.startsWith(QStringLiteral("projectId="))
            && projectId.isEmpty()) {
            projectId = field.mid(10);
        } else if (field.startsWith(QStringLiteral("userId="))
                   && userId.isEmpty()) {
            userId = field.mid(7);
        } else {
            return std::nullopt;
        }
    }
    static const QRegularExpression idPattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    if (!idPattern.match(projectId).hasMatch()
        || !idPattern.match(userId).hasMatch()) return std::nullopt;
    return QPair<QString, QString>{projectId, userId};
}

struct UserDirectoryQuery
{
    QString projectId;
    QString afterUserId;
    int limit = 20;
};

std::optional<UserDirectoryQuery> parseUserDirectoryQuery(
    const transport::HttpRequest &request)
{
    if (!request.body.isEmpty() || request.query.isEmpty()
        || request.query.size() > 180) return std::nullopt;
    const QStringList fields = request.query.split(u'&', Qt::KeepEmptyParts);
    if (fields.size() < 1 || fields.size() > 3) return std::nullopt;
    UserDirectoryQuery result;
    bool sawLimit = false;
    bool sawAfter = false;
    static const QRegularExpression idPattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    static const QRegularExpression limitPattern(QStringLiteral("^[1-9][0-9]{0,2}$"));
    for (const QString &field : fields) {
        if (field.startsWith(QStringLiteral("projectId="))
            && result.projectId.isEmpty()) {
            result.projectId = field.mid(10);
        } else if (field.startsWith(QStringLiteral("limit=")) && !sawLimit) {
            const QString value = field.mid(6);
            if (!limitPattern.match(value).hasMatch()) return std::nullopt;
            result.limit = value.toInt();
            sawLimit = true;
        } else if (field.startsWith(QStringLiteral("afterUserId="))
                   && !sawAfter) {
            result.afterUserId = field.mid(12);
            sawAfter = true;
        } else {
            return std::nullopt;
        }
    }
    if (!idPattern.match(result.projectId).hasMatch()
        || (sawAfter && !idPattern.match(result.afterUserId).hasMatch())
        || result.limit > 100) return std::nullopt;
    return result;
}

} // namespace

AuthenticationHttpApi::AuthenticationHttpApi(
    identity::BoundedAuthenticationWorker &worker,
    AuthenticationHttpPolicy policy, TrustedRequestSource source, QString simulationProject, QString simulationNode, quint16 simulationPort, bool simulatedInputDeclared,identity::audit::AuditEventRecorder auditRecorder,std::optional<QSet<QString>> enabledModules)
    : m_worker(worker), m_policy(std::move(policy)), m_source(std::move(source)),
      m_simulationProject(std::move(simulationProject)), m_simulationNode(std::move(simulationNode)), m_simulationPort(simulationPort), m_simulatedInputDeclared(simulatedInputDeclared),m_auditRecorder(std::move(auditRecorder)),m_enabledModules(std::move(enabledModules))
{
}

void AuthenticationHttpApi::recordLoginRejection(const transport::HttpRequest &request,
    const QString &reason,quint64 inFlight,quint64 capacity) const
{
    if(!m_auditRecorder)return;
    identity::audit::AuditEvent event;
    event.actorId="anonymous";event.moduleId="security.authentication";
    event.action="identity.login.rejected";event.subjectType="session";event.subjectId="login";
    event.outcome="denied";event.occurredAtUtc=QDateTime::currentDateTimeUtc();
    event.context.requestId=request.requestId.isEmpty()?QUuid::createUuid().toString(QUuid::WithoutBraces):request.requestId;event.context.reasonCode=reason;
    event.context.sourceId="peer:"+QString::fromLatin1(QCryptographicHash::hash(request.peerAddress.toUtf8(),QCryptographicHash::Sha256).toHex());
    event.details={{"requestMethod","POST"},{"requestRoute","/api/v1/auth/login"}};
    if(capacity) {event.details.insert("capacity",int(capacity));event.details.insert("inFlight",int(inFlight));}
    try {m_auditRecorder(std::move(event));} catch (...) { }
}

QByteArray AuthenticationHttpApi::sessionCookieName()
{
    return kSessionCookieName;
}

QFuture<transport::HttpResponse> AuthenticationHttpApi::login(
    const transport::HttpRequest &request)
{
    const transport::HttpRequest context = responseContext(request);
    if (!originAllowed(request, m_policy)) {
        recordLoginRejection(request,QStringLiteral("AUTH_ORIGIN_REJECTED"));
        qCInfo(lcAuthenticationAudit).noquote()
            << QStringLiteral("login requestId=%1 outcome=origin_rejected")
                   .arg(context.requestId);
        return ready(publicError(
            context, 403, QStringLiteral("AUTH_ORIGIN_REJECTED"),
            QStringLiteral("请求来源不受信任")));
    }
    const TrustedSourceResult source = m_source.resolve(request);
    if (!source.succeeded()) {
        recordLoginRejection(request,QStringLiteral("AUTH_SOURCE_REJECTED"));
        qCInfo(lcAuthenticationAudit).noquote()
            << QStringLiteral("login requestId=%1 outcome=source_rejected")
                   .arg(context.requestId);
        return ready(publicError(
            context, 400, QStringLiteral("AUTH_REQUEST_INVALID"),
            QStringLiteral("登录请求无效")));
    }
    auto parsed = parseLoginRequest(
        request, m_policy.maximumLoginBodyBytes, source.sourceKey);
    if (!parsed) {
        recordLoginRejection(request,QStringLiteral("AUTH_REQUEST_INVALID"));
        qCInfo(lcAuthenticationAudit).noquote()
            << QStringLiteral("login requestId=%1 outcome=request_invalid")
                   .arg(context.requestId);
        return ready(publicError(
            context, 400, QStringLiteral("AUTH_REQUEST_INVALID"),
            QStringLiteral("登录请求无效")));
    }
    parsed->auditContext = auditContext(request,source.sourceKey);
    auto submission = m_worker.submit(std::move(*parsed));
    if (!submission.accepted()) {
        recordLoginRejection(request,submission.status==identity::AuthenticationSubmitStatus::CapacityExceeded
            ?QStringLiteral("AUTH_WORKER_CAPACITY"):QStringLiteral("AUTH_WORKER_UNAVAILABLE"));
        qCInfo(lcAuthenticationAudit).noquote()
            << QStringLiteral("login requestId=%1 outcome=worker_rejected")
                   .arg(context.requestId);
        return ready(unavailableResponse(
            context, submission.status
                         == identity::AuthenticationSubmitStatus::CapacityExceeded));
    }
    return submission.result.then(
        QtFuture::Launch::Sync,
        [context](identity::AuthenticationResult result) mutable {
            if (!result.succeeded()) {
                qCInfo(lcAuthenticationAudit).noquote()
                    << QStringLiteral("login requestId=%1 outcome=%2 diagnostic=%3")
                           .arg(context.requestId)
                           .arg(static_cast<int>(result.outcome))
                           .arg(static_cast<int>(result.diagnostic));
                auto response = authenticationErrorResponse(result.outcome,
                                                            context);
                disableCaching(&response);
                return response;
            }

            auto &success = *result.success;
            QByteArray rawToken = success.issuedSession.rawToken.toLatin1();
            QByteArray requestToken = csrfToken(rawToken);
            auto response = transport::HttpResponse::json(
                sessionJson(success.user, success.authorization,
                            success.issuedSession.record,
                            success.workspaceAccess, requestToken,success.minimumPasswordCharacters));
            addAuthenticatedSessionCookie(&response,rawToken);
            disableCaching(&response);
            qCInfo(lcAuthenticationAudit).noquote()
                << QStringLiteral("login requestId=%1 outcome=success userId=%2")
                       .arg(context.requestId, success.user.userId);
            wipe(success.issuedSession.rawToken);
            wipe(rawToken);
            wipe(requestToken);
            return response;
        });
}

QFuture<transport::HttpResponse> AuthenticationHttpApi::currentSession(
    const transport::HttpRequest &request)
{
    const transport::HttpRequest context = responseContext(request);
    CookieResult session = cookie(request, kSessionCookieName);
    if (session.state != CookieState::Found || !canonicalToken(session.value)) {
        wipe(session.value);
        auto response = publicError(
            context, 401, QStringLiteral("AUTH_SESSION_INVALID"),
            QStringLiteral("登录会话无效或已过期"));
        addClearedCookies(&response);
        return ready(std::move(response));
    }
    QByteArray requestToken = csrfToken(session.value);
    SecretValue rawToken(std::move(session.value));
    auto submission = m_worker.submit(identity::CurrentSessionRequest{
        QString::fromLatin1(rawToken.bytes()), {}, true});
    wipe(session.value);
    if (!submission.accepted()) {
        wipe(requestToken);
        return ready(unavailableResponse(
            context, submission.status
                         == identity::AuthenticationSubmitStatus::CapacityExceeded));
    }
    return submission.result.then(
        QtFuture::Launch::Sync,
        [context, requestToken = std::move(requestToken), rawToken = std::move(rawToken)](
            identity::CurrentSessionResult result) mutable {
            if (result.outcome
                == identity::CurrentSessionOutcome::InvalidSession) {
                auto response = publicError(
                    context, 401, QStringLiteral("AUTH_SESSION_INVALID"),
                    QStringLiteral("登录会话无效或已过期"));
                addClearedCookies(&response);
                wipe(requestToken);
                rawToken=SecretValue{};
                return response;
            }
            if (!result.succeeded()) {
                wipe(requestToken);
                rawToken=SecretValue{};
                return unavailableResponse(context, false);
            }
            const auto &success = *result.success;
            auto response = transport::HttpResponse::json(
                sessionJson(success.user, success.authorization,
                            success.session, success.workspaceAccess,
                            requestToken,success.minimumPasswordCharacters));
            addAuthenticatedSessionCookie(&response,rawToken.bytes());
            wipe(requestToken);
            rawToken=SecretValue{};
            disableCaching(&response);
            return response;
        });
}

transport::HttpResponse AuthenticationHttpApi::webHost(const transport::HttpRequest &request)
{
    const auto context = responseContext(request);
    if (!request.query.isEmpty() || !request.body.isEmpty())
        return publicError(context, 400, QStringLiteral("WEB_QUERY_INVALID"), QStringLiteral("宿主查询不接受参数"));
    auto response = transport::HttpResponse::json({
        {"schemaVersion", "1"}, {"webContractVersion", "1"}, {"hostKind", "scada"},
        {"authKind", "sessionCookie"}, {"serviceVersion", QCoreApplication::applicationVersion().isEmpty()
            ? QStringLiteral("0.0.0") : QCoreApplication::applicationVersion()}});
    disableCaching(&response);
    return response;
}

transport::HttpResponse AuthenticationHttpApi::webBusiness(const transport::HttpRequest &request, QStringView configured)
{
    const auto context = responseContext(request);
    if (!request.query.isEmpty() || !request.body.isEmpty())
        return publicError(context, 400, QStringLiteral("WEB_QUERY_INVALID"), QStringLiteral("业务查询不接受参数"));
    const auto business = configured.toString();
    if (!business.isEmpty() && !QSet<QString>{"forward", "auxiliary", "central"}.contains(business))
        return unavailableResponse(context, false);
    auto response = transport::HttpResponse::json({{"schemaVersion", "1"},
        {"state", business.isEmpty() ? QStringLiteral("unconfigured") : QStringLiteral("fixed")},
        {"business", business.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(business)},
        {"writable", false}, {"runtimeReady", !business.isEmpty()}});
    disableCaching(&response);
    return response;
}

QFuture<transport::HttpResponse> AuthenticationHttpApi::webContext(const transport::HttpRequest &request)
{
    const auto context = responseContext(request);
    QString projectId;
    if (!request.body.isEmpty() || (!request.query.isEmpty()
        && (!request.query.startsWith("projectId=") || request.query.contains('&')
            || !QRegularExpression("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$")
                    .match(projectId = request.query.mid(10)).hasMatch())))
        return ready(publicError(context, 400, QStringLiteral("WEB_QUERY_INVALID"), QStringLiteral("上下文查询参数无效")));
    auto session = cookie(request, kSessionCookieName);
    if (session.state != CookieState::Found || !canonicalToken(session.value)) {
        wipe(session.value);
        auto response = publicError(context, 401, QStringLiteral("AUTH_SESSION_INVALID"), QStringLiteral("登录会话无效或已过期"));
        addClearedCookies(&response);
        return ready(std::move(response));
    }
    auto submission = m_worker.submit(identity::CurrentSessionRequest{QString::fromLatin1(session.value), {}, false});
    wipe(session.value);
    if (!submission.accepted())
        return ready(unavailableResponse(context, submission.status == identity::AuthenticationSubmitStatus::CapacityExceeded));
    return submission.result.then(QtFuture::Launch::Sync, [context, projectId, simulationProject=m_simulationProject, simulationNode=m_simulationNode, simulationPort=m_simulationPort, simulatedInputDeclared=m_simulatedInputDeclared,enabledModules=m_enabledModules](identity::CurrentSessionResult result) {
        if (result.outcome == identity::CurrentSessionOutcome::InvalidSession) {
            auto response = publicError(context, 401, QStringLiteral("AUTH_SESSION_INVALID"), QStringLiteral("登录会话无效或已过期"));
            addClearedCookies(&response);
            return response;
        }
        if (!result.succeeded() || !result.evaluatedAtUtc.isValid()
            || result.evaluatedAtUtc.msecsTo(QDateTime::currentDateTimeUtc()) > 2000)
            return unavailableResponse(context, false);
        const auto &success = *result.success;
        auto access = success.workspaceAccess;
        if (!projectId.isEmpty()) {
            QVector<identity::RoleBinding> bindings;
            for (const auto &binding : success.authorization.bindings)
                if (binding.projectId == projectId) bindings.append(binding);
            access = identity::WorkspaceAccess{}.evaluate(success.user.userId, bindings,
                success.workspaceAccess.availableWorkspaces, QDateTime::currentDateTimeUtc());
            if (access.availableWorkspaces.isEmpty())
                return publicError(context, 403, QStringLiteral("WEB_CONTEXT_ACCESS_DENIED"), QStringLiteral("无权访问该工程上下文"));
        }
        QJsonArray workspaces;
        QSet<QString> moduleSet;
        for (const auto &workspace : access.availableWorkspaces) {
            workspaces.append(QJsonObject{{"id", workspace.id}, {"name", workspace.displayName}, {"entryPath", workspace.entryPath}});
            if (workspace.id == "engineering") {
                moduleSet.unite(QSet<QString>{"acquisition", "points", "forwarding", "configuration", "communication",
                    "equipment", "screens", "alarms", "history", "control", "identity"});
            } else if (workspace.id == "ops") {
                moduleSet.unite(QSet<QString>{"communication", "points", "monitoring", "equipment", "screens", "alarms", "history", "control"});
            } else if (workspace.id == "diagnostics") {
                moduleSet.unite(QSet<QString>{"communication", "pointDiagnostics", "identity"});
            }
        }
        if (enabledModules) moduleSet.intersect(*enabledModules);
        QStringList modules(moduleSet.cbegin(), moduleSet.cend());
        modules.sort();
        QJsonArray moduleArray;
        for (const auto &module : modules) moduleArray.append(module);
        QJsonObject body{{"systemInfoReadable",canReadSystemInfo(success,QDateTime::currentDateTimeUtc())}, {"schemaVersion", "1"}, {"hostKind", "scada"},
            {"configAuthority", "scadaProject"}, {"authzVersion", QString::number(success.authorization.authzVersion)},
            {"workspaces", workspaces}, {"modules", moduleArray}};
        QVector<identity::RoleBinding> simulationBindings;
        for (const auto &binding : success.authorization.bindings)
            if (binding.projectId == simulationProject) simulationBindings.append(binding);
        const auto simulationAccess = identity::WorkspaceAccess{}.evaluate(success.user.userId, simulationBindings,
            success.workspaceAccess.availableWorkspaces, QDateTime::currentDateTimeUtc());
        bool simulationProjectAccessible = false;
        for (const auto &workspace : simulationAccess.availableWorkspaces)
            if (workspace.id == u"engineering") { simulationProjectAccessible = true; break; }
        if (!simulationProject.isEmpty() && !simulationNode.isEmpty() && moduleSet.contains("configuration")
            && simulationProjectAccessible && (projectId.isEmpty() || projectId == simulationProject))
        {
            QJsonObject simulation{{"projectId", simulationProject}, {"nodeId", simulationNode},
                {"remoteAddress", "127.0.0.1"}, {"remotePort", simulationPort}};
            if (simulatedInputDeclared) simulation.insert("simulatedInputDeclared", true);
            body.insert("patrolUdpSimulation", simulation);
        }
        auto response = transport::HttpResponse::json(body);
        disableCaching(&response);
        return response;
    });
}

QFuture<transport::HttpResponse> AuthenticationHttpApi::logout(
    const transport::HttpRequest &request)
{
    const transport::HttpRequest context = responseContext(request);
    if (!originAllowed(request, m_policy)) {
        qCInfo(lcAuthenticationAudit).noquote()
            << QStringLiteral("logout requestId=%1 outcome=origin_rejected")
                   .arg(context.requestId);
        return ready(publicError(
            context, 403, QStringLiteral("AUTH_ORIGIN_REJECTED"),
            QStringLiteral("请求来源不受信任")));
    }
    QByteArray csrfHeader = request.headers.value(
        QStringLiteral("x-csrf-token")).toLatin1();
    CookieResult session = cookie(request, kSessionCookieName);
    if (session.state == CookieState::Missing) {
        wipe(csrfHeader);
        return ready(successfulLogout());
    }
    if (session.state != CookieState::Found || !canonicalToken(session.value)) {
        wipe(session.value);
        wipe(csrfHeader);
        qCInfo(lcAuthenticationAudit).noquote()
            << QStringLiteral("logout requestId=%1 outcome=csrf_rejected")
                   .arg(context.requestId);
        auto response=publicError(
            context, 403, QStringLiteral("AUTH_CSRF_REJECTED"),
            QStringLiteral("请求安全校验失败"));
        addClearedCookies(&response);
        return ready(std::move(response));
    }
    QByteArray expectedCsrfToken = csrfToken(session.value);
    const bool csrfAccepted = canonicalToken(csrfHeader)
        && constantTimeEqual(expectedCsrfToken, csrfHeader);
    wipe(expectedCsrfToken);
    wipe(csrfHeader);
    if (!csrfAccepted) {
        wipe(session.value);
        qCInfo(lcAuthenticationAudit).noquote()
            << QStringLiteral("logout requestId=%1 outcome=csrf_rejected")
                   .arg(context.requestId);
        return ready(publicError(
            context, 403, QStringLiteral("AUTH_CSRF_REJECTED"),
            QStringLiteral("请求安全校验失败")));
    }

    auto submission = m_worker.submit(identity::LogoutRequest{
        QString::fromLatin1(session.value), {},auditContext(request)});
    wipe(session.value);
    if (!submission.accepted()) {
        return ready(unavailableResponse(
            context, submission.status
                         == identity::AuthenticationSubmitStatus::CapacityExceeded));
    }
    return submission.result.then(
        QtFuture::Launch::Sync,
        [context](identity::LogoutResult result) mutable {
            if (result.outcome == identity::LogoutOutcome::ServiceUnavailable)
                return unavailableResponse(context, false);
            qCInfo(lcAuthenticationAudit).noquote()
                << QStringLiteral("logout requestId=%1 outcome=success")
                       .arg(context.requestId);
            return successfulLogout();
        });
}

QFuture<transport::HttpResponse> AuthenticationHttpApi::changePassword(
    const transport::HttpRequest &request)
{
    const transport::HttpRequest context = responseContext(request);
    if (!originAllowed(request, m_policy)) {
        return ready(publicError(context, 403,
                                 QStringLiteral("AUTH_ORIGIN_REJECTED"),
                                 QStringLiteral("请求来源不受信任")));
    }
    QByteArray csrfHeader = request.headers.value(
        QStringLiteral("x-csrf-token")).toLatin1();
    CookieResult session = cookie(request, kSessionCookieName);
    if (session.state != CookieState::Found || !canonicalToken(session.value)) {
        wipe(session.value);
        wipe(csrfHeader);
        auto response = publicError(context, 401,
                                    QStringLiteral("AUTH_SESSION_INVALID"),
                                    QStringLiteral("登录会话无效或已过期"));
        addClearedCookies(&response);
        return ready(std::move(response));
    }
    QByteArray expected = csrfToken(session.value);
    const bool csrfAccepted = canonicalToken(csrfHeader)
        && constantTimeEqual(expected, csrfHeader);
    wipe(expected);
    wipe(csrfHeader);
    if (!csrfAccepted) {
        wipe(session.value);
        return ready(publicError(context, 403,
                                 QStringLiteral("AUTH_CSRF_REJECTED"),
                                 QStringLiteral("请求安全校验失败")));
    }
    QString rawToken = QString::fromLatin1(session.value);
    wipe(session.value);
    auto parsed = parsePasswordChangeRequest(request, m_policy.maximumLoginBodyBytes,
                                             std::move(rawToken));
    if (!parsed) {
        return ready(publicError(context, 400,
                                 QStringLiteral("AUTH_REQUEST_INVALID"),
                                 QStringLiteral("改密请求无效")));
    }
    parsed->auditContext = auditContext(request);
    auto submission = m_worker.submit(std::move(*parsed));
    if (!submission.accepted()) {
        return ready(unavailableResponse(
            context, submission.status
                         == identity::AuthenticationSubmitStatus::CapacityExceeded));
    }
    return submission.result.then(
        QtFuture::Launch::Sync,
        [context](identity::PasswordChangeResult result) {
            using Outcome = identity::PasswordChangeOutcome;
            switch (result.outcome) {
            case Outcome::Success: {
                qCInfo(lcAuthenticationAudit).noquote()
                    << QStringLiteral("password_change requestId=%1 outcome=success")
                           .arg(context.requestId);
                auto response = transport::HttpResponse::json(QJsonObject{
                    {QStringLiteral("schemaVersion"), QStringLiteral("1")},
                    {QStringLiteral("passwordChanged"), true}});
                addClearedCookies(&response);
                disableCaching(&response);
                return response;
            }
            case Outcome::InvalidRequest:
                return publicError(context, 400, QStringLiteral("AUTH_REQUEST_INVALID"),
                                   QStringLiteral("新密码至少需要 12 个字符，且不能与旧密码相同"));
            case Outcome::InvalidSession: {
                auto response = publicError(context, 401,
                    QStringLiteral("AUTH_SESSION_INVALID"),
                    QStringLiteral("登录会话无效或已过期"));
                addClearedCookies(&response);
                return response;
            }
            case Outcome::Forbidden:
                return publicError(context, 403, QStringLiteral("AUTH_FORBIDDEN"),
                                   QStringLiteral("当前账号无权执行改密"));
            case Outcome::InvalidCurrentPassword:
                return publicError(context, 403,
                                   QStringLiteral("AUTH_CURRENT_PASSWORD_INVALID"),
                                   QStringLiteral("当前密码错误"));
            case Outcome::Conflict:
                return publicError(context, 409, QStringLiteral("AUTH_STATE_CONFLICT"),
                                   QStringLiteral("账号状态已变化，请重新登录后重试"));
            case Outcome::ServiceBusy:
                return unavailableResponse(context, true);
            case Outcome::ServiceUnavailable:
                return unavailableResponse(context, false);
            }
            return unavailableResponse(context, false);
        });
}

QFuture<transport::HttpResponse> AuthenticationHttpApi::lookupUser(
    const transport::HttpRequest &request)
{
    const transport::HttpRequest context = responseContext(request);
    const auto query = parseUserLookupQuery(request);
    if (!query) {
        return ready(publicError(context, 400, QStringLiteral("IAM_QUERY_INVALID"),
                                 QStringLiteral("用户查询参数无效")));
    }
    CookieResult session = cookie(request, kSessionCookieName);
    if (session.state != CookieState::Found || !canonicalToken(session.value)) {
        wipe(session.value);
        auto response = publicError(context, 401,
                                    QStringLiteral("AUTH_SESSION_INVALID"),
                                    QStringLiteral("登录会话无效或已过期"));
        addClearedCookies(&response);
        return ready(std::move(response));
    }
    identity::UserLookupRequest lookup;
    lookup.rawToken = QString::fromLatin1(session.value);
    lookup.projectId = query->first;
    lookup.userId = query->second;
    wipe(session.value);
    auto submission = m_worker.submit(std::move(lookup));
    if (!submission.accepted()) {
        return ready(unavailableResponse(
            context, submission.status
                         == identity::AuthenticationSubmitStatus::CapacityExceeded));
    }
    return submission.result.then(
        QtFuture::Launch::Sync,
        [context, projectId = query->first](identity::UserLookupResult result) {
            using Outcome = identity::UserLookupOutcome;
            switch (result.outcome) {
            case Outcome::Success: {
                if (!result.user)
                    return unavailableResponse(context, false);
                const identity::UserAccount &user = *result.user;
                auto response = transport::HttpResponse::json(QJsonObject{
                    {QStringLiteral("schemaVersion"), QStringLiteral("1")},
                    {QStringLiteral("projectId"), projectId},
                    {QStringLiteral("user"), userDirectoryJson(user)}});
                disableCaching(&response);
                return response;
            }
            case Outcome::InvalidRequest:
                return publicError(context, 400, QStringLiteral("IAM_QUERY_INVALID"),
                                   QStringLiteral("用户查询参数无效"));
            case Outcome::InvalidSession: {
                auto response = publicError(context, 401,
                    QStringLiteral("AUTH_SESSION_INVALID"),
                    QStringLiteral("登录会话无效或已过期"));
                addClearedCookies(&response);
                return response;
            }
            case Outcome::Forbidden:
                return publicError(context, 403,
                                   QStringLiteral("IAM_ACCESS_DENIED"),
                                   QStringLiteral("无权读取该工程用户"));
            case Outcome::NotFound:
                return publicError(context, 404,
                                   QStringLiteral("IAM_USER_NOT_FOUND"),
                                   QStringLiteral("该工程中没有此用户"));
            case Outcome::ServiceUnavailable:
                return unavailableResponse(context, false);
            }
            return unavailableResponse(context, false);
        });
}

QFuture<transport::HttpResponse> AuthenticationHttpApi::listUsers(
    const transport::HttpRequest &request)
{
    const transport::HttpRequest context = responseContext(request);
    const auto query = parseUserDirectoryQuery(request);
    if (!query) {
        return ready(publicError(context, 400, QStringLiteral("IAM_QUERY_INVALID"),
                                 QStringLiteral("用户目录参数无效")));
    }
    CookieResult session = cookie(request, kSessionCookieName);
    if (session.state != CookieState::Found || !canonicalToken(session.value)) {
        wipe(session.value);
        auto response = publicError(context, 401,
                                    QStringLiteral("AUTH_SESSION_INVALID"),
                                    QStringLiteral("登录会话无效或已过期"));
        addClearedCookies(&response);
        return ready(std::move(response));
    }
    identity::UserDirectoryRequest list;
    list.rawToken = QString::fromLatin1(session.value);
    list.projectId = query->projectId;
    list.afterUserId = query->afterUserId;
    list.limit = query->limit;
    wipe(session.value);
    auto submission = m_worker.submit(std::move(list));
    if (!submission.accepted()) {
        return ready(unavailableResponse(
            context, submission.status
                         == identity::AuthenticationSubmitStatus::CapacityExceeded));
    }
    return submission.result.then(
        QtFuture::Launch::Sync,
        [context, projectId = query->projectId](identity::UserDirectoryResult result) {
            using Outcome = identity::UserLookupOutcome;
            switch (result.outcome) {
            case Outcome::Success: {
                if (result.users.size() > 100)
                    return unavailableResponse(context, false);
                QJsonArray users;
                for (const auto &user : result.users)
                    users.append(userDirectoryJson(user));
                QJsonValue next = result.nextAfterUserId.isEmpty()
                    ? QJsonValue(QJsonValue::Null)
                    : QJsonValue(result.nextAfterUserId);
                auto response = transport::HttpResponse::json(QJsonObject{
                    {QStringLiteral("schemaVersion"), QStringLiteral("1")},
                    {QStringLiteral("projectId"), projectId},
                    {QStringLiteral("users"), users},
                    {QStringLiteral("nextAfterUserId"), next},
                });
                disableCaching(&response);
                return response;
            }
            case Outcome::InvalidRequest:
                return publicError(context, 400, QStringLiteral("IAM_QUERY_INVALID"),
                                   QStringLiteral("用户目录参数无效"));
            case Outcome::InvalidSession: {
                auto response = publicError(context, 401,
                    QStringLiteral("AUTH_SESSION_INVALID"),
                    QStringLiteral("登录会话无效或已过期"));
                addClearedCookies(&response);
                return response;
            }
            case Outcome::Forbidden:
                return publicError(context, 403,
                                   QStringLiteral("IAM_ACCESS_DENIED"),
                                   QStringLiteral("无权读取该工程用户"));
            case Outcome::NotFound:
                return publicError(context, 404,
                                   QStringLiteral("IAM_USER_NOT_FOUND"),
                                   QStringLiteral("该工程中没有此用户"));
            case Outcome::ServiceUnavailable:
                return unavailableResponse(context, false);
            }
            return unavailableResponse(context, false);
        });
}

} // namespace powercommscada::app
