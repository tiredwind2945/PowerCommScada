#include "powercommscada/app/AuthenticationHttpApi.h"

#include "powercommscada/app/AuthenticationHttpMapping.h"
#include "powercommscada/identity/Authorization.h"
#include "powercommscada/project/PublicationPreparationWorker.h"
#include "powercommscada/project/DraftArtifactWorker.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QLoggingCategory>
#include <QRegularExpression>
#include <QUrlQuery>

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

std::optional<QPair<QString, QString>> parsePublicationTaskQuery(
    const transport::HttpRequest &request)
{
    if (!request.body.isEmpty() || request.query.size() > 420)
        return std::nullopt;
    const auto fields = QUrlQuery(request.query).queryItems(QUrl::FullyDecoded);
    if (fields.size() != 2) return std::nullopt;
    QString projectId;
    QString publicationId;
    for (const auto &field : fields) {
        if (field.first == QStringLiteral("projectId") && projectId.isEmpty())
            projectId = field.second;
        else if (field.first == QStringLiteral("publicationId")
                 && publicationId.isEmpty())
            publicationId = field.second;
        else
            return std::nullopt;
    }
    static const QRegularExpression idPattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    if (!idPattern.match(projectId).hasMatch()
        || !idPattern.match(publicationId).hasMatch()) return std::nullopt;
    return QPair<QString, QString>{projectId, publicationId};
}

struct PublicationSourceQuery
{
    QString projectId;
    QString revisionId;
    QString nodeId;
};

std::optional<PublicationSourceQuery> parsePublicationSourceQuery(
    const transport::HttpRequest &request)
{
    if (!request.body.isEmpty() || request.query.size() > 420)
        return std::nullopt;
    const auto fields = QUrlQuery(request.query).queryItems(QUrl::FullyDecoded);
    if (fields.size() != 3) return std::nullopt;
    PublicationSourceQuery result;
    for (const auto &field : fields) {
        if (field.first == QStringLiteral("projectId")
            && result.projectId.isEmpty()) result.projectId = field.second;
        else if (field.first == QStringLiteral("revisionId")
                 && result.revisionId.isEmpty()) result.revisionId = field.second;
        else if (field.first == QStringLiteral("nodeId")
                 && result.nodeId.isEmpty()) result.nodeId = field.second;
        else return std::nullopt;
    }
    static const QRegularExpression idPattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    if (!idPattern.match(result.projectId).hasMatch()
        || !idPattern.match(result.revisionId).hasMatch()
        || !idPattern.match(result.nodeId).hasMatch()) return std::nullopt;
    return result;
}

std::optional<project::DraftArtifactSaveRequest> parseDraftArtifactSave(
    const transport::HttpRequest &request, qsizetype maximumBodyBytes)
{
    if (!request.query.isEmpty() || !contentTypeIsJson(request)
        || request.body.isEmpty() || request.body.size() > maximumBodyBytes)
        return std::nullopt;
    QJsonParseError error{};
    const QJsonDocument document = QJsonDocument::fromJson(request.body, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject())
        return std::nullopt;
    const QJsonObject object = document.object();
    static const QSet<QString> allowed{
        QStringLiteral("schemaVersion"), QStringLiteral("projectId"),
        QStringLiteral("revisionId"), QStringLiteral("nodeId"),
        QStringLiteral("expectedRevisionRowVersion"),
        QStringLiteral("expectedArtifactRowVersion")};
    if (object.size() != allowed.size()
        || object.value(QStringLiteral("schemaVersion"))
            != QJsonValue(QStringLiteral("1"))) return std::nullopt;
    for (auto it = object.constBegin(); it != object.constEnd(); ++it)
        if (!allowed.contains(it.key())) return std::nullopt;
    static const QRegularExpression idPattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    static const QRegularExpression versionPattern(
        QStringLiteral("^(0|[1-9][0-9]*)$"));
    project::DraftArtifactSaveRequest result;
    const auto id = [&](QStringView key, QString *destination) {
        const QJsonValue value = object.value(key.toString());
        if (!value.isString() || !idPattern.match(value.toString()).hasMatch())
            return false;
        *destination = value.toString();
        return true;
    };
    const auto version = [&](QStringView key, quint64 *destination) {
        const QJsonValue value = object.value(key.toString());
        if (!value.isString()
            || !versionPattern.match(value.toString()).hasMatch()) return false;
        bool okay = false;
        *destination = value.toString().toULongLong(&okay);
        return okay;
    };
    if (!id(u"projectId", &result.projectId)
        || !id(u"revisionId", &result.revisionId)
        || !id(u"nodeId", &result.nodeId)
        || !version(u"expectedRevisionRowVersion",
                    &result.expectedRevisionRowVersion)
        || !version(u"expectedArtifactRowVersion",
                    &result.expectedArtifactRowVersion)
        || result.expectedRevisionRowVersion == 0) return std::nullopt;
    return result;
}

std::optional<project::DraftCreateRequest> parseDraftCreate(
    const transport::HttpRequest &request, qsizetype maximumBodyBytes)
{
    if (!request.query.isEmpty() || !contentTypeIsJson(request)
        || request.body.isEmpty() || request.body.size() > maximumBodyBytes)
        return std::nullopt;
    QJsonParseError error{};
    const QJsonDocument document = QJsonDocument::fromJson(request.body, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject())
        return std::nullopt;
    const QJsonObject object = document.object();
    static const QSet<QString> allowed{
        QStringLiteral("schemaVersion"), QStringLiteral("projectId"),
        QStringLiteral("revisionId"), QStringLiteral("expectedActiveRevisionId"),
        QStringLiteral("expectedProjectRowVersion"), QStringLiteral("changeNote")};
    if (object.size() != allowed.size()
        || object.value(QStringLiteral("schemaVersion"))
            != QJsonValue(QStringLiteral("1"))) return std::nullopt;
    for (auto it = object.constBegin(); it != object.constEnd(); ++it)
        if (!allowed.contains(it.key())) return std::nullopt;
    static const QRegularExpression idPattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    static const QRegularExpression versionPattern(
        QStringLiteral("^[1-9][0-9]*$"));
    project::DraftCreateRequest result;
    const auto id = [&](QStringView key, QString *destination) {
        const QJsonValue value = object.value(key.toString());
        if (!value.isString() || !idPattern.match(value.toString()).hasMatch())
            return false;
        *destination = value.toString();
        return true;
    };
    if (!id(u"projectId", &result.projectId)
        || !id(u"revisionId", &result.revisionId)) return std::nullopt;
    const QJsonValue baseline = object.value(QStringLiteral("expectedActiveRevisionId"));
    if (!baseline.isNull()
        && (!baseline.isString()
            || !idPattern.match(baseline.toString()).hasMatch())) return std::nullopt;
    result.expectedActiveRevisionId = baseline.toString();
    const QJsonValue version = object.value(QStringLiteral("expectedProjectRowVersion"));
    if (!version.isString()
        || !versionPattern.match(version.toString()).hasMatch()) return std::nullopt;
    bool okay = false;
    result.expectedProjectRowVersion = version.toString().toULongLong(&okay);
    if (!okay || !result.expectedProjectRowVersion) return std::nullopt;
    const QJsonValue note = object.value(QStringLiteral("changeNote"));
    if (!note.isString() || note.toString().size() > 500) return std::nullopt;
    result.changeNote = note.toString();
    return result;
}

std::optional<QPair<QString, QString>> parseDraftRevisionQuery(
    const transport::HttpRequest &request)
{
    if (!request.body.isEmpty() || request.query.size() > 420)
        return std::nullopt;
    const auto fields = QUrlQuery(request.query).queryItems(QUrl::FullyDecoded);
    if (fields.size() != 2) return std::nullopt;
    QString projectId;
    QString revisionId;
    for (const auto &field : fields) {
        if (field.first == QStringLiteral("projectId") && projectId.isEmpty())
            projectId = field.second;
        else if (field.first == QStringLiteral("revisionId")
                 && revisionId.isEmpty()) revisionId = field.second;
        else return std::nullopt;
    }
    static const QRegularExpression idPattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    if (!idPattern.match(projectId).hasMatch()
        || !idPattern.match(revisionId).hasMatch()) return std::nullopt;
    return QPair<QString, QString>{projectId, revisionId};
}

transport::HttpResponse draftRevisionResponse(
    const project::ProjectRevision &draft, int status = 200)
{
    auto response = transport::HttpResponse::json(QJsonObject{
        {QStringLiteral("schemaVersion"), QStringLiteral("1")},
        {QStringLiteral("projectId"), draft.projectId},
        {QStringLiteral("revisionId"), draft.revisionId},
        {QStringLiteral("basedOnRevisionId"),
         draft.basedOnRevisionId.isEmpty()
            ? QJsonValue(QJsonValue::Null) : QJsonValue(draft.basedOnRevisionId)},
        {QStringLiteral("revisionNumber"), QString::number(draft.revisionNumber)},
        {QStringLiteral("rowVersion"), QString::number(draft.rowVersion)},
        {QStringLiteral("status"), QStringLiteral("draft")}}, status);
    disableCaching(&response);
    return response;
}

