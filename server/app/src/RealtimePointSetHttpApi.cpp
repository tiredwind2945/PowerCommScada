#include "powercommscada/app/RealtimePointSetHttpApi.h"

#include "powercommscada/app/RealtimePointHttpApi.h"
#include "powercommscada/app/SessionHttpSecurity.h"
#include "powercommscada/identity/AuthenticationWorker.h"
#include "powercommscada/identity/Authorization.h"
#include "powercommscada/identity/Session.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QPromise>
#include <QRegularExpression>
#include <QSet>
#include <QThread>
#include <QTimer>
#include <QUrl>

namespace powercommscada::app {
namespace {

struct PendingResponse
{
    QPromise<transport::HttpResponse> promise;
    QPointer<QTimer> deadline;
    bool finished = false;

    void complete(transport::HttpResponse response)
    {
        if (finished) return;
        finished = true;
        if (deadline) { deadline->stop(); deadline->deleteLater(); }
        promise.addResult(std::move(response));
        promise.finish();
    }
};

std::optional<QString> decode(const QString &encoded)
{
    // QString percent decoding otherwise silently accepts malformed escapes.
    static const QRegularExpression malformed(QStringLiteral("%(?![0-9A-Fa-f]{2})"));
    if (malformed.match(encoded).hasMatch()) return std::nullopt;
    const auto bytes = encoded.toUtf8();
    const QByteArray decoded = QByteArray::fromPercentEncoding(bytes);
    const QString value = QString::fromUtf8(decoded);
    if (value.toUtf8() != decoded) return std::nullopt;
    return value;
}

QByteArray token(const transport::HttpRequest &request)
{
    if (request.headers.value(QStringLiteral("cookie")).size() > 8192) return {};
    auto cookie = session_http::cookie(request, session_http::kSessionCookieName);
    if (cookie.state != session_http::CookieState::Found
        || !session_http::canonicalToken(cookie.value)) return {};
    return cookie.value;
}

transport::HttpResponse error(const transport::HttpRequest &request,
                              int status, QString code, QString message)
{
    return session_http::publicError(request, status, std::move(code), std::move(message));
}

QJsonObject stateJson(const realtime::PointPartitionSnapshot &snapshot,
                      const realtime::PointState &point)
{
    return {{QStringLiteral("schemaVersion"), 1},
            {QStringLiteral("projectId"), snapshot.identity.projectId},
            {QStringLiteral("nodeId"), snapshot.identity.nodeId},
            {QStringLiteral("instanceId"), snapshot.identity.instanceId},
            {QStringLiteral("configRevision"), snapshot.identity.configRevision},
            {QStringLiteral("streamId"), snapshot.identity.streamId},
            {QStringLiteral("sessionEpoch"), QString::number(snapshot.sessionEpoch)},
            {QStringLiteral("nextSequence"), QString::number(snapshot.nextSequence)},
            {QStringLiteral("availability"), snapshot.availability
                == realtime::PartitionAvailability::Current
                    ? QStringLiteral("current") : QStringLiteral("stale")},
            {QStringLiteral("point"), pointStateJson(point)}};
}

} // namespace

std::optional<RealtimePointSetQuery> RealtimePointSetHttpApi::parseQuery(
    const transport::HttpRequest &request)
{
    if (request.method != QStringLiteral("GET") || !request.body.isEmpty()
        || request.query.size() > MaximumQueryCharacters) return std::nullopt;
    const auto fields = request.query.split(u'&', Qt::KeepEmptyParts);
    if (fields.size() != 2) return std::nullopt;
    QString project;
    QString points;
    bool hasProject = false;
    bool hasPoints = false;
    for (const auto &field : fields) {
        const auto separator = field.indexOf(u'=');
        if (separator <= 0 || field.indexOf(u'=', separator + 1) >= 0)
            return std::nullopt;
        const auto name = field.left(separator);
        const auto value = decode(field.mid(separator + 1));
        if (!value) return std::nullopt;
        if (name == QStringLiteral("projectId") && !hasProject) {
            project = *value;
            hasProject = true;
        } else if (name == QStringLiteral("points") && !hasPoints) {
            points = *value;
            hasPoints = true;
        } else return std::nullopt;
    }
    static const QRegularExpression id(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    // Keys and IDs use an ASCII grammar that needs no JSON escapes. Rejecting
    // escaped aliases prevents QJsonObject from concealing a duplicate key.
    if (!id.match(project).hasMatch() || points.contains(u'\\')) return std::nullopt;
    QJsonParseError parseError;
    const auto document = QJsonDocument::fromJson(points.toUtf8(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isArray())
        return std::nullopt;
    const auto array = document.array();
    if (array.isEmpty() || array.size() > MaximumPoints) return std::nullopt;
    // QJsonObject keeps only the last duplicate property. With this deliberately
    // small request grammar, count property names as well so duplicate keys
    // cannot be silently collapsed before validation.
    static const QRegularExpression property(
        QStringLiteral("\"(?:nodeId|pointId)\"\\s*:"));
    qsizetype propertyCount = 0;
    auto properties = property.globalMatch(points);
    while (properties.hasNext()) { properties.next(); ++propertyCount; }
    if (propertyCount != array.size() * 2) return std::nullopt;
    RealtimePointSetQuery result{project, {}};
    QSet<QString> references;
    for (const auto &item : array) {
        if (!item.isObject()) return std::nullopt;
        const auto object = item.toObject();
        if (object.size() != 2 || !object.value(QStringLiteral("nodeId")).isString()
            || !object.value(QStringLiteral("pointId")).isString()) return std::nullopt;
        const auto node = object.value(QStringLiteral("nodeId")).toString();
        const auto point = object.value(QStringLiteral("pointId")).toString();
        if (!id.match(node).hasMatch() || !id.match(point).hasMatch()) return std::nullopt;
        const QString key = node + u'\n' + point;
        if (references.contains(key)) return std::nullopt;
        references.insert(key);
        result.points.push_back({node, point});
    }
    return result;
}

bool RealtimePointSetHttpApi::hasSessionCookie(const transport::HttpRequest &request)
{
    auto value = token(request);
    const bool valid = !value.isEmpty();
    session_http::wipe(value);
    return valid;
}

RealtimePointSetHttpApi::RealtimePointSetHttpApi(
    identity::BoundedAuthenticationWorker &worker, SnapshotReader reader, QObject *parent)
    : QObject(parent), m_worker(worker), m_reader(std::move(reader)) {}

QFuture<transport::HttpResponse> RealtimePointSetHttpApi::latestPoints(
    const transport::HttpRequest &request)
{
    const auto query = parseQuery(request);
    if (!query)
        return session_http::ready(error(request, 400,
            QStringLiteral("POINT_SET_QUERY_INVALID"), QStringLiteral("点集查询参数无效")));
    auto sessionToken = token(request);
    if (sessionToken.isEmpty())
        return session_http::ready(error(request, 401,
            QStringLiteral("AUTH_SESSION_INVALID"), QStringLiteral("登录会话无效或已过期")));
    auto current = m_worker.submit(identity::CurrentSessionRequest{
        QString::fromLatin1(sessionToken), {}, false});
    session_http::wipe(sessionToken);
    if (!current.accepted())
        return session_http::ready(error(request, 503,
            QStringLiteral("AUTH_UNAVAILABLE"), QStringLiteral("认证服务暂不可用")));
    auto pending = std::make_shared<PendingResponse>();
    pending->promise.start();
    const auto context = session_http::responseContext(request);
    auto *deadline = new QTimer(this);
    pending->deadline = deadline;
    deadline->setSingleShot(true);
    deadline->setObjectName(QStringLiteral("realtimePointSetResponseDeadline"));
    connect(deadline, &QTimer::timeout, this, [pending, context] {
        pending->complete(error(context, 503, QStringLiteral("AUTH_UNAVAILABLE"),
                                QStringLiteral("认证服务暂不可用")));
    });
    deadline->start(ResponseTimeoutMilliseconds);
    current.result.then(this,
        [this, pending, context, query = *query](
            identity::CurrentSessionResult result) {
        Q_ASSERT(QThread::currentThread() == thread());
        if (pending->finished)
            return error(context, 503, QStringLiteral("AUTH_UNAVAILABLE"),
                         QStringLiteral("认证服务暂不可用"));
        if (result.outcome == identity::CurrentSessionOutcome::InvalidSession)
            return error(context, 401, QStringLiteral("AUTH_SESSION_INVALID"),
                         QStringLiteral("登录会话无效或已过期"));
        const auto now = QDateTime::currentDateTimeUtc();
        const auto age = result.evaluatedAtUtc.msecsTo(now);
        if (!result.succeeded() || !result.evaluatedAtUtc.isValid()
            || result.evaluatedAtUtc.timeSpec() != Qt::UTC || age < 0 || age > 2000)
            return error(context, 503, QStringLiteral("AUTH_UNAVAILABLE"),
                         QStringLiteral("认证服务暂不可用"));
        const auto &session = *result.success;
        if (session.authorization.authzVersion == 0
            || session.authorization.authzVersion != session.user.authzVersion
            || identity::SessionTokenService{}.evaluate(session.session, session.user, now)
                   != identity::SessionState::Active)
            return error(context, 403, QStringLiteral("POINT_ACCESS_DENIED"),
                         QStringLiteral("无权读取请求点集"));
        QVector<identity::ScopeGraphStamp> scopeStamps;
        if (!m_scopeAccess.capture(query.projectId, scopeStamps))
            return error(context, 403, QStringLiteral("POINT_ACCESS_DENIED"), QStringLiteral("点位范围尚不可用"));
        for (const auto &reference : query.points) {
            if (!m_scopeAccess.allows(session.user.userId, session.authorization.bindings,
                u"point.read", query.projectId, reference.pointId, now))
                return error(context, 403, QStringLiteral("POINT_ACCESS_DENIED"),
                             QStringLiteral("无权读取请求点集"));
        }
        QHash<QString, std::shared_ptr<const realtime::PointPartitionSnapshot>> snapshots;
        QJsonArray output;
        for (const auto &reference : query.points) {
            if (!snapshots.contains(reference.nodeId))
                snapshots.insert(reference.nodeId, m_reader(reference.nodeId, query.projectId));
            const auto snapshot = snapshots.value(reference.nodeId);
            QJsonObject item{{QStringLiteral("nodeId"), reference.nodeId},
                             {QStringLiteral("pointId"), reference.pointId},
                             {QStringLiteral("availability"), QStringLiteral("unavailable")},
                             {QStringLiteral("state"), QJsonValue::Null}};
            if (snapshot && snapshot->identity.projectId == query.projectId
                && snapshot->identity.nodeId == reference.nodeId
                && snapshot->points.contains(reference.pointId)) {
                item.insert(QStringLiteral("availability"), snapshot->availability
                    == realtime::PartitionAvailability::Current
                        ? QStringLiteral("current") : QStringLiteral("stale"));
                item.insert(QStringLiteral("state"),
                    stateJson(*snapshot, snapshot->points.value(reference.pointId)));
            }
            output.push_back(item);
        }
        auto response = transport::HttpResponse::json({
            {QStringLiteral("schemaVersion"), 1},
            {QStringLiteral("projectId"), query.projectId},
            {QStringLiteral("points"), output}});
        if (response.body.size() > MaximumResponseBytes)
            return error(context, 503, QStringLiteral("REALTIME_RESPONSE_LIMIT"),
                         QStringLiteral("点集响应超出上限，请缩小页大小"));
        session_http::disableCaching(&response);
        if (!m_scopeAccess.protect(response, result, scopeStamps))
            return error(context, 403, QStringLiteral("SCOPE_CHANGED"), QStringLiteral("授权范围已变化，请重新读取"));
        return response;
    }).then(this, [pending](transport::HttpResponse response) {
        pending->complete(std::move(response));
    });
    return pending->promise.future();
}

} // namespace powercommscada::app
