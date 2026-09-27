#include "powercommscada/app/HistoryQueryHttpApi.h"

#include "powercommscada/app/AuthenticationHttpApi.h"
#include "powercommscada/app/RealtimePointHttpApi.h"
#include "powercommscada/history/HistoryTrendReducer.h"
#include "powercommscada/integration/forward/EventHistorySampleCodec.h"
#include "powercommscada/identity/AuthenticationWorker.h"
#include "powercommscada/identity/Authorization.h"
#include "powercommscada/identity/Session.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QHash>
#include <QMutexLocker>
#include <QPromise>
#include <QRegularExpression>
#include <QSet>
#include <QStringList>
#include <QUrl>

#include <algorithm>
#include <memory>
#include <optional>
#include <tuple>

namespace powercommscada::app {
namespace {

std::optional<HistoryQuery> parseQuery(const transport::HttpRequest &request, bool events)
{
    if (!request.body.isEmpty() || request.query.size() > 900) return std::nullopt;
    const auto fields = request.query.split(u'&', Qt::KeepEmptyParts);
    if (fields.size() != 7 && fields.size() != (events ? 12 : 14)) return std::nullopt;
    QHash<QString, QString> values;
    QSet<QString> keys{QStringLiteral("projectId"), QStringLiteral("pointId"),
        QStringLiteral("fromSeconds"), QStringLiteral("fromNanos"),
        QStringLiteral("throughSeconds"), QStringLiteral("throughNanos"),
        QStringLiteral("limit"), QStringLiteral("afterSeconds"),
        QStringLiteral("afterNanos"), QStringLiteral("afterNodeId"),
        QStringLiteral("afterInstanceId"), QStringLiteral("afterStreamId"),
        QStringLiteral("afterSessionEpoch"), QStringLiteral("afterSequence")};
    if (events) { keys.remove(QStringLiteral("afterInstanceId"));
                  keys.remove(QStringLiteral("afterSessionEpoch")); }
    for (const auto &field : fields) {
        const qsizetype split = field.indexOf(u'=');
        if (split <= 0 || field.indexOf(u'=', split + 1) >= 0) return std::nullopt;
        const QString key = field.left(split);
        if (!keys.contains(key) || values.contains(key)) return std::nullopt;
        values.insert(key, QUrl::fromPercentEncoding(
            field.mid(split + 1).toLatin1()));
    }
    static const QRegularExpression id(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    static const QRegularExpression signedNumber(QStringLiteral("^-?(0|[1-9][0-9]*)$"));
    static const QRegularExpression unsignedNumber(QStringLiteral("^(0|[1-9][0-9]*)$"));
    HistoryQuery query;
    query.projectId = values.value(QStringLiteral("projectId"));
    query.pointId = values.value(QStringLiteral("pointId"));
    if (!id.match(query.projectId).hasMatch() || !id.match(query.pointId).hasMatch())
        return std::nullopt;
    const auto parseSeconds = [&](QStringView key, qint64 *output) {
        const QString input = values.value(key.toString());
        if (!signedNumber.match(input).hasMatch()) return false;
        bool ok = false;
        *output = input.toLongLong(&ok);
        return ok;
    };
    const auto parseNanos = [&](QStringView key, quint32 *output) {
        const QString input = values.value(key.toString());
        if (!unsignedNumber.match(input).hasMatch()) return false;
        bool ok = false;
        *output = input.toUInt(&ok);
        return ok && *output < 1000000000;
    };
    bool limitOk = false;
    const QString limit = values.value(QStringLiteral("limit"));
    query.limit = unsignedNumber.match(limit).hasMatch() ? limit.toInt(&limitOk) : 0;
    if (!parseSeconds(u"fromSeconds", &query.from.seconds)
        || !parseNanos(u"fromNanos", &query.from.nanos)
        || !parseSeconds(u"throughSeconds", &query.through.seconds)
        || !parseNanos(u"throughNanos", &query.through.nanos)
        || !limitOk || query.limit < 1 || query.limit > 500
        || query.from.seconds > query.through.seconds
        || (query.from.seconds == query.through.seconds
            && query.from.nanos >= query.through.nanos)) return std::nullopt;
    if (fields.size() == 7) {
        if (values.contains(QStringLiteral("afterSeconds"))
            || values.contains(QStringLiteral("afterNanos"))
            || values.contains(QStringLiteral("afterNodeId"))
            || values.contains(QStringLiteral("afterInstanceId"))
            || values.contains(QStringLiteral("afterStreamId"))
            || values.contains(QStringLiteral("afterSessionEpoch"))
            || values.contains(QStringLiteral("afterSequence"))) return std::nullopt;
    } else {
        history::HistorySampleCursor after;
        after.nodeId = values.value(QStringLiteral("afterNodeId"));
        after.instanceId = values.value(QStringLiteral("afterInstanceId"));
        after.streamId = values.value(QStringLiteral("afterStreamId"));
        const auto parseUnsigned64 = [&](QStringView key, quint64 *output) {
            const QString input = values.value(key.toString());
            if (!unsignedNumber.match(input).hasMatch()) return false;
            bool ok = false;
            *output = input.toULongLong(&ok);
            return ok;
        };
        if (!id.match(after.nodeId).hasMatch()
            || (!events && !id.match(after.instanceId).hasMatch())
            || !id.match(after.streamId).hasMatch()
            || !parseSeconds(u"afterSeconds", &after.receivedTime.seconds)
            || !parseNanos(u"afterNanos", &after.receivedTime.nanos)
            || (!events && !parseUnsigned64(u"afterSessionEpoch", &after.sessionEpoch))
            || !parseUnsigned64(u"afterSequence", &after.sequence)
            || after.receivedTime.seconds < query.from.seconds
            || (after.receivedTime.seconds == query.from.seconds
                && after.receivedTime.nanos < query.from.nanos)
            || after.receivedTime.seconds > query.through.seconds
            || (after.receivedTime.seconds == query.through.seconds
                && after.receivedTime.nanos >= query.through.nanos)) return std::nullopt;
        if (events) query.eventAfter = history::EventHistoryCursor{
            after.receivedTime, after.nodeId, after.streamId, after.sequence};
        else query.after = std::move(after);
    }
    return query;
}

struct TrendQuery
{
    QString projectId;
    QStringList pointIds;
    realtime::UtcInstant from;
    realtime::UtcInstant through;
    qsizetype maximumSamples = 0;
    qsizetype perPoint = 0;
    bool preserveBreaks = false;
};

std::optional<TrendQuery> parseTrendQuery(const transport::HttpRequest &request)
{
    if (!request.body.isEmpty() || request.query.size() > 650) return std::nullopt;
    const auto fields = request.query.split(u'&', Qt::KeepEmptyParts);
    if (fields.size() != 7 && fields.size() != 8) return std::nullopt;
    const QSet<QString> keys{QStringLiteral("projectId"), QStringLiteral("pointIds"),
        QStringLiteral("fromSeconds"), QStringLiteral("fromNanos"),
        QStringLiteral("throughSeconds"), QStringLiteral("throughNanos"),
        QStringLiteral("maxSamples"), QStringLiteral("sampling")};
    QHash<QString, QString> values;
    for (const auto &field : fields) {
        const qsizetype split = field.indexOf(u'=');
        if (split <= 0 || field.indexOf(u'=', split + 1) >= 0) return std::nullopt;
        const QString key = field.left(split);
        if (!keys.contains(key) || values.contains(key)) return std::nullopt;
        values.insert(key, QUrl::fromPercentEncoding(field.mid(split + 1).toLatin1()));
    }
    static const QRegularExpression id(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    static const QRegularExpression signedNumber(QStringLiteral("^-?(0|[1-9][0-9]*)$"));
    static const QRegularExpression unsignedNumber(QStringLiteral("^(0|[1-9][0-9]*)$"));
    TrendQuery query;
    query.projectId = values.value(QStringLiteral("projectId"));
    query.pointIds = values.value(QStringLiteral("pointIds")).split(u',', Qt::KeepEmptyParts);
    const QString sampling = values.value(QStringLiteral("sampling"), QStringLiteral("raw"));
    if (sampling != QStringLiteral("raw")
        && sampling != QStringLiteral("preserveBreaks")) return std::nullopt;
    query.preserveBreaks = sampling == QStringLiteral("preserveBreaks");
    if (!id.match(query.projectId).hasMatch()
        || query.pointIds.isEmpty() || query.pointIds.size() > 4) return std::nullopt;
    QSet<QString> seen;
    for (const auto &pointId : query.pointIds) {
        if (!id.match(pointId).hasMatch() || seen.contains(pointId)) return std::nullopt;
        seen.insert(pointId);
    }
    const auto seconds = [&](QStringView key, qint64 *output) {
        const QString input = values.value(key.toString());
        if (!signedNumber.match(input).hasMatch()) return false;
        bool ok = false;
        *output = input.toLongLong(&ok);
        return ok;
    };
    const auto nanos = [&](QStringView key, quint32 *output) {
        const QString input = values.value(key.toString());
        if (!unsignedNumber.match(input).hasMatch()) return false;
        bool ok = false;
        *output = input.toUInt(&ok);
        return ok && *output < 1000000000;
    };
    bool limitOk = false;
    const QString limit = values.value(QStringLiteral("maxSamples"));
    query.maximumSamples = unsignedNumber.match(limit).hasMatch()
        ? limit.toInt(&limitOk) : 0;
    if (!seconds(u"fromSeconds", &query.from.seconds)
        || !nanos(u"fromNanos", &query.from.nanos)
        || !seconds(u"throughSeconds", &query.through.seconds)
        || !nanos(u"throughNanos", &query.through.nanos)
        || !limitOk || query.maximumSamples < query.pointIds.size()
        || query.maximumSamples > 200
        || query.from.seconds > query.through.seconds
        || (query.from.seconds == query.through.seconds
            && query.from.nanos >= query.through.nanos)) return std::nullopt;
    query.perPoint = query.maximumSamples / query.pointIds.size();
    return query;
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

QJsonObject instant(realtime::UtcInstant value)
{
    return {{QStringLiteral("seconds"), QString::number(value.seconds)},
            {QStringLiteral("nanos"), static_cast<int>(value.nanos)}};
}

history::HistorySampleCursor cursorOf(const history::HistorySample &sample)
{
    return {sample.point.receivedTime, sample.identity.nodeId,
            sample.identity.instanceId, sample.identity.streamId,
            sample.sessionEpoch, sample.sequence};
}

bool cursorBefore(const history::HistorySampleCursor &left,
                  const history::HistorySampleCursor &right)
{
    return std::tie(left.receivedTime.seconds, left.receivedTime.nanos,
                    left.nodeId, left.instanceId, left.streamId,
                    left.sessionEpoch, left.sequence)
         < std::tie(right.receivedTime.seconds, right.receivedTime.nanos,
                    right.nodeId, right.instanceId, right.streamId,
                    right.sessionEpoch, right.sequence);
}

QJsonObject cursorJson(const history::HistorySampleCursor &cursor)
{
    return {{QStringLiteral("seconds"), QString::number(cursor.receivedTime.seconds)},
            {QStringLiteral("nanos"), static_cast<int>(cursor.receivedTime.nanos)},
            {QStringLiteral("nodeId"), cursor.nodeId},
            {QStringLiteral("instanceId"), cursor.instanceId},
            {QStringLiteral("streamId"), cursor.streamId},
            {QStringLiteral("sessionEpoch"), QString::number(cursor.sessionEpoch)},
            {QStringLiteral("sequence"), QString::number(cursor.sequence)}};
}

bool validRows(const QVector<history::HistorySample> &rows,
               const HistoryQuery &query)
{
    if (rows.size() > query.limit) return false;
    auto previous = query.after;
    for (const auto &sample : rows) {
        const auto position = cursorOf(sample);
        if (sample.identity.projectId != query.projectId
            || sample.point.pointId != query.pointId
            || position.receivedTime.seconds < query.from.seconds
            || (position.receivedTime.seconds == query.from.seconds
                && position.receivedTime.nanos < query.from.nanos)
            || position.receivedTime.seconds > query.through.seconds
            || (position.receivedTime.seconds == query.through.seconds
                && position.receivedTime.nanos >= query.through.nanos)
            || (previous && !cursorBefore(*previous, position))) return false;
        previous = position;
    }
    return true;
}

QJsonObject sampleJson(const history::HistorySample &sample)
{
    return {{QStringLiteral("nodeId"), sample.identity.nodeId},
            {QStringLiteral("instanceId"), sample.identity.instanceId},
            {QStringLiteral("configRevision"), sample.identity.configRevision},
            {QStringLiteral("streamId"), sample.identity.streamId},
            {QStringLiteral("sessionEpoch"), QString::number(sample.sessionEpoch)},
            {QStringLiteral("sequence"), QString::number(sample.sequence)},
            {QStringLiteral("point"), pointStateJson(sample.point)}};
}

}  // namespace

namespace {
history::EventHistoryCursor eventCursor(const history::EventHistorySample &sample)
{
    const auto received = sample.event.value("receivedTime").toObject();
    return {{received.value("seconds").toString().toLongLong(),
        static_cast<quint32>(received.value("nanos").toInteger())},
        sample.stream.nodeId, sample.stream.streamId,
        sample.event.value("sequence").toString().toULongLong()};
}
bool eventBefore(const history::EventHistoryCursor &a, const history::EventHistoryCursor &b)
{
    return std::tie(a.receivedTime.seconds, a.receivedTime.nanos, a.nodeId, a.streamId, a.sequence)
        < std::tie(b.receivedTime.seconds, b.receivedTime.nanos, b.nodeId, b.streamId, b.sequence);
}
QJsonObject eventCursorJson(const history::EventHistoryCursor &cursor)
{
    return {{"seconds", QString::number(cursor.receivedTime.seconds)},
        {"nanos", static_cast<int>(cursor.receivedTime.nanos)}, {"nodeId", cursor.nodeId},
        {"streamId", cursor.streamId}, {"sequence", QString::number(cursor.sequence)}};
}
transport::HttpResponse eventHistoryResponse(const transport::HttpRequest &context,
    const HistoryQuery &query, const HistoryQuery &bounded,
    const HistoryQueryHttpApi::EventReader &reader)
{
    const auto unavailable = [&] { return error(context, 503,
        QStringLiteral("HISTORY_QUERY_UNAVAILABLE"), QStringLiteral("事件历史查询暂不可用")); };
    if (!reader) return unavailable();
    const auto rows = reader(bounded);
    if (!rows || rows.value().size() > bounded.limit) return unavailable();
    std::optional<history::EventHistoryCursor> previous = query.eventAfter;
    QJsonArray samples;
    const bool truncated = rows.value().size() > query.limit;
    const qsizetype count = std::min(rows.value().size(), query.limit);
    for (qsizetype i = 0; i < rows.value().size(); ++i) {
        const auto &sample = rows.value().at(i);
        QByteArray encoded;
        if (!integration::forward_::EventHistorySampleCodec::encode(sample, &encoded)
            || sample.stream.projectId != query.projectId
            || sample.event.value("pointId") != query.pointId) return unavailable();
        const auto cursor = eventCursor(sample);
        const auto time = std::tie(cursor.receivedTime.seconds, cursor.receivedTime.nanos);
        if (time < std::tie(query.from.seconds, query.from.nanos)
            || time >= std::tie(query.through.seconds, query.through.nanos)
            || (previous && !eventBefore(*previous, cursor))) return unavailable();
        previous = cursor;
        if (i < count) samples.append(QJsonObject{{"projectId", sample.stream.projectId},
            {"nodeId", sample.stream.nodeId}, {"streamId", sample.stream.streamId},
            {"event", sample.event}});
    }
    return response({{"schemaVersion", 1}, {"projectId", query.projectId},
        {"pointId", query.pointId}, {"from", instant(query.from)},
        {"through", instant(query.through)}, {"truncated", truncated},
        {"nextAfter", truncated ? QJsonValue(eventCursorJson(eventCursor(rows.value().at(count - 1))))
            : QJsonValue(QJsonValue::Null)}, {"samples", samples}});
}
} // namespace

HistoryQueryHttpApi::HistoryQueryHttpApi(identity::BoundedAuthenticationWorker &auth,
                                         Reader reader, QObject *parent)
    : QObject(parent), m_auth(auth), m_reader(std::move(reader))
{
    m_pool.setMaxThreadCount(2);
    m_pool.setExpiryTimeout(-1);
}

HistoryQueryHttpApi::~HistoryQueryHttpApi() { stop(); }

void HistoryQueryHttpApi::resume()
{
    QMutexLocker lock(&m_mutex);
    m_stopping = false;
}

void HistoryQueryHttpApi::stop()
{
    {
        QMutexLocker lock(&m_mutex);
        m_stopping = true;
    }
    m_pool.waitForDone();
}

qsizetype HistoryQueryHttpApi::inFlight() const
{
    QMutexLocker lock(&m_mutex);
    return m_inFlight;
}

quint64 HistoryQueryHttpApi::rejectedCount() const
{
    QMutexLocker lock(&m_mutex);
    return m_rejected;
}

QFuture<transport::HttpResponse> HistoryQueryHttpApi::query(
    const transport::HttpRequest &request) { return queryImpl(request, false); }

QFuture<transport::HttpResponse> HistoryQueryHttpApi::queryEvents(
    const transport::HttpRequest &request) { return queryImpl(request, true); }

QFuture<transport::HttpResponse> HistoryQueryHttpApi::queryImpl(
    const transport::HttpRequest &request, bool events)
{
    const auto parsed = parseQuery(request, events);
    if (!parsed) return QtFuture::makeReadyValueFuture(error(request, 400,
        QStringLiteral("HISTORY_QUERY_INVALID"), QStringLiteral("历史查询参数无效")));
    const QByteArray token = sessionCookie(request);
    if (token.isEmpty()) return QtFuture::makeReadyValueFuture(error(request, 401,
        QStringLiteral("AUTH_SESSION_INVALID"), QStringLiteral("登录会话无效或已过期")));
    auto current = m_auth.submit(identity::CurrentSessionRequest{
        QString::fromLatin1(token), {}, false});
    if (!current.accepted()) return QtFuture::makeReadyValueFuture(error(request, 503,
        QStringLiteral("AUTH_UNAVAILABLE"), QStringLiteral("认证服务暂不可用")));
    const transport::HttpRequest context{request.method, request.path, {}, {}, {},
                                          request.requestId, {}};
    auto promise = std::make_shared<QPromise<transport::HttpResponse>>();
    promise->start();
    auto future = promise->future();
    current.result.then(this, [this, promise, context, query = *parsed, events]
                        (identity::CurrentSessionResult result) {
        auto fail = [&](int status, QString code, QString message) {
            promise->addResult(error(context, status, std::move(code), std::move(message)));
            promise->finish();
        };
        if (result.outcome == identity::CurrentSessionOutcome::InvalidSession) {
            fail(401, QStringLiteral("AUTH_SESSION_INVALID"), QStringLiteral("登录会话无效或已过期"));
            return;
        }
        if (!result.succeeded() || !result.evaluatedAtUtc.isValid()
            || result.evaluatedAtUtc.timeSpec() != Qt::UTC) {
            fail(503, QStringLiteral("AUTH_UNAVAILABLE"), QStringLiteral("认证服务暂不可用"));
            return;
        }
        const auto &session = *result.success;
        identity::ResourceContext resource;
        resource.projectId = query.projectId;
        resource.scopeIds.insert(identity::ScopeType::Point, query.pointId);
        if (session.authorization.authzVersion == 0
            || session.authorization.authzVersion != session.user.authzVersion
            || identity::SessionTokenService{}.evaluate(
                   session.session, session.user, result.evaluatedAtUtc)
                   != identity::SessionState::Active
            || !identity::AuthorizationEvaluator{}.allows(
                session.user.userId, session.authorization.bindings,
                QStringLiteral("history.read"), resource, result.evaluatedAtUtc)) {
            fail(403, QStringLiteral("HISTORY_ACCESS_DENIED"), QStringLiteral("无权读取该点位历史"));
            return;
        }
        bool rejected = false;
        {
            QMutexLocker lock(&m_mutex);
            if (m_stopping || m_inFlight >= MaximumInFlight) {
                ++m_rejected;
                rejected = true;
            } else ++m_inFlight;
        }
        if (rejected) {
            fail(503, QStringLiteral("HISTORY_QUERY_UNAVAILABLE"),
                 QStringLiteral("历史查询繁忙或正在停止"));
            return;
        }
        m_pool.start([this, promise, context, query, events] {
            HistoryQuery bounded = query;
            bounded.limit += 1;
            if (events) {
                promise->addResult(eventHistoryResponse(context, query, bounded, m_eventReader));
                promise->finish();
                QMutexLocker lock(&m_mutex);
                --m_inFlight;
                return;
            }
            const auto rows = m_reader(bounded);
            if (!rows || !validRows(rows.value(), bounded)) {
                promise->addResult(error(context, 503,
                    QStringLiteral("HISTORY_QUERY_UNAVAILABLE"),
                    QStringLiteral("历史查询暂不可用")));
            } else {
                QJsonArray samples;
                const bool truncated = rows.value().size() > query.limit;
                const qsizetype count = std::min(rows.value().size(), query.limit);
                for (qsizetype i = 0; i < count; ++i) {
                    samples.append(sampleJson(rows.value().at(i)));
                }
                promise->addResult(response({{QStringLiteral("schemaVersion"), 1},
                    {QStringLiteral("projectId"), query.projectId},
                    {QStringLiteral("pointId"), query.pointId},
                    {QStringLiteral("from"), instant(query.from)},
                    {QStringLiteral("through"), instant(query.through)},
                    {QStringLiteral("truncated"), truncated},
                    {QStringLiteral("nextAfter"), truncated
                        ? QJsonValue(cursorJson(cursorOf(rows.value().at(count - 1))))
                        : QJsonValue(QJsonValue::Null)},
                    {QStringLiteral("samples"), samples}}));
            }
            promise->finish();
            QMutexLocker lock(&m_mutex);
            --m_inFlight;
        });
    });
    return future;
}

QFuture<transport::HttpResponse> HistoryQueryHttpApi::trends(
    const transport::HttpRequest &request)
{
    const auto parsed = parseTrendQuery(request);
    if (!parsed) return QtFuture::makeReadyValueFuture(error(request, 400,
        QStringLiteral("HISTORY_TREND_QUERY_INVALID"), QStringLiteral("多点历史查询参数无效")));
    const QByteArray token = sessionCookie(request);
    if (token.isEmpty()) return QtFuture::makeReadyValueFuture(error(request, 401,
        QStringLiteral("AUTH_SESSION_INVALID"), QStringLiteral("登录会话无效或已过期")));
    auto current = m_auth.submit(identity::CurrentSessionRequest{
        QString::fromLatin1(token), {}, false});
    if (!current.accepted()) return QtFuture::makeReadyValueFuture(error(request, 503,
        QStringLiteral("AUTH_UNAVAILABLE"), QStringLiteral("认证服务暂不可用")));
    const transport::HttpRequest context{request.method, request.path, {}, {}, {},
                                          request.requestId, {}};
    auto promise = std::make_shared<QPromise<transport::HttpResponse>>();
    promise->start();
    auto future = promise->future();
    current.result.then(this, [this, promise, context, query = *parsed]
                        (identity::CurrentSessionResult result) {
        auto fail = [&](int status, QString code, QString message) {
            promise->addResult(error(context, status, std::move(code), std::move(message)));
            promise->finish();
        };
        if (result.outcome == identity::CurrentSessionOutcome::InvalidSession) {
            fail(401, QStringLiteral("AUTH_SESSION_INVALID"),
                 QStringLiteral("登录会话无效或已过期"));
            return;
        }
        if (!result.succeeded() || !result.evaluatedAtUtc.isValid()
            || result.evaluatedAtUtc.timeSpec() != Qt::UTC) {
            fail(503, QStringLiteral("AUTH_UNAVAILABLE"),
                 QStringLiteral("认证服务暂不可用"));
            return;
        }
        const auto &session = *result.success;
        if (session.authorization.authzVersion == 0
            || session.authorization.authzVersion != session.user.authzVersion
            || identity::SessionTokenService{}.evaluate(
                   session.session, session.user, result.evaluatedAtUtc)
                   != identity::SessionState::Active) {
            fail(403, QStringLiteral("HISTORY_ACCESS_DENIED"),
                 QStringLiteral("无权读取该点集历史"));
            return;
        }
        for (const auto &pointId : query.pointIds) {
            identity::ResourceContext resource;
            resource.projectId = query.projectId;
            resource.scopeIds.insert(identity::ScopeType::Point, pointId);
            if (!identity::AuthorizationEvaluator{}.allows(
                    session.user.userId, session.authorization.bindings,
                    QStringLiteral("history.read"), resource, result.evaluatedAtUtc)) {
                fail(403, QStringLiteral("HISTORY_ACCESS_DENIED"),
                     QStringLiteral("无权读取该点集历史"));
                return;
            }
        }
        bool rejected = false;
        {
            QMutexLocker lock(&m_mutex);
            if (m_stopping || m_inFlight >= MaximumInFlight) {
                ++m_rejected;
                rejected = true;
            } else ++m_inFlight;
        }
        if (rejected) {
            fail(503, QStringLiteral("HISTORY_TREND_UNAVAILABLE"),
                 QStringLiteral("多点历史查询繁忙或正在停止"));
            return;
        }
        m_pool.start([this, promise, context, query] {
            QJsonArray series;
            int failureStatus = 0;
            QString failureCode;
            QString failureMessage;
            for (const auto &pointId : query.pointIds) {
                HistoryQuery part{query.projectId, pointId, query.from,
                    query.through, query.preserveBreaks
                        ? history::HistoryTrendReducer::MaximumInputSamples + 1
                        : query.perPoint + 1, std::nullopt};
                const auto rows = m_reader(part);
                if (!rows || !validRows(rows.value(), part)) {
                    failureStatus = 503;
                    failureCode = QStringLiteral("HISTORY_TREND_UNAVAILABLE");
                    failureMessage = QStringLiteral("多点历史查询暂不可用");
                    break;
                }
                QJsonArray samples;
                QJsonObject item{{QStringLiteral("pointId"), pointId}};
                if (query.preserveBreaks) {
                    if (rows.value().size() > history::HistoryTrendReducer::MaximumInputSamples) {
                        failureStatus = 409;
                        failureCode = QStringLiteral("HISTORY_TREND_WINDOW_TOO_DENSE");
                        failureMessage = QStringLiteral("时间窗样本超过有界扫描范围，请缩小时间窗");
                        break;
                    }
                    QVector<qsizetype> selected;
                    const auto outcome = history::HistoryTrendReducer::select(
                        rows.value(), query.perPoint, &selected);
                    if (outcome != history::TrendReductionOutcome::Reduced) {
                        failureStatus = outcome == history::TrendReductionOutcome::InsufficientBudget
                            ? 422 : 503;
                        failureCode = outcome == history::TrendReductionOutcome::InsufficientBudget
                            ? QStringLiteral("HISTORY_TREND_BUDGET_INSUFFICIENT")
                            : QStringLiteral("HISTORY_TREND_UNAVAILABLE");
                        failureMessage = outcome == history::TrendReductionOutcome::InsufficientBudget
                            ? QStringLiteral("关键变化超过返回预算，请缩小点集或时间窗")
                            : QStringLiteral("多点历史查询暂不可用");
                        break;
                    }
                    for (const qsizetype index : selected)
                        samples.append(sampleJson(rows.value().at(index)));
                    item.insert(QStringLiteral("truncated"), false);
                    item.insert(QStringLiteral("scannedCount"),
                                static_cast<int>(rows.value().size()));
                } else {
                    const bool truncated = rows.value().size() > query.perPoint;
                    const qsizetype count = std::min(rows.value().size(), query.perPoint);
                    for (qsizetype i = 0; i < count; ++i)
                        samples.append(sampleJson(rows.value().at(i)));
                    item.insert(QStringLiteral("truncated"), truncated);
                }
                item.insert(QStringLiteral("samples"), samples);
                series.append(item);
            }
            if (failureStatus) {
                promise->addResult(error(context, failureStatus,
                    std::move(failureCode), std::move(failureMessage)));
            } else {
                promise->addResult(response({{QStringLiteral("schemaVersion"), 1},
                    {QStringLiteral("projectId"), query.projectId},
                    {QStringLiteral("from"), instant(query.from)},
                    {QStringLiteral("through"), instant(query.through)},
                    {QStringLiteral("sampling"), query.preserveBreaks
                        ? QStringLiteral("preserveBreaks") : QStringLiteral("raw")},
                    {QStringLiteral("requestedMaxSamples"), static_cast<int>(query.maximumSamples)},
                    {QStringLiteral("limitPerPoint"), static_cast<int>(query.perPoint)},
                    {QStringLiteral("series"), series}}));
            }
            promise->finish();
            QMutexLocker lock(&m_mutex);
            --m_inFlight;
        });
    });
    return future;
}

}  // namespace powercommscada::app