std::optional<project::DraftChannelCreateRequest> parseDraftChannelCreate(
    const transport::HttpRequest &request, qsizetype maximumBodyBytes)
{
    if (!request.query.isEmpty() || !contentTypeIsJson(request)
        || request.body.isEmpty() || request.body.size() > maximumBodyBytes)
        return std::nullopt;
    QJsonParseError error{};
    const auto document = QJsonDocument::fromJson(request.body, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject())
        return std::nullopt;
    const QJsonObject object = document.object();
    static const QSet<QString> allowed{
        QStringLiteral("schemaVersion"), QStringLiteral("projectId"),
        QStringLiteral("revisionId"), QStringLiteral("channelId"),
        QStringLiteral("nodeId"), QStringLiteral("expectedRevisionRowVersion"),
        QStringLiteral("enabled"), QStringLiteral("iec104Client")};
    if (object.size() != allowed.size()
        || object.value(QStringLiteral("schemaVersion"))
            != QJsonValue(QStringLiteral("1")))
        return std::nullopt;
    for (auto it = object.constBegin(); it != object.constEnd(); ++it)
        if (!allowed.contains(it.key())) return std::nullopt;
    static const QRegularExpression versionPattern(QStringLiteral("^[1-9][0-9]*$"));
    const auto version = object.value(QStringLiteral("expectedRevisionRowVersion"));
    if (!version.isString() || !versionPattern.match(version.toString()).hasMatch()
        || !object.value(QStringLiteral("enabled")).isBool()
        || !object.value(QStringLiteral("iec104Client")).isObject())
        return std::nullopt;
    bool okay = false;
    project::DraftChannelCreateRequest result;
    result.expectedRevisionRowVersion = version.toString().toULongLong(&okay);
    if (!okay || !result.expectedRevisionRowVersion) return std::nullopt;
    auto &channel = result.channel;
    for (const auto &key : {QStringLiteral("projectId"),
                            QStringLiteral("revisionId"),
                            QStringLiteral("channelId"),
                            QStringLiteral("nodeId")})
        if (!object.value(key).isString()) return std::nullopt;
    channel.projectId = object.value(QStringLiteral("projectId")).toString();
    channel.revisionId = object.value(QStringLiteral("revisionId")).toString();
    channel.channelId = object.value(QStringLiteral("channelId")).toString();
    channel.nodeId = object.value(QStringLiteral("nodeId")).toString();
    channel.role = project::ChannelRole::Acquisition;
    channel.protocolId = QStringLiteral("iec104");
    channel.enabled = object.value(QStringLiteral("enabled")).toBool();
    project::Iec104ClientSettings settings;
    if (!project::decodeIec104ClientSettings(
            QJsonDocument(object.value(QStringLiteral("iec104Client")).toObject())
                .toJson(QJsonDocument::Compact), &settings))
        return std::nullopt;
    channel.iec104Client = std::move(settings);
    if (!project::validateChannel(channel)) return std::nullopt;
    return result;
}

std::optional<QPair<QString, QStringList>> parseDraftChannelQuery(
    const transport::HttpRequest &request)
{
    if (!request.body.isEmpty() || request.query.size() > 420)
        return std::nullopt;
    const auto fields = QUrlQuery(request.query).queryItems(QUrl::FullyDecoded);
    if (fields.size() != 3) return std::nullopt;
    QString projectId;
    QString revisionId;
    QString channelId;
    for (const auto &field : fields) {
        if (field.first == QStringLiteral("projectId") && projectId.isEmpty())
            projectId = field.second;
        else if (field.first == QStringLiteral("revisionId")
                 && revisionId.isEmpty()) revisionId = field.second;
        else if (field.first == QStringLiteral("channelId")
                 && channelId.isEmpty()) channelId = field.second;
        else return std::nullopt;
    }
    static const QRegularExpression idPattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    if (!idPattern.match(projectId).hasMatch()
        || !idPattern.match(revisionId).hasMatch()
        || !idPattern.match(channelId).hasMatch()) return std::nullopt;
    return QPair<QString, QStringList>{projectId, {revisionId, channelId}};
}

transport::HttpResponse draftChannelResponse(
    const project::Channel &channel, int status = 200)
{
    auto response = transport::HttpResponse::json(QJsonObject{
        {QStringLiteral("schemaVersion"), QStringLiteral("1")},
        {QStringLiteral("projectId"), channel.projectId},
        {QStringLiteral("revisionId"), channel.revisionId},
        {QStringLiteral("channelId"), channel.channelId},
        {QStringLiteral("nodeId"), channel.nodeId},
        {QStringLiteral("role"), project::channelRoleName(channel.role)},
        {QStringLiteral("protocolId"), channel.protocolId},
        {QStringLiteral("enabled"), channel.enabled},
        {QStringLiteral("rowVersion"), QString::number(channel.rowVersion)},
        {QStringLiteral("iec104Client"),
         QJsonDocument::fromJson(project::encodeIec104ClientSettings(
             *channel.iec104Client)).object()}}, status);
    disableCaching(&response);
    return response;
}

std::optional<project::DraftPointCreateRequest> parseDraftPointCreate(
    const transport::HttpRequest &request, qsizetype maximumBodyBytes)
{
    if (!request.query.isEmpty() || !contentTypeIsJson(request)
        || request.body.isEmpty() || request.body.size() > maximumBodyBytes)
        return std::nullopt;
    QJsonParseError error{};
    const auto document = QJsonDocument::fromJson(request.body, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject())
        return std::nullopt;
    const QJsonObject object = document.object();
    static const QSet<QString> allowed{
        QStringLiteral("schemaVersion"), QStringLiteral("projectId"),
        QStringLiteral("revisionId"), QStringLiteral("pointId"),
        QStringLiteral("type"), QStringLiteral("name"), QStringLiteral("unit"),
        QStringLiteral("expectedRevisionRowVersion"),
        QStringLiteral("iec104Inputs"), QStringLiteral("historyPolicy")};
    if (object.size() != allowed.size()
        || object.value(QStringLiteral("schemaVersion"))
            != QJsonValue(QStringLiteral("1"))) return std::nullopt;
    for (auto it = object.constBegin(); it != object.constEnd(); ++it)
        if (!allowed.contains(it.key())) return std::nullopt;
    const auto version = object.value(QStringLiteral("expectedRevisionRowVersion"));
    static const QRegularExpression versionPattern(QStringLiteral("^[1-9][0-9]*$"));
    if (!version.isString() || !versionPattern.match(version.toString()).hasMatch()
        || !object.value(QStringLiteral("iec104Inputs")).isArray())
        return std::nullopt;
    bool okay = false;
    project::DraftPointCreateRequest result;
    result.expectedRevisionRowVersion = version.toString().toULongLong(&okay);
    if (!okay || !result.expectedRevisionRowVersion) return std::nullopt;
    auto &point = result.point;
    for (const auto &key : {QStringLiteral("projectId"),
                            QStringLiteral("revisionId"),
                            QStringLiteral("pointId"), QStringLiteral("type"),
                            QStringLiteral("name"), QStringLiteral("unit")})
        if (!object.value(key).isString()) return std::nullopt;
    point.projectId = object.value(QStringLiteral("projectId")).toString();
    point.revisionId = object.value(QStringLiteral("revisionId")).toString();
    point.pointId = object.value(QStringLiteral("pointId")).toString();
    point.name = object.value(QStringLiteral("name")).toString();
    point.unit = object.value(QStringLiteral("unit")).toString();
    if (!project::parseLogicalPointType(
            object.value(QStringLiteral("type")).toString(), &point.type)
        || (point.type != project::LogicalPointType::SinglePoint
            && point.type != project::LogicalPointType::DoublePoint
            && point.type != project::LogicalPointType::Analog))
        return std::nullopt;
    const auto inputs = object.value(QStringLiteral("iec104Inputs")).toArray();
    if (inputs.isEmpty() || !project::decodeIec104InputBindings(
            QJsonDocument(inputs).toJson(QJsonDocument::Compact),
            &point.iec104Inputs)) return std::nullopt;
    const auto policy = object.value(QStringLiteral("historyPolicy"));
    if (policy.isObject()) {
        history::HistoryRecordPolicy parsed;
        if (!project::decodeHistoryRecordPolicy(
                QJsonDocument(policy.toObject()).toJson(QJsonDocument::Compact),
                &parsed)) return std::nullopt;
        point.historyPolicy = parsed;
    } else if (!policy.isNull()) {
        return std::nullopt;
    }
    if (!project::validateLogicalPoint(point)) return std::nullopt;
    return result;
}

std::optional<QPair<QString, QStringList>> parseDraftPointQuery(
    const transport::HttpRequest &request)
{
    if (!request.body.isEmpty() || request.query.size() > 420)
        return std::nullopt;
    const auto fields = QUrlQuery(request.query).queryItems(QUrl::FullyDecoded);
    if (fields.size() != 3) return std::nullopt;
    QString projectId;
    QString revisionId;
    QString pointId;
    for (const auto &field : fields) {
        if (field.first == QStringLiteral("projectId") && projectId.isEmpty())
            projectId = field.second;
        else if (field.first == QStringLiteral("revisionId")
                 && revisionId.isEmpty()) revisionId = field.second;
        else if (field.first == QStringLiteral("pointId")
                 && pointId.isEmpty()) pointId = field.second;
        else return std::nullopt;
    }
    static const QRegularExpression idPattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    if (!idPattern.match(projectId).hasMatch()
        || !idPattern.match(revisionId).hasMatch()
        || !idPattern.match(pointId).hasMatch()) return std::nullopt;
    return QPair<QString, QStringList>{projectId, {revisionId, pointId}};
}

