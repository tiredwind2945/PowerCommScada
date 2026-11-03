#include "powercommscada/app/RealtimePointHttpApi.h"

#include "powercommscada/app/AuthenticationHttpApi.h"
#include "powercommscada/identity/AuthenticationWorker.h"
#include "powercommscada/identity/Authorization.h"
#include "powercommscada/identity/Session.h"

#include <QJsonObject>
#include <QRegularExpression>
#include <QThread>
#include <QFuture>

#include <optional>
#include <type_traits>
#include <variant>

namespace powercommscada::app {
namespace {

struct Query { QString projectId; QString nodeId; QString pointId; };

std::optional<Query> parseQuery(const transport::HttpRequest &request)
{
    if (!request.body.isEmpty() || request.query.size() > 240)
        return std::nullopt;
    const auto fields = request.query.split(u'&', Qt::KeepEmptyParts);
    if (fields.size() != 3) return std::nullopt;
    Query result;
    for (const QString &field : fields) {
        const qsizetype separator = field.indexOf(u'=');
        if (separator <= 0 || field.indexOf(u'=', separator + 1) >= 0)
            return std::nullopt;
        const QString key = field.left(separator);
        const QString value = field.mid(separator + 1);
        if (key == QStringLiteral("projectId") && result.projectId.isEmpty())
            result.projectId = value;
        else if (key == QStringLiteral("nodeId") && result.nodeId.isEmpty())
            result.nodeId = value;
        else if (key == QStringLiteral("pointId") && result.pointId.isEmpty())
            result.pointId = value;
        else return std::nullopt;
    }
    static const QRegularExpression id(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    if (!id.match(result.projectId).hasMatch()
        || !id.match(result.nodeId).hasMatch()
        || !id.match(result.pointId).hasMatch()) return std::nullopt;
    return result;
}

QByteArray sessionCookie(const transport::HttpRequest &request)
{
    const QString header = request.headers.value(QStringLiteral("cookie"));
    if (header.size() > 8192) return {};
    const QByteArray name = AuthenticationHttpApi::sessionCookieName();
    QByteArray token;
    bool found = false;
    for (QByteArray part : header.toLatin1().split(';')) {
        part = part.trimmed();
        const qsizetype separator = part.indexOf('=');
        if (separator < 0 || part.first(separator) != name) continue;
        if (found) return {};
        found = true;
        token = part.mid(separator + 1);
    }
    if (token.size() != 43) return {};
    const QByteArray decoded = QByteArray::fromBase64(
        token, QByteArray::Base64UrlEncoding | QByteArray::AbortOnBase64DecodingErrors);
    if (decoded.size() != 32
        || decoded.toBase64(QByteArray::Base64UrlEncoding
                            | QByteArray::OmitTrailingEquals) != token) return {};
    return token;
}

transport::HttpResponse response(QJsonObject payload, int status = 200)
{
    auto result = transport::HttpResponse::json(payload, status);
    result.headers.push_back({QByteArrayLiteral("Cache-Control"), QByteArrayLiteral("no-store")});
    result.headers.push_back({QByteArrayLiteral("Pragma"), QByteArrayLiteral("no-cache")});
    return result;
}

transport::HttpResponse error(const transport::HttpRequest &request,
                              int status, QString code, QString message)
{
    return response(transport::makeErrorPayload(
        code, message, request.requestId, request.path), status);
}

}  // namespace

RealtimePointHttpApi::RealtimePointHttpApi(
    identity::BoundedAuthenticationWorker &worker, SnapshotReader reader, QObject *parent)
    : QObject(parent), m_worker(worker), m_reader(std::move(reader)) {}

QFuture<transport::HttpResponse> RealtimePointHttpApi::latestPoint(
    const transport::HttpRequest &request)
{
    const auto query = parseQuery(request);
    if (!query)
        return QtFuture::makeReadyValueFuture(error(request, 400,
            QStringLiteral("POINT_QUERY_INVALID"), QStringLiteral("点值查询参数无效")));
    const QByteArray token = sessionCookie(request);
    if (token.isEmpty())
        return QtFuture::makeReadyValueFuture(error(request, 401,
            QStringLiteral("AUTH_SESSION_INVALID"), QStringLiteral("登录会话无效或已过期")));
    auto current = m_worker.submit(identity::CurrentSessionRequest{
        QString::fromLatin1(token), {}, false});
    if (!current.accepted())
        return QtFuture::makeReadyValueFuture(error(request, 503,
            QStringLiteral("AUTH_UNAVAILABLE"), QStringLiteral("认证服务暂不可用")));
    const auto context = transport::HttpRequest{request.method, request.path, {}, {}, {},
                                                 request.requestId, {}};
    return current.result.then(this,
        [this, context, query = *query](identity::CurrentSessionResult result) {
            Q_ASSERT(QThread::currentThread() == thread());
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
            QVector<identity::ScopeGraphStamp> scopeStamps;
            if (!m_scopeAccess.capture(query.projectId, scopeStamps))
                return error(context, 403, QStringLiteral("POINT_ACCESS_DENIED"), QStringLiteral("点位范围尚不可用"));
            if (session.authorization.authzVersion == 0
                || session.authorization.authzVersion != session.user.authzVersion
                || identity::SessionTokenService{}.evaluate(
                       session.session, session.user, now)
                       != identity::SessionState::Active
                || !m_scopeAccess.allows(session.user.userId, session.authorization.bindings,
                    u"point.read", query.projectId, query.pointId, QDateTime::currentDateTimeUtc()))
                return error(context, 403, QStringLiteral("POINT_ACCESS_DENIED"),
                             QStringLiteral("无权读取该点位"));
            std::optional<std::shared_ptr<realtime::PartitionedPointStore>> guardedRoute;
            std::optional<realtime::RuntimePartitionCursor> guardedCursor;
            const auto guarded = [&](transport::HttpResponse value) {
                if (!m_scopeAccess.protect(value, result, scopeStamps))
                    return error(context, 403, QStringLiteral("SCOPE_CHANGED"), QStringLiteral("授权范围已变化，请重新读取"));
                if (guardedRoute) {
                    const auto reader = m_partitionedReader;
                    const auto expectedStore = *guardedRoute;
                    const auto expectedCursor = guardedCursor;
                    const auto oldGuard = value.outboundGuard;
                    const auto projectId = query.projectId, nodeId = query.nodeId;
                    value.outboundGuard = [reader, expectedStore, expectedCursor, oldGuard, projectId, nodeId](const std::function<void()> &enqueue) {
                        const auto currentRoute = reader(nodeId, projectId);
                        if (!currentRoute || *currentRoute != expectedStore) return false;
                        if (expectedStore && expectedCursor && expectedCursor->sessionEpoch) {
                            const auto current = expectedStore->cursor(expectedCursor->partitionId);
                            if (!current || current->planSha256 != expectedCursor->planSha256
                                || current->sessionEpoch != expectedCursor->sessionEpoch
                                || current->incarnation != expectedCursor->incarnation) return false;
                        }
                        if (oldGuard) return oldGuard(enqueue);
                        enqueue(); return true;
                    };
                }
                return value;
            };
            realtime::PointPartitionView snapshot;
            std::optional<realtime::PointState> point;
            std::optional<realtime::RuntimePartitionCursor> cursor;
            const auto route = m_partitionedReader ? m_partitionedReader(query.nodeId, query.projectId)
                : std::optional<std::shared_ptr<realtime::PartitionedPointStore>>{};
            if (route) {
                guardedRoute = route;
                const auto store = *route;
                if (!store) return guarded(response({{QStringLiteral("schemaVersion"), 1},
                    {QStringLiteral("projectId"), query.projectId}, {QStringLiteral("nodeId"), query.nodeId},
                    {QStringLiteral("availability"), QStringLiteral("unavailable")}, {QStringLiteral("point"), QJsonValue::Null}}));
                if (store->projectId() != query.projectId || store->nodeId() != query.nodeId)
                    return guarded(error(context, 503, QStringLiteral("REALTIME_ROUTE_CHANGED"), QStringLiteral("运行版本已变化，请重新读取")));
                const auto read = store->read({query.pointId}, 1);
                if (!read || read->points.size() != 1)
                    return guarded(error(context, 404, QStringLiteral("POINT_NOT_FOUND"), QStringLiteral("点值不存在")));
                snapshot = read->points.first().view;
                point = read->points.first().value;
                cursor = read->points.first().cursor;
                guardedCursor = cursor;
                if (!snapshot || !point)
                    return guarded(response({{QStringLiteral("schemaVersion"), 1},
                        {QStringLiteral("projectId"), query.projectId}, {QStringLiteral("nodeId"), query.nodeId},
                        {QStringLiteral("configRevision"), read->revisionId},
                        {QStringLiteral("availability"), QStringLiteral("unavailable")},
                        {QStringLiteral("point"), QJsonValue::Null},
                        {QStringLiteral("partition"), QJsonObject{{QStringLiteral("partitionId"), cursor->partitionId},
                            {QStringLiteral("planSha256"), QString::fromLatin1(cursor->planSha256)},
                            {QStringLiteral("sessionEpoch"), QString::number(cursor->sessionEpoch)},
                            {QStringLiteral("incarnation"), QString::number(cursor->incarnation)}}}}));
            } else {
                snapshot = m_reader(query.nodeId, query.projectId);
                point = snapshot.point(query.pointId);
            }
            if (!snapshot || snapshot.identity().nodeId != query.nodeId
                || snapshot.identity().projectId != query.projectId
                || !point)
                return guarded(error(context, 404, QStringLiteral("POINT_NOT_FOUND"),
                             QStringLiteral("点值不存在")));
            QJsonObject body{{QStringLiteral("schemaVersion"), 1},
                {QStringLiteral("projectId"), snapshot.identity().projectId},
                {QStringLiteral("nodeId"), snapshot.identity().nodeId},
                {QStringLiteral("instanceId"), snapshot.identity().instanceId},
                {QStringLiteral("configRevision"), snapshot.identity().configRevision},
                {QStringLiteral("streamId"), snapshot.identity().streamId},
                {QStringLiteral("sessionEpoch"), QString::number(snapshot.sessionEpoch())},
                {QStringLiteral("nextSequence"), QString::number(snapshot.nextSequence())},
                {QStringLiteral("availability"), snapshot.availability()
                    == realtime::PartitionAvailability::Current
                    ? QStringLiteral("current") : QStringLiteral("stale")},
                {QStringLiteral("point"), pointStateJson(*point)}};
            if (cursor) body.insert(QStringLiteral("partition"), QJsonObject{
                {QStringLiteral("partitionId"), cursor->partitionId},
                {QStringLiteral("planSha256"), QString::fromLatin1(cursor->planSha256)},
                {QStringLiteral("sessionEpoch"), QString::number(cursor->sessionEpoch)},
                {QStringLiteral("incarnation"), QString::number(cursor->incarnation)}});
            return guarded(response(body));
        });
}

}  // namespace powercommscada::app
