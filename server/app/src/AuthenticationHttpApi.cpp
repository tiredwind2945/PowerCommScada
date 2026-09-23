#include "powercommscada/app/AuthenticationHttpApi.h"

#include "powercommscada/app/AuthenticationHttpMapping.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QLoggingCategory>
#include <QRegularExpression>

#include <algorithm>
#include <utility>

Q_LOGGING_CATEGORY(lcAuthenticationAudit, "scada.security.authentication")

namespace powercommscada::app {
namespace {

const QByteArray kSessionCookieName =
    QByteArrayLiteral("__Secure-PowerCommSCADA-Session");
const QByteArray kCookieAttributes =
    QByteArrayLiteral("; Path=/api/v1; Secure; SameSite=Strict");

void wipe(QString &value)
{
    value.detach();
    for (QChar &character : value)
        character = QChar{};
    value.clear();
}

void wipe(QByteArray &value)
{
    volatile char *bytes = value.data();
    for (qsizetype index = 0; index < value.size(); ++index)
        bytes[index] = 0;
    value.clear();
}

transport::HttpRequest responseContext(const transport::HttpRequest &request)
{
    transport::HttpRequest result;
    result.method = request.method;
    result.path = request.path;
    result.requestId = request.requestId;
    return result;
}

void disableCaching(transport::HttpResponse *response)
{
    response->headers.push_back(
        {QByteArrayLiteral("Cache-Control"), QByteArrayLiteral("no-store")});
    response->headers.push_back(
        {QByteArrayLiteral("Pragma"), QByteArrayLiteral("no-cache")});
}

transport::HttpResponse publicError(const transport::HttpRequest &request,
                                    int status, QString code,
                                    QString message, bool retryable = false)
{
    QJsonObject payload = transport::makeErrorPayload(
        code, message, request.requestId, request.path);
    if (retryable)
        payload.insert(QStringLiteral("retryable"), true);
    auto response = transport::HttpResponse::json(payload, status);
    disableCaching(&response);
    return response;
}

transport::HttpResponse unavailableResponse(
    const transport::HttpRequest &request, bool busy)
{
    return publicError(
        request, 503,
        busy ? QStringLiteral("AUTH_BUSY")
             : QStringLiteral("AUTH_UNAVAILABLE"),
        busy ? QStringLiteral("认证服务繁忙，请稍后重试")
             : QStringLiteral("认证服务暂不可用"),
        true);
}

template<typename T>
QFuture<T> ready(T value)
{
    return QtFuture::makeReadyFuture(std::move(value));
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
        {QStringLiteral("passwordChangeRequired"), user.passwordChangeRequired},
        {QStringLiteral("authzVersion"), QString::number(user.authzVersion)},
        {QStringLiteral("rowVersion"), QString::number(user.rowVersion)},
    };
}

QJsonObject projectDirectoryJson(
    const identity::AuthorizedProjectSummary &project)
{
    return QJsonObject{
        {QStringLiteral("projectId"), project.projectId},
        {QStringLiteral("name"), project.name},
        {QStringLiteral("status"), project.status},
        {QStringLiteral("activeRevisionId"),
         project.activeRevisionId.isEmpty()
             ? QJsonValue(QJsonValue::Null)
             : QJsonValue(project.activeRevisionId)},
        {QStringLiteral("rowVersion"), QString::number(project.rowVersion)},
    };
}

QJsonObject sessionJson(const identity::UserAccount &user,
                        const identity::AuthorizationSnapshot &authorization,
                        const identity::SessionRecord &session,
                        const identity::WorkspaceAccessResult &workspaceAccess,
                        QByteArrayView csrfToken)
{
    QJsonArray workspaces;
    for (const auto &workspace : workspaceAccess.availableWorkspaces)
        workspaces.append(workspaceJson(workspace));
    return QJsonObject{
        {QStringLiteral("schemaVersion"), QStringLiteral("1")},
        {QStringLiteral("user"),
         QJsonObject{{QStringLiteral("userId"), user.userId},
                     {QStringLiteral("username"), user.username},
                     {QStringLiteral("displayName"), user.displayName}}},
        {QStringLiteral("authzVersion"),
         QString::number(authorization.authzVersion)},
        {QStringLiteral("session"),
         QJsonObject{{QStringLiteral("idleExpiresAt"),
                      session.idleExpiresAtUtc.toString(Qt::ISODateWithMs)},
                     {QStringLiteral("absoluteExpiresAt"),
                      session.absoluteExpiresAtUtc.toString(Qt::ISODateWithMs)}}},
        {QStringLiteral("availableWorkspaces"), workspaces},
        {QStringLiteral("csrfToken"),
         QString::fromLatin1(csrfToken.data(), csrfToken.size())},
    };
}

QByteArray csrfToken(QByteArrayView rawSessionToken)
{
    QByteArray input = QByteArrayLiteral("PowerCommSCADA-CSRF-v1\0");
    input.append(rawSessionToken.data(), rawSessionToken.size());
    QByteArray digest = QCryptographicHash::hash(input,
                                                 QCryptographicHash::Sha256);
    QByteArray token = digest.toBase64(
        QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
    wipe(input);
    wipe(digest);
    return token;
}

QByteArray setCookie(QByteArrayView name, QByteArrayView value, bool httpOnly)
{
    QByteArray result(name.data(), name.size());
    result.append('=');
    result.append(value.data(), value.size());
    result.append(kCookieAttributes);
    if (httpOnly)
        result.append(QByteArrayLiteral("; HttpOnly"));
    return result;
}

QByteArray clearCookie(QByteArrayView name, bool httpOnly)
{
    QByteArray result = setCookie(name, QByteArrayView{}, httpOnly);
    result.append(QByteArrayLiteral(
        "; Max-Age=0; Expires=Thu, 01 Jan 1970 00:00:00 GMT"));
    return result;
}

void addClearedCookies(transport::HttpResponse *response)
{
    response->headers.push_back(
        {QByteArrayLiteral("Set-Cookie"),
         clearCookie(kSessionCookieName, true)});
}

enum class CookieState
{
    Found,
    Missing,
    Invalid,
};

struct CookieResult
{
    CookieState state = CookieState::Missing;
    QByteArray value;
};

CookieResult cookie(const transport::HttpRequest &request, QByteArrayView name)
{
    const QByteArray header = request.headers.value(
        QStringLiteral("cookie")).toLatin1();
    if (header.isEmpty())
        return {};
    CookieResult result;
    const QList<QByteArray> parts = header.split(';');
    for (QByteArray part : parts) {
        part = part.trimmed();
        const qsizetype separator = part.indexOf('=');
        if (separator <= 0)
            continue;
        if (QByteArrayView(part).first(separator) != name)
            continue;
        if (result.state == CookieState::Found)
            return {CookieState::Invalid, {}};
        result.state = CookieState::Found;
        result.value = part.mid(separator + 1);
    }
    return result;
}

bool canonicalToken(QByteArrayView token)
{
    if (token.size() != 43)
        return false;
    QByteArray decoded = QByteArray::fromBase64(
        QByteArray(token.data(), token.size()),
        QByteArray::Base64UrlEncoding | QByteArray::AbortOnBase64DecodingErrors);
    const bool result = decoded.size() == 32
        && decoded.toBase64(QByteArray::Base64UrlEncoding
                            | QByteArray::OmitTrailingEquals)
               == token;
    wipe(decoded);
    return result;
}

bool constantTimeEqual(QByteArrayView left, QByteArrayView right)
{
    const qsizetype maximum = std::max(left.size(), right.size());
    unsigned char difference = static_cast<unsigned char>(left.size()
                                                           ^ right.size());
    for (qsizetype index = 0; index < maximum; ++index) {
        const unsigned char leftByte = index < left.size()
            ? static_cast<unsigned char>(left[index]) : 0;
        const unsigned char rightByte = index < right.size()
            ? static_cast<unsigned char>(right[index]) : 0;
        difference |= static_cast<unsigned char>(leftByte ^ rightByte);
    }
    return difference == 0;
}

bool contentTypeIsJson(const transport::HttpRequest &request)
{
    const QString value = request.headers.value(
        QStringLiteral("content-type")).trimmed().toLower();
    return value == QStringLiteral("application/json")
           || value.startsWith(QStringLiteral("application/json;"));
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

struct ProjectDirectoryQuery
{
    QString afterProjectId;
    int limit = 20;
};

std::optional<ProjectDirectoryQuery> parseProjectDirectoryQuery(
    const transport::HttpRequest &request)
{
    if (!request.body.isEmpty() || request.query.size() > 100)
        return std::nullopt;
    ProjectDirectoryQuery result;
    if (request.query.isEmpty()) return result;
    const QStringList fields = request.query.split(u'&', Qt::KeepEmptyParts);
    if (fields.size() > 2) return std::nullopt;
    bool sawLimit = false;
    bool sawAfter = false;
    static const QRegularExpression idPattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    static const QRegularExpression limitPattern(
        QStringLiteral("^[1-9][0-9]{0,2}$"));
    for (const QString &field : fields) {
        if (field.startsWith(QStringLiteral("limit=")) && !sawLimit) {
            const QString value = field.mid(6);
            if (!limitPattern.match(value).hasMatch()) return std::nullopt;
            result.limit = value.toInt();
            sawLimit = true;
        } else if (field.startsWith(QStringLiteral("afterProjectId="))
                   && !sawAfter) {
            result.afterProjectId = field.mid(15);
            sawAfter = true;
        } else {
            return std::nullopt;
        }
    }
    if (result.limit > 100
        || (sawAfter && !idPattern.match(result.afterProjectId).hasMatch()))
        return std::nullopt;
    return result;
}

}  // namespace

AuthenticationHttpApi::AuthenticationHttpApi(
    identity::BoundedAuthenticationWorker &worker,
    AuthenticationHttpPolicy policy, TrustedRequestSource source)
    : m_worker(worker)
    , m_policy(std::move(policy))
    , m_source(std::move(source))
{
}

QByteArray AuthenticationHttpApi::sessionCookieName()
{
    return kSessionCookieName;
}

bool AuthenticationHttpApi::originAllowed(
    const transport::HttpRequest &request) const
{
    const QString origin = request.headers.value(
        QStringLiteral("origin")).trimmed();
    return !origin.isEmpty() && !origin.contains(u',')
           && m_policy.allowedOrigins.contains(origin);
}

QFuture<transport::HttpResponse> AuthenticationHttpApi::login(
    const transport::HttpRequest &request)
{
    const transport::HttpRequest context = responseContext(request);
    if (!originAllowed(request)) {
        qCInfo(lcAuthenticationAudit).noquote()
            << QStringLiteral("login requestId=%1 outcome=origin_rejected")
                   .arg(context.requestId);
        return ready(publicError(
            context, 403, QStringLiteral("AUTH_ORIGIN_REJECTED"),
            QStringLiteral("请求来源不受信任")));
    }
    const TrustedSourceResult source = m_source.resolve(request);
    if (!source.succeeded()) {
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
        qCInfo(lcAuthenticationAudit).noquote()
            << QStringLiteral("login requestId=%1 outcome=request_invalid")
                   .arg(context.requestId);
        return ready(publicError(
            context, 400, QStringLiteral("AUTH_REQUEST_INVALID"),
            QStringLiteral("登录请求无效")));
    }
    auto submission = m_worker.submit(std::move(*parsed));
    if (!submission.accepted()) {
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
                    << QStringLiteral("login requestId=%1 outcome=%2")
                           .arg(context.requestId)
                           .arg(static_cast<int>(result.outcome));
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
                            success.workspaceAccess, requestToken));
            response.headers.push_back(
                {QByteArrayLiteral("Set-Cookie"),
                 setCookie(kSessionCookieName, rawToken, true)});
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
    auto submission = m_worker.submit(identity::CurrentSessionRequest{
        QString::fromLatin1(session.value), {}, true});
    wipe(session.value);
    if (!submission.accepted()) {
        wipe(requestToken);
        return ready(unavailableResponse(
            context, submission.status
                         == identity::AuthenticationSubmitStatus::CapacityExceeded));
    }
    return submission.result.then(
        QtFuture::Launch::Sync,
        [context, requestToken = std::move(requestToken)](
            identity::CurrentSessionResult result) mutable {
            if (result.outcome
                == identity::CurrentSessionOutcome::InvalidSession) {
                auto response = publicError(
                    context, 401, QStringLiteral("AUTH_SESSION_INVALID"),
                    QStringLiteral("登录会话无效或已过期"));
                addClearedCookies(&response);
                wipe(requestToken);
                return response;
            }
            if (!result.succeeded()) {
                wipe(requestToken);
                return unavailableResponse(context, false);
            }
            const auto &success = *result.success;
            auto response = transport::HttpResponse::json(
                sessionJson(success.user, success.authorization,
                            success.session, success.workspaceAccess,
                            requestToken));
            wipe(requestToken);
            disableCaching(&response);
            return response;
        });
}

QFuture<transport::HttpResponse> AuthenticationHttpApi::logout(
    const transport::HttpRequest &request)
{
    const transport::HttpRequest context = responseContext(request);
    if (!originAllowed(request)) {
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
        return ready(publicError(
            context, 403, QStringLiteral("AUTH_CSRF_REJECTED"),
            QStringLiteral("请求安全校验失败")));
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
        QString::fromLatin1(session.value), {}});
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
    if (!originAllowed(request)) {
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

QFuture<transport::HttpResponse> AuthenticationHttpApi::listProjects(
    const transport::HttpRequest &request)
{
    const transport::HttpRequest context = responseContext(request);
    const auto query = parseProjectDirectoryQuery(request);
    if (!query) {
        return ready(publicError(context, 400,
                                 QStringLiteral("PROJECT_QUERY_INVALID"),
                                 QStringLiteral("工程目录参数无效")));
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
    identity::ProjectDirectoryRequest list;
    list.rawToken = QString::fromLatin1(session.value);
    list.afterProjectId = query->afterProjectId;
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
        [context](identity::ProjectDirectoryResult result) {
            using Outcome = identity::ProjectDirectoryOutcome;
            switch (result.outcome) {
            case Outcome::Success: {
                if (result.projects.size() > 100)
                    return unavailableResponse(context, false);
                QJsonArray projects;
                for (const auto &project : result.projects)
                    projects.append(projectDirectoryJson(project));
                auto response = transport::HttpResponse::json(QJsonObject{
                    {QStringLiteral("schemaVersion"), QStringLiteral("1")},
                    {QStringLiteral("projects"), projects},
                    {QStringLiteral("nextAfterProjectId"),
                     result.nextAfterProjectId.isEmpty()
                         ? QJsonValue(QJsonValue::Null)
                         : QJsonValue(result.nextAfterProjectId)},
                });
                disableCaching(&response);
                return response;
            }
            case Outcome::InvalidRequest:
                return publicError(context, 400,
                                   QStringLiteral("PROJECT_QUERY_INVALID"),
                                   QStringLiteral("工程目录参数无效"));
            case Outcome::InvalidSession: {
                auto response = publicError(context, 401,
                    QStringLiteral("AUTH_SESSION_INVALID"),
                    QStringLiteral("登录会话无效或已过期"));
                addClearedCookies(&response);
                return response;
            }
            case Outcome::Forbidden:
                return publicError(context, 403,
                                   QStringLiteral("PROJECT_ACCESS_DENIED"),
                                   QStringLiteral("无权读取工程目录"));
            case Outcome::ServiceUnavailable:
                return unavailableResponse(context, false);
            }
            return unavailableResponse(context, false);
        });
}

}  // namespace powercommscada::app