transport::HttpResponse draftPointResponse(
    const project::LogicalPoint &point, int status = 200)
{
    auto response = transport::HttpResponse::json(QJsonObject{
        {QStringLiteral("schemaVersion"), QStringLiteral("1")},
        {QStringLiteral("projectId"), point.projectId},
        {QStringLiteral("revisionId"), point.revisionId},
        {QStringLiteral("pointId"), point.pointId},
        {QStringLiteral("type"), project::logicalPointTypeName(point.type)},
        {QStringLiteral("name"), point.name},
        {QStringLiteral("unit"), point.unit},
        {QStringLiteral("iec104Inputs"), QJsonDocument::fromJson(
            project::encodeIec104InputBindings(point.iec104Inputs)).array()},
        {QStringLiteral("historyPolicy"), point.historyPolicy
            ? QJsonValue(QJsonDocument::fromJson(
                project::encodeHistoryRecordPolicy(*point.historyPolicy)).object())
            : QJsonValue::Null},
        {QStringLiteral("rowVersion"), QString::number(point.rowVersion)}}, status);
    disableCaching(&response);
    return response;
}

std::optional<project::PublicationTaskCreationRequest> parsePublicationTaskCreate(
    const transport::HttpRequest &request, qsizetype maximumBodyBytes)
{
    if (!request.query.isEmpty() || !contentTypeIsJson(request)
        || request.body.isEmpty() || request.body.size() > maximumBodyBytes)
        return std::nullopt;
    QJsonParseError error{};
    const QJsonDocument document = QJsonDocument::fromJson(request.body, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject())
        return std::nullopt;
    const QJsonObject object = document.object();
    static const QSet<QString> allowed{
        QStringLiteral("schemaVersion"), QStringLiteral("publicationId"),
        QStringLiteral("projectId"), QStringLiteral("revisionId"),
        QStringLiteral("nodeId"), QStringLiteral("sourceRowVersion"),
        QStringLiteral("artifactRowVersion"),
        QStringLiteral("expectedActualRevision")};
    if (object.size() != allowed.size()) return std::nullopt;
    for (auto it = object.constBegin(); it != object.constEnd(); ++it)
        if (!allowed.contains(it.key())) return std::nullopt;
    static const QRegularExpression idPattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    static const QRegularExpression versionPattern(
        QStringLiteral("^[1-9][0-9]*$"));
    if (object.value(QStringLiteral("schemaVersion"))
            != QJsonValue(QStringLiteral("1")))
        return std::nullopt;
    project::PublicationTaskCreationRequest result;
    const auto id = [&](QStringView key, QString *destination) {
        const QJsonValue value = object.value(key.toString());
        if (!value.isString() || !idPattern.match(value.toString()).hasMatch())
            return false;
        *destination = value.toString();
        return true;
    };
    if (!id(u"publicationId", &result.publicationId)
        || !id(u"projectId", &result.projectId)
        || !id(u"revisionId", &result.revisionId)
        || !id(u"nodeId", &result.nodeId)) return std::nullopt;
    const auto version = [&](QStringView key, quint64 *destination) {
        const QJsonValue value = object.value(key.toString());
        if (!value.isString()
            || !versionPattern.match(value.toString()).hasMatch())
            return false;
        bool okay = false;
        *destination = value.toString().toULongLong(&okay);
        return okay && *destination > 0;
    };
    if (!version(u"sourceRowVersion", &result.sourceRowVersion)
        || !version(u"artifactRowVersion", &result.artifactRowVersion))
        return std::nullopt;
    const QJsonValue baseline = object.value(QStringLiteral("expectedActualRevision"));
    if (!baseline.isNull()
        && (!baseline.isString()
            || !idPattern.match(baseline.toString()).hasMatch()))
        return std::nullopt;
    result.expectedActualRevision = baseline.toString();
    return result;
}

struct PublicationDispatchRequest
{
    QString projectId;
    QString publicationId;
    QString nodeId;
};

std::optional<PublicationDispatchRequest> parsePublicationDispatch(
    const transport::HttpRequest &request, qsizetype maximumBodyBytes)
{
    if (!request.query.isEmpty() || !contentTypeIsJson(request)
        || request.body.isEmpty() || request.body.size() > maximumBodyBytes)
        return std::nullopt;
    QJsonParseError error{};
    const QJsonDocument document = QJsonDocument::fromJson(request.body, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject())
        return std::nullopt;
    const QJsonObject object = document.object();
    static const QSet<QString> allowed{
        QStringLiteral("schemaVersion"), QStringLiteral("projectId"),
        QStringLiteral("publicationId"), QStringLiteral("nodeId")};
    if (object.size() != allowed.size()
        || object.value(QStringLiteral("schemaVersion"))
            != QJsonValue(QStringLiteral("1"))) return std::nullopt;
    for (auto it = object.constBegin(); it != object.constEnd(); ++it)
        if (!allowed.contains(it.key())) return std::nullopt;
    static const QRegularExpression idPattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    PublicationDispatchRequest result;
    const auto id = [&](QStringView key, QString *destination) {
        const QJsonValue value = object.value(key.toString());
        if (!value.isString() || !idPattern.match(value.toString()).hasMatch())
            return false;
        *destination = value.toString();
        return true;
    };
    if (!id(u"projectId", &result.projectId)
        || !id(u"publicationId", &result.publicationId)
        || !id(u"nodeId", &result.nodeId)) return std::nullopt;
    return result;
}

transport::HttpResponse publicationTaskResponse(
    const project::PublicationTask &task, int status = 200)
{
    auto response = transport::HttpResponse::json(QJsonObject{
        {QStringLiteral("schemaVersion"), QStringLiteral("1")},
        {QStringLiteral("projectId"), task.projectId},
        {QStringLiteral("publicationId"), task.publicationId},
        {QStringLiteral("revisionId"), task.revisionId},
        {QStringLiteral("nodeId"), task.nodeId},
        {QStringLiteral("expectedActualRevision"),
         task.expectedActualRevision.isEmpty()
             ? QJsonValue(QJsonValue::Null)
             : QJsonValue(task.expectedActualRevision)},
        {QStringLiteral("status"),
         project::publicationTaskStatusName(task.status)},
        {QStringLiteral("rowVersion"), QString::number(task.rowVersion)},
        {QStringLiteral("createdAt"),
         task.createdAtUtc.toString(Qt::ISODateWithMs)},
        {QStringLiteral("updatedAt"),
         task.updatedAtUtc.toString(Qt::ISODateWithMs)},
    }, status);
    disableCaching(&response);
    return response;
}

}  // namespace

AuthenticationHttpApi::AuthenticationHttpApi(
    identity::BoundedAuthenticationWorker &worker,
    AuthenticationHttpPolicy policy, TrustedRequestSource source,
    project::BoundedPublicationPreparationWorker *publications,
    PublicationDispatchStarter dispatch,
    project::BoundedDraftArtifactWorker *draftArtifacts)
    : m_worker(worker)
    , m_policy(std::move(policy))
    , m_source(std::move(source))
    , m_publications(publications)
    , m_dispatch(std::move(dispatch))
    , m_draftArtifacts(draftArtifacts)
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

QFuture<transport::HttpResponse> AuthenticationHttpApi::publicationTask(
    const transport::HttpRequest &request)
{
    const transport::HttpRequest context = responseContext(request);
    const auto query = parsePublicationTaskQuery(request);
    if (!query)
        return ready(publicError(context, 400,
            QStringLiteral("PUBLICATION_QUERY_INVALID"),
            QStringLiteral("发布任务查询参数无效")));
    CookieResult session = cookie(request, kSessionCookieName);
    if (session.state != CookieState::Found || !canonicalToken(session.value)) {
        wipe(session.value);
        auto response = publicError(context, 401,
            QStringLiteral("AUTH_SESSION_INVALID"),
            QStringLiteral("登录会话无效或已过期"));
        addClearedCookies(&response);
        return ready(std::move(response));
    }
    auto current = m_worker.submit(identity::CurrentSessionRequest{
        QString::fromLatin1(session.value), {}, false});
    wipe(session.value);
    if (!current.accepted())
        return ready(unavailableResponse(context,
            current.status == identity::AuthenticationSubmitStatus::CapacityExceeded));
    auto *publications = m_publications;
    return current.result.then(QtFuture::Launch::Sync,
        [context, query = *query, publications](identity::CurrentSessionResult result)
            -> QFuture<transport::HttpResponse> {
            if (result.outcome == identity::CurrentSessionOutcome::InvalidSession) {
                auto response = publicError(context, 401,
                    QStringLiteral("AUTH_SESSION_INVALID"),
                    QStringLiteral("登录会话无效或已过期"));
                addClearedCookies(&response);
                return ready(std::move(response));
            }
            if (!result.succeeded() || !result.evaluatedAtUtc.isValid()
                || result.evaluatedAtUtc.timeSpec() != Qt::UTC)
                return ready(unavailableResponse(context, false));
            const auto &session = *result.success;
            identity::ResourceContext resource;
            resource.projectId = query.first;
            if (session.authorization.authzVersion == 0
                || session.authorization.authzVersion != session.user.authzVersion
                || identity::SessionTokenService{}.evaluate(
                    session.session, session.user, result.evaluatedAtUtc)
                       != identity::SessionState::Active
                || !identity::AuthorizationEvaluator{}.allows(
                    session.user.userId, session.authorization.bindings,
                    QStringLiteral("project.publish"), resource,
                    result.evaluatedAtUtc))
                return ready(publicError(context, 403,
                    QStringLiteral("PUBLICATION_ACCESS_DENIED"),
                    QStringLiteral("无权读取该工程发布任务")));
            if (!publications)
                return ready(unavailableResponse(context, false));
            auto lookup = publications->submitFind(query.second);
            if (!lookup.accepted())
                return ready(unavailableResponse(context,
                    lookup.status == project::PublicationPreparationSubmitStatus::CapacityExceeded));
            return lookup.result.then(QtFuture::Launch::Sync,
                [context, projectId = query.first](
                    persistence::DbResult<std::optional<project::PublicationTask>> stored) {
                    if (!stored) {
                        if (stored.error().code == persistence::DbErrorCode::NotFound)
                            return publicError(context, 404,
                                QStringLiteral("PUBLICATION_TASK_NOT_FOUND"),
                                QStringLiteral("发布任务不存在"));
                        return unavailableResponse(context, false);
                    }
                    if (!stored.value() || stored.value()->projectId != projectId)
                        return publicError(context, 404,
                            QStringLiteral("PUBLICATION_TASK_NOT_FOUND"),
                            QStringLiteral("发布任务不存在"));
                    const auto &task = *stored.value();
                    if (!project::validatePublicationTask(task))
                        return unavailableResponse(context, false);
                    return publicationTaskResponse(task);
                });
        }).unwrap();
}

QFuture<transport::HttpResponse> AuthenticationHttpApi::createDraftRevision(
    const transport::HttpRequest &request)
{
    const auto context = responseContext(request);
    if (!originAllowed(request))
        return ready(publicError(context, 403,
            QStringLiteral("AUTH_ORIGIN_REJECTED"),
            QStringLiteral("请求来源不受信任")));
    CookieResult session = cookie(request, kSessionCookieName);
    QByteArray csrfHeader = request.headers.value(
        QStringLiteral("x-csrf-token")).toLatin1();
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
    const auto parsed = parseDraftCreate(request, m_policy.maximumLoginBodyBytes);
    if (!parsed) {
        wipe(session.value);
        return ready(publicError(context, 400,
            QStringLiteral("DRAFT_CREATE_INVALID"),
            QStringLiteral("草稿创建参数无效")));
    }
    auto current = m_worker.submit(identity::CurrentSessionRequest{
        QString::fromLatin1(session.value), {}, false});
    wipe(session.value);
    if (!current.accepted())
        return ready(unavailableResponse(context,
            current.status == identity::AuthenticationSubmitStatus::CapacityExceeded));
    auto *drafts = m_draftArtifacts;
    return current.result.then(QtFuture::Launch::Sync,
        [context, requestData = *parsed, drafts](identity::CurrentSessionResult result)
            -> QFuture<transport::HttpResponse> {
            if (result.outcome == identity::CurrentSessionOutcome::InvalidSession) {
                auto response = publicError(context, 401,
                    QStringLiteral("AUTH_SESSION_INVALID"),
                    QStringLiteral("登录会话无效或已过期"));
                addClearedCookies(&response);
                return ready(std::move(response));
            }
            if (!result.succeeded() || !drafts)
                return ready(unavailableResponse(context, false));
            auto created = drafts->submitCreateDraft(requestData, std::move(result));
            if (!created.accepted())
                return ready(unavailableResponse(context,
                    created.status == project::DraftArtifactSubmitStatus::CapacityExceeded));
            return created.result.then(QtFuture::Launch::Sync,
                [context, requestData](
                    persistence::DbResult<project::ProjectRevision> stored) {
                    if (!stored) {
                        switch (stored.error().code) {
                        case persistence::DbErrorCode::PermissionDenied:
                            return publicError(context, 403,
                                QStringLiteral("DRAFT_ACCESS_DENIED"),
                                QStringLiteral("无权创建该工程草稿"));
                        case persistence::DbErrorCode::NotFound:
                            return publicError(context, 404,
                                QStringLiteral("PROJECT_NOT_FOUND"),
                                QStringLiteral("工程不存在"));
                        case persistence::DbErrorCode::Conflict:
                            return publicError(context, 409,
                                QStringLiteral("DRAFT_BASELINE_CONFLICT"),
                                QStringLiteral("工程版本、基线或修订 ID 已变化"));
                        case persistence::DbErrorCode::InvalidData:
                            return publicError(context, 400,
                                QStringLiteral("DRAFT_CREATE_INVALID"),
                                QStringLiteral("草稿创建参数无效"));
                        case persistence::DbErrorCode::CommitResultUnknown:
                            return publicError(context, 503,
                                QStringLiteral("DRAFT_CREATE_RESULT_UNKNOWN"),
                                QStringLiteral("创建结果未知，请按修订 ID 查询"), true);
                        default:
                            return unavailableResponse(context, false);
                        }
                    }
                    const auto &draft = stored.value();
                    if (draft.projectId != requestData.projectId
                        || draft.revisionId != requestData.revisionId
                        || draft.basedOnRevisionId
                            != requestData.expectedActiveRevisionId
                        || draft.status != project::ProjectRevisionStatus::Draft
                        || !draft.rowVersion || !draft.revisionNumber)
                        return unavailableResponse(context, false);
                    return draftRevisionResponse(draft, 201);
                });
        }).unwrap();
}

QFuture<transport::HttpResponse> AuthenticationHttpApi::draftRevision(
    const transport::HttpRequest &request)
{
    return draftRevisionWithAccess(request, false);
}

QFuture<transport::HttpResponse> AuthenticationHttpApi::draftChannelRevision(
    const transport::HttpRequest &request)
{
    return draftRevisionWithAccess(request, true);
}

QFuture<transport::HttpResponse> AuthenticationHttpApi::draftPointRevision(
    const transport::HttpRequest &request)
{
    return draftRevisionWithAccess(request, false, true);
}

QFuture<transport::HttpResponse> AuthenticationHttpApi::draftRevisionWithAccess(
    const transport::HttpRequest &request, bool channelAccess, bool pointAccess)
{
    const auto context = responseContext(request);
    const auto query = parseDraftRevisionQuery(request);
    if (!query)
        return ready(publicError(context, 400,
            QStringLiteral("DRAFT_QUERY_INVALID"),
            QStringLiteral("草稿修订查询参数无效")));
    CookieResult session = cookie(request, kSessionCookieName);
    if (session.state != CookieState::Found || !canonicalToken(session.value)) {
        wipe(session.value);
        auto response = publicError(context, 401,
            QStringLiteral("AUTH_SESSION_INVALID"),
            QStringLiteral("登录会话无效或已过期"));
        addClearedCookies(&response);
        return ready(std::move(response));
    }
    auto current = m_worker.submit(identity::CurrentSessionRequest{
        QString::fromLatin1(session.value), {}, false});
    wipe(session.value);
    if (!current.accepted())
        return ready(unavailableResponse(context,
            current.status == identity::AuthenticationSubmitStatus::CapacityExceeded));
    auto *drafts = m_draftArtifacts;
    return current.result.then(QtFuture::Launch::Sync,
        [context, query = *query, drafts, channelAccess, pointAccess]
            (identity::CurrentSessionResult result)
            -> QFuture<transport::HttpResponse> {
            if (result.outcome == identity::CurrentSessionOutcome::InvalidSession) {
                auto response = publicError(context, 401,
                    QStringLiteral("AUTH_SESSION_INVALID"),
                    QStringLiteral("登录会话无效或已过期"));
                addClearedCookies(&response);
                return ready(std::move(response));
            }
            if (!result.succeeded() || !drafts)
                return ready(unavailableResponse(context, false));
            auto found = drafts->submitFindDraft(
                query.first, query.second, std::move(result),
                pointAccess ? project::DraftReadScope::PointEdit
                    : channelAccess ? project::DraftReadScope::ChannelEdit
                        : project::DraftReadScope::ProjectEdit);
            if (!found.accepted())
                return ready(unavailableResponse(context,
                    found.status == project::DraftArtifactSubmitStatus::CapacityExceeded));
            return found.result.then(QtFuture::Launch::Sync,
                [context](persistence::DbResult<
                    std::optional<project::ProjectRevision>> stored) {
                    if (!stored) {
                        if (stored.error().code == persistence::DbErrorCode::PermissionDenied)
                            return publicError(context, 403,
                                QStringLiteral("DRAFT_ACCESS_DENIED"),
                                QStringLiteral("无权读取该工程草稿"));
                        return unavailableResponse(context, false);
                    }
                    if (!stored.value())
                        return publicError(context, 404,
                            QStringLiteral("DRAFT_REVISION_NOT_FOUND"),
                            QStringLiteral("草稿修订不存在"));
                    const auto &draft = *stored.value();
                    if (!draft.rowVersion || !draft.revisionNumber)
                        return unavailableResponse(context, false);
                    return draftRevisionResponse(draft);
                });
        }).unwrap();
}

QFuture<transport::HttpResponse> AuthenticationHttpApi::createDraftChannel(
    const transport::HttpRequest &request)
{
    const auto context = responseContext(request);
    if (!originAllowed(request))
        return ready(publicError(context, 403,
            QStringLiteral("AUTH_ORIGIN_REJECTED"),
            QStringLiteral("请求来源不受信任")));
    CookieResult session = cookie(request, kSessionCookieName);
    QByteArray csrfHeader = request.headers.value(
        QStringLiteral("x-csrf-token")).toLatin1();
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
    const auto parsed = parseDraftChannelCreate(request,
                                                m_policy.maximumLoginBodyBytes);
    if (!parsed) {
        wipe(session.value);
        return ready(publicError(context, 400,
            QStringLiteral("DRAFT_CHANNEL_INVALID"),
            QStringLiteral("草稿通道参数无效")));
    }
    auto current = m_worker.submit(identity::CurrentSessionRequest{
        QString::fromLatin1(session.value), {}, false});
    wipe(session.value);
    if (!current.accepted())
        return ready(unavailableResponse(context,
            current.status == identity::AuthenticationSubmitStatus::CapacityExceeded));
    auto *drafts = m_draftArtifacts;
    return current.result.then(QtFuture::Launch::Sync,
        [context, requestData = *parsed, drafts](identity::CurrentSessionResult result)
            -> QFuture<transport::HttpResponse> {
            if (result.outcome == identity::CurrentSessionOutcome::InvalidSession) {
                auto response = publicError(context, 401,
                    QStringLiteral("AUTH_SESSION_INVALID"),
                    QStringLiteral("登录会话无效或已过期"));
                addClearedCookies(&response);
                return ready(std::move(response));
            }
            if (!result.succeeded() || !drafts)
                return ready(unavailableResponse(context, false));
            auto created = drafts->submitCreateChannel(requestData, std::move(result));
            if (!created.accepted())
                return ready(unavailableResponse(context,
                    created.status == project::DraftArtifactSubmitStatus::CapacityExceeded));
            return created.result.then(QtFuture::Launch::Sync,
                [context, requestData](persistence::DbResult<project::Channel> stored) {
                    if (!stored) {
                        switch (stored.error().code) {
                        case persistence::DbErrorCode::PermissionDenied:
                            return publicError(context, 403,
                                QStringLiteral("DRAFT_CHANNEL_ACCESS_DENIED"),
                                QStringLiteral("无权编辑该工程通道"));
                        case persistence::DbErrorCode::NotFound:
                            return publicError(context, 404,
                                QStringLiteral("DRAFT_REVISION_NOT_FOUND"),
                                QStringLiteral("草稿修订不存在"));
                        case persistence::DbErrorCode::Conflict:
                            return publicError(context, 409,
                                QStringLiteral("DRAFT_CHANNEL_CONFLICT"),
                                QStringLiteral("草稿版本或通道 ID 已变化"));
                        case persistence::DbErrorCode::InvalidData:
                            return publicError(context, 400,
                                QStringLiteral("DRAFT_CHANNEL_INVALID"),
                                QStringLiteral("草稿通道参数无效"));
                        case persistence::DbErrorCode::CommitResultUnknown:
                            return publicError(context, 503,
                                QStringLiteral("DRAFT_CHANNEL_RESULT_UNKNOWN"),
                                QStringLiteral("创建结果未知，请按通道 ID 核验"), true);
                        default:
                            return unavailableResponse(context, false);
                        }
                    }
                    const auto &channel = stored.value();
                    if (channel.projectId != requestData.channel.projectId
                        || channel.revisionId != requestData.channel.revisionId
                        || channel.channelId != requestData.channel.channelId
                        || !channel.iec104Client || !channel.rowVersion)
                        return unavailableResponse(context, false);
                    return draftChannelResponse(channel, 201);
                });
        }).unwrap();
}

QFuture<transport::HttpResponse> AuthenticationHttpApi::draftChannel(
    const transport::HttpRequest &request)
{
    const auto context = responseContext(request);
    const auto query = parseDraftChannelQuery(request);
    if (!query)
        return ready(publicError(context, 400,
            QStringLiteral("DRAFT_CHANNEL_QUERY_INVALID"),
            QStringLiteral("草稿通道查询参数无效")));
    CookieResult session = cookie(request, kSessionCookieName);
    if (session.state != CookieState::Found || !canonicalToken(session.value)) {
        wipe(session.value);
        auto response = publicError(context, 401,
            QStringLiteral("AUTH_SESSION_INVALID"),
            QStringLiteral("登录会话无效或已过期"));
        addClearedCookies(&response);
        return ready(std::move(response));
    }
    auto current = m_worker.submit(identity::CurrentSessionRequest{
        QString::fromLatin1(session.value), {}, false});
    wipe(session.value);
    if (!current.accepted())
        return ready(unavailableResponse(context,
            current.status == identity::AuthenticationSubmitStatus::CapacityExceeded));
    auto *drafts = m_draftArtifacts;
    return current.result.then(QtFuture::Launch::Sync,
        [context, query = *query, drafts](identity::CurrentSessionResult result)
            -> QFuture<transport::HttpResponse> {
            if (result.outcome == identity::CurrentSessionOutcome::InvalidSession) {
                auto response = publicError(context, 401,
                    QStringLiteral("AUTH_SESSION_INVALID"),
                    QStringLiteral("登录会话无效或已过期"));
                addClearedCookies(&response);
                return ready(std::move(response));
            }
            if (!result.succeeded() || !drafts)
                return ready(unavailableResponse(context, false));
            auto found = drafts->submitFindChannel(query.first,
                query.second.at(0), query.second.at(1), std::move(result));
            if (!found.accepted())
                return ready(unavailableResponse(context,
                    found.status == project::DraftArtifactSubmitStatus::CapacityExceeded));
            return found.result.then(QtFuture::Launch::Sync,
                [context](persistence::DbResult<std::optional<project::Channel>> stored) {
                    if (!stored) {
                        if (stored.error().code == persistence::DbErrorCode::PermissionDenied)
                            return publicError(context, 403,
                                QStringLiteral("DRAFT_CHANNEL_ACCESS_DENIED"),
                                QStringLiteral("无权读取该工程通道"));
                        return unavailableResponse(context, false);
                    }
                    if (!stored.value())
                        return publicError(context, 404,
                            QStringLiteral("DRAFT_CHANNEL_NOT_FOUND"),
                            QStringLiteral("草稿通道不存在"));
                    const auto &channel = *stored.value();
                    if (!channel.iec104Client || channel.protocolId != u"iec104")
                        return publicError(context, 409,
                            QStringLiteral("DRAFT_CHANNEL_UNSUPPORTED"),
                            QStringLiteral("该通道协议暂不支持在此入口读取"));
                    return draftChannelResponse(channel);
                });
        }).unwrap();
}

QFuture<transport::HttpResponse> AuthenticationHttpApi::createDraftPoint(
    const transport::HttpRequest &request)
{
    const auto context = responseContext(request);
    if (!originAllowed(request))
        return ready(publicError(context, 403,
            QStringLiteral("AUTH_ORIGIN_REJECTED"),
            QStringLiteral("请求来源不受信任")));
    CookieResult session = cookie(request, kSessionCookieName);
    QByteArray csrfHeader = request.headers.value(
        QStringLiteral("x-csrf-token")).toLatin1();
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
    const auto parsed = parseDraftPointCreate(request,
                                              m_policy.maximumLoginBodyBytes);
    if (!parsed) {
        wipe(session.value);
        return ready(publicError(context, 400,
            QStringLiteral("DRAFT_POINT_INVALID"),
            QStringLiteral("草稿逻辑点参数无效")));
    }
    auto current = m_worker.submit(identity::CurrentSessionRequest{
        QString::fromLatin1(session.value), {}, false});
    wipe(session.value);
    if (!current.accepted())
        return ready(unavailableResponse(context,
            current.status == identity::AuthenticationSubmitStatus::CapacityExceeded));
    auto *drafts = m_draftArtifacts;
    return current.result.then(QtFuture::Launch::Sync,
        [context, requestData = *parsed, drafts](identity::CurrentSessionResult result)
            -> QFuture<transport::HttpResponse> {
            if (result.outcome == identity::CurrentSessionOutcome::InvalidSession) {
                auto response = publicError(context, 401,
                    QStringLiteral("AUTH_SESSION_INVALID"),
                    QStringLiteral("登录会话无效或已过期"));
                addClearedCookies(&response);
                return ready(std::move(response));
            }
            if (!result.succeeded() || !drafts)
                return ready(unavailableResponse(context, false));
            auto created = drafts->submitCreatePoint(requestData, std::move(result));
            if (!created.accepted())
                return ready(unavailableResponse(context,
                    created.status == project::DraftArtifactSubmitStatus::CapacityExceeded));
            return created.result.then(QtFuture::Launch::Sync,
                [context, requestData](persistence::DbResult<project::LogicalPoint> stored) {
                    if (!stored) {
                        switch (stored.error().code) {
                        case persistence::DbErrorCode::PermissionDenied:
                            return publicError(context, 403,
                                QStringLiteral("DRAFT_POINT_ACCESS_DENIED"),
                                QStringLiteral("无权编辑该工程点位"));
                        case persistence::DbErrorCode::NotFound:
                            return publicError(context, 404,
                                QStringLiteral("DRAFT_REVISION_NOT_FOUND"),
                                QStringLiteral("草稿修订不存在"));
                        case persistence::DbErrorCode::Conflict:
                            return publicError(context, 409,
                                QStringLiteral("DRAFT_POINT_CONFLICT"),
                                QStringLiteral("草稿版本或点位 ID 已变化"));
                        case persistence::DbErrorCode::InvalidData:
                            return publicError(context, 400,
                                QStringLiteral("DRAFT_POINT_INVALID"),
                                QStringLiteral("草稿逻辑点参数或通道绑定无效"));
                        case persistence::DbErrorCode::CommitResultUnknown:
                            return publicError(context, 503,
                                QStringLiteral("DRAFT_POINT_RESULT_UNKNOWN"),
                                QStringLiteral("创建结果未知，请按点位 ID 核验"), true);
                        default:
                            return unavailableResponse(context, false);
                        }
                    }
                    const auto &point = stored.value();
                    if (point.projectId != requestData.point.projectId
                        || point.revisionId != requestData.point.revisionId
                        || point.pointId != requestData.point.pointId
                        || !point.rowVersion)
                        return unavailableResponse(context, false);
                    return draftPointResponse(point, 201);
                });
        }).unwrap();
}

QFuture<transport::HttpResponse> AuthenticationHttpApi::draftPoint(
    const transport::HttpRequest &request)
{
    const auto context = responseContext(request);
    const auto query = parseDraftPointQuery(request);
    if (!query)
        return ready(publicError(context, 400,
            QStringLiteral("DRAFT_POINT_QUERY_INVALID"),
            QStringLiteral("草稿点位查询参数无效")));
    CookieResult session = cookie(request, kSessionCookieName);
    if (session.state != CookieState::Found || !canonicalToken(session.value)) {
        wipe(session.value);
        auto response = publicError(context, 401,
            QStringLiteral("AUTH_SESSION_INVALID"),
            QStringLiteral("登录会话无效或已过期"));
        addClearedCookies(&response);
        return ready(std::move(response));
    }
    auto current = m_worker.submit(identity::CurrentSessionRequest{
        QString::fromLatin1(session.value), {}, false});
    wipe(session.value);
    if (!current.accepted())
        return ready(unavailableResponse(context,
            current.status == identity::AuthenticationSubmitStatus::CapacityExceeded));
    auto *drafts = m_draftArtifacts;
    return current.result.then(QtFuture::Launch::Sync,
        [context, query = *query, drafts](identity::CurrentSessionResult result)
            -> QFuture<transport::HttpResponse> {
            if (result.outcome == identity::CurrentSessionOutcome::InvalidSession) {
                auto response = publicError(context, 401,
                    QStringLiteral("AUTH_SESSION_INVALID"),
                    QStringLiteral("登录会话无效或已过期"));
                addClearedCookies(&response);
                return ready(std::move(response));
            }
            if (!result.succeeded() || !drafts)
                return ready(unavailableResponse(context, false));
            auto found = drafts->submitFindPoint(query.first,
                query.second.at(0), query.second.at(1), std::move(result));
            if (!found.accepted())
                return ready(unavailableResponse(context,
                    found.status == project::DraftArtifactSubmitStatus::CapacityExceeded));
            return found.result.then(QtFuture::Launch::Sync,
                [context](persistence::DbResult<std::optional<project::LogicalPoint>> stored) {
                    if (!stored) {
                        if (stored.error().code == persistence::DbErrorCode::PermissionDenied)
                            return publicError(context, 403,
                                QStringLiteral("DRAFT_POINT_ACCESS_DENIED"),
                                QStringLiteral("无权读取该工程点位"));
                        return unavailableResponse(context, false);
                    }
                    if (!stored.value())
                        return publicError(context, 404,
                            QStringLiteral("DRAFT_POINT_NOT_FOUND"),
                            QStringLiteral("草稿点位不存在"));
                    return draftPointResponse(*stored.value());
                });
        }).unwrap();
}

QFuture<transport::HttpResponse> AuthenticationHttpApi::draftArtifactVersions(
    const transport::HttpRequest &request)
{
    const auto context = responseContext(request);
    const auto query = parsePublicationSourceQuery(request);
    if (!query)
        return ready(publicError(context, 400,
            QStringLiteral("DRAFT_ARTIFACT_QUERY_INVALID"),
            QStringLiteral("草稿工件查询参数无效")));
    CookieResult session = cookie(request, kSessionCookieName);
    if (session.state != CookieState::Found || !canonicalToken(session.value)) {
        wipe(session.value);
        auto response = publicError(context, 401,
            QStringLiteral("AUTH_SESSION_INVALID"),
            QStringLiteral("登录会话无效或已过期"));
        addClearedCookies(&response);
        return ready(std::move(response));
    }
    auto current = m_worker.submit(identity::CurrentSessionRequest{
        QString::fromLatin1(session.value), {}, false});
    wipe(session.value);
    if (!current.accepted())
        return ready(unavailableResponse(context,
            current.status == identity::AuthenticationSubmitStatus::CapacityExceeded));
    auto *drafts = m_draftArtifacts;
    return current.result.then(QtFuture::Launch::Sync,
        [context, query = *query, drafts](identity::CurrentSessionResult result)
            -> QFuture<transport::HttpResponse> {
            if (result.outcome == identity::CurrentSessionOutcome::InvalidSession) {
                auto response = publicError(context, 401,
                    QStringLiteral("AUTH_SESSION_INVALID"),
                    QStringLiteral("登录会话无效或已过期"));
                addClearedCookies(&response);
                return ready(std::move(response));
            }
            if (!result.succeeded() || !drafts)
                return ready(unavailableResponse(context, false));
            auto lookup = drafts->submitVersions(query.projectId, query.revisionId,
                query.nodeId, std::move(result));
            if (!lookup.accepted())
                return ready(unavailableResponse(context,
                    lookup.status == project::DraftArtifactSubmitStatus::CapacityExceeded));
            return lookup.result.then(QtFuture::Launch::Sync,
                [context, query](persistence::DbResult<project::DraftArtifactVersions> stored) {
                    if (!stored) {
                        if (stored.error().code == persistence::DbErrorCode::PermissionDenied)
                            return publicError(context, 403,
                                QStringLiteral("DRAFT_ARTIFACT_ACCESS_DENIED"),
                                QStringLiteral("无权读取该工程草稿"));
                        if (stored.error().code == persistence::DbErrorCode::NotFound)
                            return publicError(context, 404,
                                QStringLiteral("DRAFT_REVISION_NOT_FOUND"),
                                QStringLiteral("草稿修订不存在"));
                        if (stored.error().code == persistence::DbErrorCode::Conflict)
                            return publicError(context, 409,
                                QStringLiteral("DRAFT_REVISION_CONFLICT"),
                                QStringLiteral("修订已变化或不可编辑"));
                        return unavailableResponse(context, false);
                    }
                    const auto &versions = stored.value();
                    if (versions.projectId != query.projectId
                        || versions.revisionId != query.revisionId
                        || versions.nodeId != query.nodeId
                        || !versions.revisionRowVersion)
                        return unavailableResponse(context, false);
                    auto response = transport::HttpResponse::json(QJsonObject{
                        {QStringLiteral("schemaVersion"), QStringLiteral("1")},
                        {QStringLiteral("projectId"), versions.projectId},
                        {QStringLiteral("revisionId"), versions.revisionId},
                        {QStringLiteral("nodeId"), versions.nodeId},
                        {QStringLiteral("revisionRowVersion"),
                         QString::number(versions.revisionRowVersion)},
                        {QStringLiteral("artifactRowVersion"),
                         QString::number(versions.artifactRowVersion)},
                        {QStringLiteral("artifactCurrent"), versions.artifactCurrent}});
                    disableCaching(&response);
                    return response;
                });
        }).unwrap();
}

QFuture<transport::HttpResponse> AuthenticationHttpApi::saveDraftArtifact(
    const transport::HttpRequest &request)
{
    const auto context = responseContext(request);
    if (!originAllowed(request))
        return ready(publicError(context, 403,
            QStringLiteral("AUTH_ORIGIN_REJECTED"),
            QStringLiteral("请求来源不受信任")));
    CookieResult session = cookie(request, kSessionCookieName);
    QByteArray csrfHeader = request.headers.value(
        QStringLiteral("x-csrf-token")).toLatin1();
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
    const auto parsed = parseDraftArtifactSave(request, m_policy.maximumLoginBodyBytes);
    if (!parsed) {
        wipe(session.value);
        return ready(publicError(context, 400,
            QStringLiteral("DRAFT_ARTIFACT_SAVE_INVALID"),
            QStringLiteral("草稿工件保存参数无效")));
    }
    auto current = m_worker.submit(identity::CurrentSessionRequest{
        QString::fromLatin1(session.value), {}, false});
    wipe(session.value);
    if (!current.accepted())
        return ready(unavailableResponse(context,
            current.status == identity::AuthenticationSubmitStatus::CapacityExceeded));
    auto *drafts = m_draftArtifacts;
    return current.result.then(QtFuture::Launch::Sync,
        [context, requestData = *parsed, drafts](identity::CurrentSessionResult result)
            -> QFuture<transport::HttpResponse> {
            if (result.outcome == identity::CurrentSessionOutcome::InvalidSession) {
                auto response = publicError(context, 401,
                    QStringLiteral("AUTH_SESSION_INVALID"),
                    QStringLiteral("登录会话无效或已过期"));
                addClearedCookies(&response);
                return ready(std::move(response));
            }
            if (!result.succeeded() || !drafts)
                return ready(unavailableResponse(context, false));
            auto saved = drafts->submitSave(requestData, std::move(result));
            if (!saved.accepted())
                return ready(unavailableResponse(context,
                    saved.status == project::DraftArtifactSubmitStatus::CapacityExceeded));
            return saved.result.then(QtFuture::Launch::Sync,
                [context, requestData](
                    persistence::DbResult<project::NodeRuntimeArtifact> stored) {
                    if (!stored) {
                        if (stored.error().code == persistence::DbErrorCode::PermissionDenied)
                            return publicError(context, 403,
                                QStringLiteral("DRAFT_ARTIFACT_ACCESS_DENIED"),
                                QStringLiteral("无权生成该工程草稿工件"));
                        if (stored.error().code == persistence::DbErrorCode::NotFound)
                            return publicError(context, 404,
                                QStringLiteral("DRAFT_REVISION_NOT_FOUND"),
                                QStringLiteral("草稿修订不存在"));
                        if (stored.error().code == persistence::DbErrorCode::Conflict)
                            return publicError(context, 409,
                                QStringLiteral("DRAFT_ARTIFACT_CONFLICT"),
                                QStringLiteral("草稿或工件版本已变化"));
                        if (stored.error().code == persistence::DbErrorCode::InvalidData)
                            return publicError(context, 400,
                                QStringLiteral("DRAFT_ARTIFACT_INVALID"),
                                QStringLiteral("节点草稿模型无效"));
                        if (stored.error().code == persistence::DbErrorCode::CommitResultUnknown)
                            return publicError(context, 503,
                                QStringLiteral("DRAFT_ARTIFACT_RESULT_UNKNOWN"),
                                QStringLiteral("保存结果未知，请重新查询草稿工件版本"), true);
                        return unavailableResponse(context, false);
                    }
                    const auto &artifact = stored.value();
                    if (artifact.projectId != requestData.projectId
                        || artifact.revisionId != requestData.revisionId
                        || artifact.nodeId != requestData.nodeId
                        || artifact.sourceRowVersion != requestData.expectedRevisionRowVersion
                        || !artifact.rowVersion)
                        return unavailableResponse(context, false);
                    auto response = transport::HttpResponse::json(QJsonObject{
                        {QStringLiteral("schemaVersion"), QStringLiteral("1")},
                        {QStringLiteral("projectId"), artifact.projectId},
                        {QStringLiteral("revisionId"), artifact.revisionId},
                        {QStringLiteral("nodeId"), artifact.nodeId},
                        {QStringLiteral("sourceRowVersion"),
                         QString::number(artifact.sourceRowVersion)},
                        {QStringLiteral("artifactRowVersion"),
                         QString::number(artifact.rowVersion)}});
                    disableCaching(&response);
                    return response;
                });
        }).unwrap();
}

QFuture<transport::HttpResponse> AuthenticationHttpApi::publicationSource(
    const transport::HttpRequest &request)
{
    const transport::HttpRequest context = responseContext(request);
    const auto query = parsePublicationSourceQuery(request);
    if (!query)
        return ready(publicError(context, 400,
            QStringLiteral("PUBLICATION_SOURCE_QUERY_INVALID"),
            QStringLiteral("发布来源参数无效")));
    CookieResult cookieValue = cookie(request, kSessionCookieName);
    if (cookieValue.state != CookieState::Found
        || !canonicalToken(cookieValue.value)) {
        wipe(cookieValue.value);
        auto response = publicError(context, 401,
            QStringLiteral("AUTH_SESSION_INVALID"),
            QStringLiteral("登录会话无效或已过期"));
        addClearedCookies(&response);
        return ready(std::move(response));
    }
    auto current = m_worker.submit(identity::CurrentSessionRequest{
        QString::fromLatin1(cookieValue.value), {}, false});
    wipe(cookieValue.value);
    if (!current.accepted())
        return ready(unavailableResponse(context,
            current.status == identity::AuthenticationSubmitStatus::CapacityExceeded));
    auto *publications = m_publications;
    return current.result.then(QtFuture::Launch::Sync,
        [context, query = *query, publications](identity::CurrentSessionResult result)
            -> QFuture<transport::HttpResponse> {
            if (result.outcome == identity::CurrentSessionOutcome::InvalidSession) {
                auto response = publicError(context, 401,
                    QStringLiteral("AUTH_SESSION_INVALID"),
                    QStringLiteral("登录会话无效或已过期"));
                addClearedCookies(&response);
                return ready(std::move(response));
            }
            if (!result.succeeded() || !result.evaluatedAtUtc.isValid()
                || result.evaluatedAtUtc.timeSpec() != Qt::UTC)
                return ready(unavailableResponse(context, false));
            const auto &session = *result.success;
            identity::ResourceContext resource;
            resource.projectId = query.projectId;
            if (session.authorization.authzVersion == 0
                || session.authorization.authzVersion != session.user.authzVersion
                || identity::SessionTokenService{}.evaluate(
                    session.session, session.user, result.evaluatedAtUtc)
                       != identity::SessionState::Active
                || !identity::AuthorizationEvaluator{}.allows(
                    session.user.userId, session.authorization.bindings,
                    QStringLiteral("project.publish"), resource,
                    result.evaluatedAtUtc))
                return ready(publicError(context, 403,
                    QStringLiteral("PUBLICATION_ACCESS_DENIED"),
                    QStringLiteral("无权读取该工程发布来源")));
            if (!publications) return ready(unavailableResponse(context, false));
            auto lookup = publications->submitPublicationSource(
                query.projectId, query.revisionId, query.nodeId);
            if (!lookup.accepted())
                return ready(unavailableResponse(context,
                    lookup.status == project::PublicationPreparationSubmitStatus::CapacityExceeded));
            return lookup.result.then(QtFuture::Launch::Sync,
                [context, query, userId = session.user.userId,
                 bindings = session.authorization.bindings,
                 evaluatedAtUtc = result.evaluatedAtUtc](
                    persistence::DbResult<project::PublicationSourceSummary> stored) {
                    if (!stored) {
                        if (stored.error().code == persistence::DbErrorCode::NotFound)
                            return publicError(context, 404,
                                QStringLiteral("PUBLICATION_SOURCE_NOT_FOUND"),
                                QStringLiteral("发布来源不存在"));
                        if (stored.error().code == persistence::DbErrorCode::Conflict)
                            return publicError(context, 409,
                                QStringLiteral("PUBLICATION_SOURCE_CONFLICT"),
                                QStringLiteral("草稿、工件或工程基线已变化"));
                        return unavailableResponse(context, false);
                    }
                    const auto &source = stored.value();
                    if (source.projectId != query.projectId
                        || source.revisionId != query.revisionId
                        || source.nodeId != query.nodeId
                        || !source.sourceRowVersion || !source.artifactRowVersion
                        || (source.expectedActualRevision.isEmpty()
                            != source.activationRequired))
                        return unavailableResponse(context, false);
                    identity::ResourceContext activationResource;
                    activationResource.projectId = query.projectId;
                    if (source.activationRequired
                        && !identity::AuthorizationEvaluator{}.allows(
                            userId, bindings, QStringLiteral("project.activate"),
                            activationResource, evaluatedAtUtc))
                        return publicError(context, 403,
                            QStringLiteral("PUBLICATION_ACCESS_DENIED"),
                            QStringLiteral("无权读取该工程激活来源"));
                    auto response = transport::HttpResponse::json(QJsonObject{
                        {QStringLiteral("schemaVersion"), QStringLiteral("1")},
                        {QStringLiteral("projectId"), source.projectId},
                        {QStringLiteral("revisionId"), source.revisionId},
                        {QStringLiteral("nodeId"), source.nodeId},
                        {QStringLiteral("sourceRowVersion"),
                         QString::number(source.sourceRowVersion)},
                        {QStringLiteral("artifactRowVersion"),
                         QString::number(source.artifactRowVersion)},
                        {QStringLiteral("activationRequired"), source.activationRequired},
                        {QStringLiteral("expectedActualRevision"),
                         source.activationRequired
                            ? QJsonValue(QJsonValue::Null)
                            : QJsonValue(source.expectedActualRevision)}});
                    disableCaching(&response);
                    return response;
                });
        }).unwrap();
}

QFuture<transport::HttpResponse> AuthenticationHttpApi::createPublicationTask(
    const transport::HttpRequest &request)
{
    return createPublicationTaskWithScope(request, false);
}

QFuture<transport::HttpResponse> AuthenticationHttpApi::createActivationTask(
    const transport::HttpRequest &request)
{
    return createPublicationTaskWithScope(request, true);
}

QFuture<transport::HttpResponse> AuthenticationHttpApi::createPublicationTaskWithScope(
    const transport::HttpRequest &request, bool activationRequired)
{
    const transport::HttpRequest context = responseContext(request);
    if (!originAllowed(request))
        return ready(publicError(context, 403,
            QStringLiteral("AUTH_ORIGIN_REJECTED"),
            QStringLiteral("请求来源不受信任")));
    CookieResult session = cookie(request, kSessionCookieName);
    QByteArray csrfHeader = request.headers.value(
        QStringLiteral("x-csrf-token")).toLatin1();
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
    const auto parsed = parsePublicationTaskCreate(
        request, m_policy.maximumLoginBodyBytes);
    if (!parsed) {
        wipe(session.value);
        return ready(publicError(context, 400,
            QStringLiteral("PUBLICATION_CREATE_INVALID"),
            QStringLiteral("发布任务创建参数无效")));
    }
    if (activationRequired != parsed->expectedActualRevision.isEmpty()) {
        wipe(session.value);
        return ready(publicError(context, 400,
            QStringLiteral("PUBLICATION_CREATE_INVALID"),
            QStringLiteral("发布任务创建参数无效")));
    }
    auto requestData = *parsed;
    requestData.activationRequired = activationRequired;
    auto current = m_worker.submit(identity::CurrentSessionRequest{
        QString::fromLatin1(session.value), {}, false});
    wipe(session.value);
    if (!current.accepted())
        return ready(unavailableResponse(context,
            current.status == identity::AuthenticationSubmitStatus::CapacityExceeded));
    auto *publications = m_publications;
    return current.result.then(QtFuture::Launch::Sync,
        [context, requestData = std::move(requestData), publications](
            identity::CurrentSessionResult result)
            -> QFuture<transport::HttpResponse> {
            if (result.outcome == identity::CurrentSessionOutcome::InvalidSession) {
                auto response = publicError(context, 401,
                    QStringLiteral("AUTH_SESSION_INVALID"),
                    QStringLiteral("登录会话无效或已过期"));
                addClearedCookies(&response);
                return ready(std::move(response));
            }
            if (!result.succeeded())
                return ready(unavailableResponse(context, false));
            if (!publications)
                return ready(unavailableResponse(context, false));
            auto creation = publications->submitCreatePending(
                requestData, std::move(result));
            if (!creation.accepted())
                return ready(unavailableResponse(context,
                    creation.status == project::PublicationPreparationSubmitStatus::CapacityExceeded));
            return creation.result.then(QtFuture::Launch::Sync,
                [context, requestData](
                    persistence::DbResult<project::PublicationTask> stored) {
                    if (!stored) {
                        switch (stored.error().code) {
                        case persistence::DbErrorCode::PermissionDenied:
                            return publicError(context, 403,
                                QStringLiteral("PUBLICATION_ACCESS_DENIED"),
                                QStringLiteral("无权创建该工程发布任务"));
                        case persistence::DbErrorCode::NotFound:
                            return publicError(context, 404,
                                QStringLiteral("PUBLICATION_SOURCE_NOT_FOUND"),
                                QStringLiteral("发布来源不存在"));
                        case persistence::DbErrorCode::Conflict:
                            return publicError(context, 409,
                                QStringLiteral("PUBLICATION_SOURCE_CONFLICT"),
                                QStringLiteral("发布来源或工程版本已变化"));
                        case persistence::DbErrorCode::InvalidData:
                            return publicError(context, 400,
                                QStringLiteral("PUBLICATION_CREATE_INVALID"),
                                QStringLiteral("发布任务创建参数无效"));
                        case persistence::DbErrorCode::CommitResultUnknown:
                            return publicError(context, 503,
                                QStringLiteral("PUBLICATION_CREATE_RESULT_UNKNOWN"),
                                QStringLiteral("创建结果未知，请按任务 ID 查询"), true);
                        default:
                            return unavailableResponse(context, false);
                        }
                    }
                    const auto &task = stored.value();
                    if (!project::validatePublicationTask(task)
                        || task.status != project::PublicationTaskStatus::PendingAuthorization
                        || task.publicationId != requestData.publicationId
                        || task.projectId != requestData.projectId
                        || task.revisionId != requestData.revisionId
                        || task.nodeId != requestData.nodeId
                        || task.activationRequired != requestData.activationRequired)
                        return unavailableResponse(context, false);
                    return publicationTaskResponse(task, 201);
                });
        }).unwrap();
}

QFuture<transport::HttpResponse> AuthenticationHttpApi::dispatchPublicationTask(
    const transport::HttpRequest &request)
{
    const transport::HttpRequest context = responseContext(request);
    if (!originAllowed(request))
        return ready(publicError(context, 403,
            QStringLiteral("AUTH_ORIGIN_REJECTED"),
            QStringLiteral("请求来源不受信任")));
    CookieResult session = cookie(request, kSessionCookieName);
    QByteArray csrfHeader = request.headers.value(
        QStringLiteral("x-csrf-token")).toLatin1();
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
    const auto parsed = parsePublicationDispatch(
        request, m_policy.maximumLoginBodyBytes);
    if (!parsed) {
        wipe(session.value);
        return ready(publicError(context, 400,
            QStringLiteral("PUBLICATION_DISPATCH_INVALID"),
            QStringLiteral("发布派发参数无效")));
    }
    QString rawToken = QString::fromLatin1(session.value);
    auto current = m_worker.submit(identity::CurrentSessionRequest{
        rawToken, {}, false});
    wipe(session.value);
    if (!current.accepted()) {
        wipe(rawToken);
        return ready(unavailableResponse(context,
            current.status == identity::AuthenticationSubmitStatus::CapacityExceeded));
    }
    auto *publications = m_publications;
    auto dispatch = m_dispatch;
    return current.result.then(QtFuture::Launch::Sync,
        [context, query = *parsed, publications, dispatch = std::move(dispatch),
         token = std::move(rawToken)](identity::CurrentSessionResult result) mutable
            -> QFuture<transport::HttpResponse> {
            if (result.outcome == identity::CurrentSessionOutcome::InvalidSession) {
                wipe(token);
                auto response = publicError(context, 401,
                    QStringLiteral("AUTH_SESSION_INVALID"),
                    QStringLiteral("登录会话无效或已过期"));
                addClearedCookies(&response);
                return ready(std::move(response));
            }
            if (!result.succeeded() || !result.evaluatedAtUtc.isValid()
                || result.evaluatedAtUtc.timeSpec() != Qt::UTC) {
                wipe(token);
                return ready(unavailableResponse(context, false));
            }
            const auto &session = *result.success;
            identity::ResourceContext resource;
            resource.projectId = query.projectId;
            if (session.authorization.authzVersion == 0
                || session.authorization.authzVersion != session.user.authzVersion
                || identity::SessionTokenService{}.evaluate(
                    session.session, session.user, result.evaluatedAtUtc)
                       != identity::SessionState::Active
                || !identity::AuthorizationEvaluator{}.allows(
                    session.user.userId, session.authorization.bindings,
                    QStringLiteral("project.publish"), resource,
                    result.evaluatedAtUtc)) {
                wipe(token);
                return ready(publicError(context, 403,
                    QStringLiteral("PUBLICATION_ACCESS_DENIED"),
                    QStringLiteral("无权派发该工程发布任务")));
            }
            if (!publications || !dispatch) {
                wipe(token);
                return ready(unavailableResponse(context, false));
            }
            auto lookup = publications->submitFind(query.publicationId);
            if (!lookup.accepted()) {
                wipe(token);
                return ready(unavailableResponse(context,
                    lookup.status == project::PublicationPreparationSubmitStatus::CapacityExceeded));
            }
            return lookup.result.then(QtFuture::Launch::Sync,
                [context, query, userId = session.user.userId,
                 bindings = session.authorization.bindings,
                 evaluatedAtUtc = result.evaluatedAtUtc,
                 dispatch = std::move(dispatch), token = std::move(token)](
                    persistence::DbResult<std::optional<project::PublicationTask>> stored)
                    mutable -> QFuture<transport::HttpResponse> {
                    if (!stored) {
                        wipe(token);
                        return ready(unavailableResponse(context, false));
                    }
                    if (!stored.value() || stored.value()->projectId != query.projectId) {
                        wipe(token);
                        return ready(publicError(context, 404,
                            QStringLiteral("PUBLICATION_TASK_NOT_FOUND"),
                            QStringLiteral("发布任务不存在")));
                    }
                    const auto &task = *stored.value();
                    if (!project::validatePublicationTask(task)) {
                        wipe(token);
                        return ready(unavailableResponse(context, false));
                    }
                    if (task.initiatedBy != userId) {
                        wipe(token);
                        return ready(publicError(context, 403,
                            QStringLiteral("PUBLICATION_ACCESS_DENIED"),
                            QStringLiteral("只能派发本人创建的发布任务")));
                    }
                    identity::ResourceContext activationResource;
                    activationResource.projectId = query.projectId;
                    if (task.activationRequired
                        && !identity::AuthorizationEvaluator{}.allows(
                            userId, bindings, QStringLiteral("project.activate"),
                            activationResource, evaluatedAtUtc)) {
                        wipe(token);
                        return ready(publicError(context, 403,
                            QStringLiteral("PUBLICATION_ACCESS_DENIED"),
                            QStringLiteral("无权派发该工程激活任务")));
                    }
                    if (task.nodeId != query.nodeId
                        || task.status != project::PublicationTaskStatus::PendingAuthorization) {
                        wipe(token);
                        return ready(publicError(context, 409,
                            QStringLiteral("PUBLICATION_DISPATCH_CONFLICT"),
                            QStringLiteral("发布任务状态或节点不符合派发条件")));
                    }
                    auto started = dispatch(task, std::move(token));
                    wipe(token);
                    return started.then(QtFuture::Launch::Sync,
                        [context, query](PublicationDispatchStartResult outcome) {
                            switch (outcome) {
                            case PublicationDispatchStartResult::Accepted: {
                                auto response = transport::HttpResponse::json(QJsonObject{
                                    {QStringLiteral("schemaVersion"), QStringLiteral("1")},
                                    {QStringLiteral("projectId"), query.projectId},
                                    {QStringLiteral("publicationId"), query.publicationId},
                                    {QStringLiteral("accepted"), true},
                                }, 202);
                                disableCaching(&response);
                                return response;
                            }
                            case PublicationDispatchStartResult::NodeOffline:
                                return publicError(context, 409,
                                    QStringLiteral("PUBLICATION_NODE_OFFLINE"),
                                    QStringLiteral("目标节点当前不在线"));
                            case PublicationDispatchStartResult::Conflict:
                                return publicError(context, 409,
                                    QStringLiteral("PUBLICATION_DISPATCH_CONFLICT"),
                                    QStringLiteral("发布任务状态已变化"));
                            case PublicationDispatchStartResult::Busy:
                                return publicError(context, 409,
                                    QStringLiteral("PUBLICATION_DISPATCH_BUSY"),
                                    QStringLiteral("目标节点已有发布任务正在执行"));
                            case PublicationDispatchStartResult::Unavailable:
                                return publicError(context, 503,
                                    QStringLiteral("PUBLICATION_DISPATCH_UNAVAILABLE"),
                                    QStringLiteral("发布派发服务暂不可用"));
                            }
                            return unavailableResponse(context, false);
                        });
                }).unwrap();
        }).unwrap();
}

}  // namespace powercommscada::app
