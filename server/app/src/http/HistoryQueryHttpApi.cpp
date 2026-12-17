#include "powercommscada/app/HistoryQueryHttpApi.h"

#include "powercommscada/app/AuthenticationHttpApi.h"
#include "powercommscada/app/RealtimePointHttpApi.h"
#include "powercommscada/app/SessionHttpSecurity.h"
#include "powercommscada/history/HistoryTrendReducer.h"
#include "powercommscada/integration/forward/EventHistorySampleCodec.h"
#include "powercommscada/identity/AuthenticationWorker.h"
#include "powercommscada/identity/Authorization.h"
#include "powercommscada/identity/Session.h"

#include <QJsonArray>
#include <QCoreApplication>
#include <QJsonDocument>
#include <QDeadlineTimer>
#include <QJsonObject>
#include <QHash>
#include <QMutexLocker>
#include <QPromise>
#include <QRegularExpression>
#include <QSet>
#include <QStringList>
#include <QUrl>
#include <QThread>
#include <QFutureWatcher>

#include <algorithm>
#include <memory>
#include <optional>
#include <tuple>
#include <limits>

namespace powercommscada::app {
namespace {

std::optional<HistoryQuery> parseQuery(const transport::HttpRequest &request, bool events)
{
    if (!request.body.isEmpty() || request.query.size() > 900) return std::nullopt;
    const auto fields = request.query.split(u'&', Qt::KeepEmptyParts);
    if (fields.size() > 14) return std::nullopt;
    QHash<QString, QString> values;
    QSet<QString> keys{QStringLiteral("projectId"), QStringLiteral("pointId"),
        QStringLiteral("fromSeconds"), QStringLiteral("fromNanos"),
        QStringLiteral("throughSeconds"), QStringLiteral("throughNanos"),
        QStringLiteral("limit"), QStringLiteral("afterSeconds"),
        QStringLiteral("afterNanos"), QStringLiteral("afterNodeId"),
        QStringLiteral("afterInstanceId"), QStringLiteral("afterStreamId"),
        QStringLiteral("afterSessionEpoch"), QStringLiteral("afterSequence"),QStringLiteral("afterSourceKind"),QStringLiteral("afterExecutionId")};
    if (events) { keys.insert(QStringLiteral("order"));keys.remove(QStringLiteral("afterSourceKind"));keys.remove(QStringLiteral("afterExecutionId"));keys.remove(QStringLiteral("afterInstanceId"));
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
    query.newestFirst = events && values.value(QStringLiteral("order")) == u"desc";
    const auto fieldCount = fields.size() - (query.newestFirst ? 1 : 0)
        + (query.newestFirst && !values.contains(QStringLiteral("pointId")) ? 1 : 0);
    if ((values.contains(QStringLiteral("order")) && !query.newestFirst)
        || (fieldCount != 7 && fieldCount != (events ? 12 : 14) && (events || fieldCount != 12))
        || !id.match(query.projectId).hasMatch()
        || (!id.match(query.pointId).hasMatch() && !(query.newestFirst && !values.contains(QStringLiteral("pointId")))))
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
    if (fieldCount == 7) {
        if (values.contains(QStringLiteral("afterSeconds"))
            || values.contains(QStringLiteral("afterNanos"))
            || values.contains(QStringLiteral("afterNodeId"))
            || values.contains(QStringLiteral("afterInstanceId"))
            || values.contains(QStringLiteral("afterStreamId"))
            || values.contains(QStringLiteral("afterSessionEpoch"))
            || values.contains(QStringLiteral("afterSequence"))) return std::nullopt;
    } else if(!events&&values.contains("afterSourceKind")) {
        history::HistorySampleCursor after;after.sourceKind=QStringLiteral("calculated");after.executionId=values["afterExecutionId"];
        bool sequenceOk=false;after.sequence=values["afterSequence"].toULongLong(&sequenceOk);
        if(fields.size()!=12||values["afterSourceKind"]!=u"calculated"||!id.match(after.executionId).hasMatch()||!sequenceOk||!after.sequence||QString::number(after.sequence)!=values["afterSequence"]
            ||!parseSeconds(u"afterSeconds",&after.receivedTime.seconds)||!parseNanos(u"afterNanos",&after.receivedTime.nanos)
            ||std::tie(after.receivedTime.seconds,after.receivedTime.nanos)<std::tie(query.from.seconds,query.from.nanos)||std::tie(after.receivedTime.seconds,after.receivedTime.nanos)>=std::tie(query.through.seconds,query.through.nanos))return std::nullopt;
        query.after=after;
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

bool boundedWindow(realtime::UtcInstant from, realtime::UtcInstant through, qint64 maximum = 31LL * 86400)
{
    if (through.seconds < std::numeric_limits<qint64>::min() + maximum) return true;
    if (from.seconds < through.seconds - maximum) return false;
    const auto delta = through.seconds - from.seconds;
    return delta < maximum || (delta == maximum && through.nanos <= from.nanos);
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
    history::HistorySampleCursor result{sample.point.receivedTime, sample.identity.nodeId,sample.identity.instanceId,sample.identity.streamId,sample.sessionEpoch,sample.sequence};
    if(sample.calculated){result.sourceKind=QStringLiteral("calculated");result.executionId=(*sample.calculated)["executionId"].toString();}return result;
}

bool cursorBefore(const history::HistorySampleCursor &left,
                  const history::HistorySampleCursor &right)
{
    const auto a=std::tuple(left.receivedTime.seconds,left.receivedTime.nanos,left.sourceKind==u"calculated"),b=std::tuple(right.receivedTime.seconds,right.receivedTime.nanos,right.sourceKind==u"calculated");
    if(a!=b)return a<b;if(left.sourceKind==u"calculated")return std::tie(left.executionId,left.sequence)<std::tie(right.executionId,right.sequence);
    return std::tie(left.nodeId,left.instanceId,left.streamId,left.sessionEpoch,left.sequence)<std::tie(right.nodeId,right.instanceId,right.streamId,right.sessionEpoch,right.sequence);
}

QJsonObject cursorJson(const history::HistorySampleCursor &cursor)
{
    if(cursor.sourceKind==u"calculated")return {{"seconds",QString::number(cursor.receivedTime.seconds)},{"nanos",int(cursor.receivedTime.nanos)},{"sourceKind","calculated"},{"executionId",cursor.executionId},{"sequence",QString::number(cursor.sequence)}};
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
        QByteArray checked;
        if (!history::HistorySampleCodec::encode(sample,&checked)||sample.identity.projectId != query.projectId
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
    if(sample.calculated)return *sample.calculated;
    return {{QStringLiteral("nodeId"), sample.identity.nodeId},
            {QStringLiteral("instanceId"), sample.identity.instanceId},
            {QStringLiteral("configRevision"), sample.identity.configRevision},
            {QStringLiteral("streamId"), sample.identity.streamId},
            {QStringLiteral("sessionEpoch"), QString::number(sample.sessionEpoch)},
            {QStringLiteral("sequence"), QString::number(sample.sequence)},
            {QStringLiteral("point"), pointStateJson(sample.point)}};
}

void collectCalculated(const QVector<history::HistorySample> &rows,const std::shared_ptr<QHash<QString,QStringList>> &groups) {
    if(!groups)return;for(const auto &sample:rows)if(sample.calculated){auto &ids=(*groups)[sample.point.pointId];for(const auto &value:(*sample.calculated)["dependencies"].toArray())if(!ids.contains(value.toString()))ids.append(value.toString());}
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
    const HistoryQueryHttpApi::EventReader &reader, bool includeIngress = false)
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
            || (!query.pointId.isEmpty() && sample.event.value("pointId") != query.pointId)) return unavailable();
        const auto cursor = eventCursor(sample);
        const auto time = std::tie(cursor.receivedTime.seconds, cursor.receivedTime.nanos);
        if (time < std::tie(query.from.seconds, query.from.nanos)
            || time >= std::tie(query.through.seconds, query.through.nanos)
            || (previous && !(query.newestFirst ? eventBefore(cursor, *previous)
                                                 : eventBefore(*previous, cursor)))) return unavailable();
        previous = cursor;
        if (i < count) {
            QJsonObject row{{"projectId",sample.stream.projectId},{"nodeId",sample.stream.nodeId},
                {"streamId",sample.stream.streamId},{"event",sample.event}};
            if (query.newestFirst) {
                if (!sample.pointName.isEmpty()) row["pointName"]=sample.pointName;
                if (!sample.pointUnit.isEmpty()) row["pointUnit"]=sample.pointUnit;
                if (!sample.pointStateSemantics.isEmpty()) row["pointStateSemantics"]=sample.pointStateSemantics;
            }
            if (includeIngress) row["centerIngestedAt"]=sample.centerIngestedAt
                ? QJsonValue(instant(*sample.centerIngestedAt)) : QJsonValue(QJsonValue::Null);
            samples.append(row);
        }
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
    m_retentionTimer.setTimerType(Qt::PreciseTimer);
    m_retentionTimer.setInterval(history::RetentionTaskBudget::MinimumChunkIntervalMilliseconds);
    connect(&m_retentionTimer,&QTimer::timeout,this,&HistoryQueryHttpApi::runRetentionTasks);m_retentionTimer.start();
}

HistoryQueryHttpApi::~HistoryQueryHttpApi() { stop(); }

void HistoryQueryHttpApi::resume()
{
    m_retentionTimer.start();
    QMutexLocker lock(&m_mutex);
    m_stopping = false;
}

void HistoryQueryHttpApi::stop()
{
    m_retentionTimer.stop();m_retentionRuns.clear();
    {
        QMutexLocker lock(&m_mutex);
        m_stopping = true;
        m_retentionSlots.clear();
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

QFuture<transport::HttpResponse> HistoryQueryHttpApi::readAuthorized(
    const transport::HttpRequest &request, QString projectId, QStringList pointIds,
    bool trend, ReadOperation operation, QString exportPermission,
    std::shared_ptr<identity::CurrentSessionResult> sessionSink,
    std::shared_ptr<QHash<QString,QStringList>> calculatedClosures,
    std::shared_ptr<QStringList> listedEventPoints)
{
    const auto context = session_http::responseContext(request);
    auto token = sessionCookie(request);
    if (token.isEmpty()) return QtFuture::makeReadyValueFuture(error(context, 401,
        QStringLiteral("AUTH_SESSION_INVALID"), QStringLiteral("登录会话无效或已过期")));
    const auto unavailable = [context, trend] {
        return error(context, 503, trend ? QStringLiteral("HISTORY_TREND_UNAVAILABLE")
            : QStringLiteral("HISTORY_QUERY_UNAVAILABLE"), QStringLiteral("历史查询暂不可用"));
    };
    {
        QMutexLocker lock(&m_mutex);
        if (m_stopping || m_inFlight >= MaximumInFlight) {
            ++m_rejected;
            session_http::wipe(token);
            return QtFuture::makeReadyValueFuture(unavailable());
        }
        ++m_inFlight;
    }
    auto promise = std::make_shared<QPromise<transport::HttpResponse>>();
    promise->start();
    auto future = promise->future();
    // Admission, including queue time and authorization waits, is one bounded task.
    const QDeadlineTimer deadline(MaximumTaskMilliseconds);
    m_pool.start([this, promise, context, projectId = std::move(projectId),
                  pointIds = std::move(pointIds), operation = std::move(operation),
                  unavailable, deadline, listedEventPoints=std::move(listedEventPoints),
                  calculatedClosures=std::move(calculatedClosures), sessionSink = std::move(sessionSink), exportPermission = std::move(exportPermission), rawToken = QString::fromLatin1(token)]() mutable {
        struct TaskEnd {
            HistoryQueryHttpApi *self;
            QString &token;
            ~TaskEnd() {
                session_http::wipe(token);
                QMutexLocker lock(&self->m_mutex);
                --self->m_inFlight;
            }
        } end{this, rawToken};
        QVector<identity::ScopeGraphStamp> scopeStamps;
        identity::CurrentSessionResult latestScopeSession;
        bool authorizationUnavailable=false;
        const Reauthorize authorize = [&]() -> std::optional<transport::HttpResponse> {
            const auto authUnavailable = [&] {
                authorizationUnavailable=true;
                return error(context, 503, QStringLiteral("AUTH_UNAVAILABLE"),
                    QStringLiteral("认证服务暂不可用"));
            };
            {
                QMutexLocker lock(&m_mutex);
                if (m_stopping || deadline.hasExpired()) return unavailable();
            }
            if(authorizationUnavailable)return authUnavailable();
            identity::CurrentSessionResult current;
            try {
                auto submitted = m_auth.submit(identity::CurrentSessionRequest{rawToken, {}, false});
                if (!submitted.accepted()) return authUnavailable();
                QDeadlineTimer wait(std::min(MaximumAuthenticationWaitMilliseconds, deadline.remainingTime()));
                while (!submitted.result.isFinished() && !wait.hasExpired()) QThread::msleep(2);
                if (wait.hasExpired() || !submitted.result.isFinished()
                    || submitted.result.isCanceled()) return authUnavailable();
                current = submitted.result.result();
            } catch (...) { return authUnavailable(); }
            if (current.outcome == identity::CurrentSessionOutcome::InvalidSession)
                return error(context, 401, QStringLiteral("AUTH_SESSION_INVALID"),
                    QStringLiteral("登录会话无效或已过期"));
            const auto now = QDateTime::currentDateTimeUtc();
            const auto age = current.evaluatedAtUtc.msecsTo(now);
            if (!current.succeeded() || !current.evaluatedAtUtc.isValid()
                || current.evaluatedAtUtc.timeSpec() != Qt::UTC
                || age < 0 || age > MaximumAuthenticationWaitMilliseconds)
                return authUnavailable();
            const auto &session = *current.success;
            if (identity::SessionTokenService{}.evaluate(session.session, session.user, now)
                != identity::SessionState::Active)
                return error(context, 401, QStringLiteral("AUTH_SESSION_INVALID"),
                    QStringLiteral("登录会话无效或已过期"));
            if (session.authorization.authzVersion == 0
                || session.authorization.authzVersion != session.user.authzVersion)
                return authUnavailable();
            if (!m_scopeAccess.capture(projectId, scopeStamps) || !m_scopeAccess.current(scopeStamps))
                return error(context, 403, QStringLiteral("HISTORY_ACCESS_DENIED"), QStringLiteral("点位范围尚不可用"));
            if (listedEventPoints) {
                const identity::AuthorizationEvaluator evaluator;
                QVector<identity::RoleBinding> projectBindings;
                for (const auto &binding : session.authorization.bindings)
                    if (binding.projectId==projectId) projectBindings.append(binding);
                if (!evaluator.allowsInAnyScope(session.user.userId, projectBindings, u"history.read", now))
                    return error(context,403,"HISTORY_ACCESS_DENIED","无权读取事件历史");
                if (latestScopeSession.succeeded() &&
                    latestScopeSession.success->authorization.authzVersion != session.authorization.authzVersion)
                    return error(context,403,"SCOPE_CHANGED","授权范围已变化，请重新读取");
                for (const auto &id : *listedEventPoints)
                    if (!m_scopeAccess.allows(session.user.userId, session.authorization.bindings,
                                               u"history.read", projectId, id, now))
                        return error(context,403,"SCOPE_CHANGED","授权范围已变化，请重新读取");
            } else if(pointIds.isEmpty()){
                if(!exportPermission.startsWith(u"history.retention."))return error(context,403,"HISTORY_ACCESS_DENIED","请求缺少点范围");
                const identity::ResourceContext resource{projectId,{{identity::ScopeType::Project,projectId}}};const identity::AuthorizationEvaluator evaluator;bool allowed=false;
                for(const auto &binding:session.authorization.bindings){if(binding.scopeType!=identity::ScopeType::Project)continue;const QVector<identity::RoleBinding> one{binding};if(evaluator.allows(session.user.userId,one,u"history.read",resource,now)&&evaluator.allows(session.user.userId,one,exportPermission,resource,now)&&(exportPermission!=u"history.retention.execute"||evaluator.allows(session.user.userId,one,u"history.retention.manage",resource,now))){allowed=true;break;}}
                if(!allowed)return error(context,403,"HISTORY_ACCESS_DENIED","无权管理工程保留范围");
            }
            for (const auto &pointId : pointIds) {
                bool allowed = false;
                if(calculatedClosures&&calculatedClosures->contains(pointId)) {
                    QStringList ids=calculatedClosures->value(pointId);ids.prepend(pointId);
                    const identity::AuthorizationEvaluator evaluator;
                    for(const auto &binding:session.authorization.bindings){const QVector<identity::RoleBinding> one{binding};bool covers=true;
                        for(const auto &id:ids){const auto resource=m_scopeAccess.point(projectId,id);
                            if(!resource||(exportPermission.isEmpty()?!m_scopeAccess.allows(session.user.userId,one,u"history.read",projectId,id,now):!evaluator.allows(session.user.userId,one,u"history.read",*resource,now)||!evaluator.allows(session.user.userId,one,exportPermission,*resource,now))){covers=false;break;}}
                        if(covers){allowed=true;break;}
                    }
                }
                else if (exportPermission.isEmpty()) allowed = m_scopeAccess.allows(session.user.userId,
                    session.authorization.bindings, u"history.read", projectId, pointId, now);
                else if (const auto resource = m_scopeAccess.point(projectId, pointId)) {
                    const identity::AuthorizationEvaluator evaluator;
                    const QString read = exportPermission == u"event.export" ? QStringLiteral("event.read") : QStringLiteral("history.read");
                    for (const auto &binding : session.authorization.bindings) {
                        if (exportPermission.startsWith(u"history.retention.") && binding.scopeType != identity::ScopeType::Project) continue;
                        const QVector<identity::RoleBinding> one{binding};
                        if (evaluator.allows(session.user.userId, one, read, *resource, now)
                            && evaluator.allows(session.user.userId, one, exportPermission, *resource, now)
                            && (exportPermission != u"history.retention.execute" || evaluator.allows(session.user.userId,one,u"history.retention.manage",*resource,now))) { allowed = true; break; }
                    }
                }
                if (!allowed)
                    return error(context, 403, QStringLiteral("HISTORY_ACCESS_DENIED"),
                        QStringLiteral("无权读取请求点位的历史"));
            }
            {
                QMutexLocker lock(&m_mutex);
                if (m_stopping || deadline.hasExpired()) return unavailable();
            }
            latestScopeSession = current;
            if(sessionSink)*sessionSink=current;
            return std::nullopt;
        };
        transport::HttpResponse result = unavailable();
        try {
            if (const auto denied = authorize()) result = *denied;
            else {
                try { if (operation) result = operation(authorize); }
                catch (...) { result = unavailable(); }
                // Errors, cursors, empty pages and reduced series also require a fresh grant.
                if (const auto denied = authorize()) result = *denied;
            }
        } catch (...) { result = unavailable(); }
        if (exportPermission.endsWith(u".export") && result.status == 200 && latestScopeSession.succeeded()) {
            identity::audit::AuditEvent audit;
            audit.projectId = projectId; audit.actorId = latestScopeSession.success->user.userId;
            audit.action = exportPermission; audit.subjectType = QStringLiteral("point");
            audit.subjectId = pointIds.value(0); audit.outcome = QStringLiteral("success");
            audit.moduleId = QStringLiteral("history"); audit.occurredAtUtc = QDateTime::currentDateTimeUtc();
            audit.context.requestId = context.requestId;
            audit.context.sessionId = latestScopeSession.success->session.sessionId;
            audit.context.authzVersion = latestScopeSession.success->user.authzVersion;
            if (!m_exportAuditor || !m_exportAuditor(audit)) result = error(context, 503,
                QStringLiteral("HISTORY_EXPORT_AUDIT_UNAVAILABLE"), QStringLiteral("导出审计未完成"));
            else if (const auto denied = authorize()) result = *denied;
        }
        if (latestScopeSession.succeeded() && !m_scopeAccess.protect(result, latestScopeSession, scopeStamps))
            result = error(context, 403, QStringLiteral("SCOPE_CHANGED"), QStringLiteral("授权范围已变化，请重新读取"));
        promise->addResult(std::move(result));
        promise->finish();
    });
    session_http::wipe(token);
    return future;
}

QFuture<transport::HttpResponse> HistoryQueryHttpApi::queryImpl(
    const transport::HttpRequest &request, bool events)
{
    const auto parsed = parseQuery(request, events);
    if (!parsed) return QtFuture::makeReadyValueFuture(error(request, 400,
        QStringLiteral("HISTORY_QUERY_INVALID"), QStringLiteral("历史查询参数无效")));
    const auto context = session_http::responseContext(request);
    auto closures=std::make_shared<QHash<QString,QStringList>>();
    const bool allEvents = events && parsed->pointId.isEmpty();
    auto listed = allEvents ? std::make_shared<QStringList>() : nullptr;
    auto session = allEvents ? std::make_shared<identity::CurrentSessionResult>() : nullptr;
    return readAuthorized(request, parsed->projectId, allEvents ? QStringList{} : QStringList{parsed->pointId}, false,
        [this, context, query = *parsed, events, closures, listed, session](const Reauthorize &authorize) {
            HistoryQuery bounded = query;
            bounded.limit += 1;
            if (events) {
                if (listed) {
                    const auto &grant = *session->success;
                    const auto evaluatedAt = session->evaluatedAtUtc;
                    bounded.canReadEventPoint = [&](QStringView id) {
                        return m_scopeAccess.allows(grant.user.userId, grant.authorization.bindings,
                            u"history.read", query.projectId, id, evaluatedAt);
                    };
                }
                auto answer=eventHistoryResponse(context,query,bounded,m_eventReader,true);
                if(answer.status!=200)return answer;
                if (listed) {
                    auto body=QJsonDocument::fromJson(answer.body).object();
                    for (const auto &row : body["samples"].toArray()) {
                        const auto id=row.toObject()["event"].toObject()["pointId"].toString();
                        if (!listed->contains(id)) listed->append(id);
                    }
                    body["retainedFrom"]=QJsonValue::Null;
                    return response(body);
                }
                auto lower=retainedFrom(query,true);if(!lower)return error(context,503,QStringLiteral("HISTORY_RETENTION_UNAVAILABLE"),QStringLiteral("历史保留边界不可用"));
                auto body=QJsonDocument::fromJson(answer.body).object();
                if (lower.value().isObject()) {
                    const auto floor=lower.value().toObject();
                    const auto beforeFloor=[&](realtime::UtcInstant time) {
                        return std::pair{time.seconds,time.nanos}
                            < std::pair{floor["seconds"].toString().toLongLong(),quint32(floor["nanos"].toInt())};
                    };
                    const auto samples=body["samples"].toArray();
                    const auto first=samples.isEmpty() ? QJsonObject{}
                        : samples.at(query.newestFirst ? samples.size()-1 : 0).toObject()["event"].toObject()["receivedTime"].toObject();
                    if ((query.eventAfter && beforeFloor(query.eventAfter->receivedTime)) ||
                         (!first.isEmpty() && beforeFloor({first["seconds"].toString().toLongLong(),quint32(first["nanos"].toInt())})))
                        return error(context,409,QStringLiteral("HISTORY_EVENT_CURSOR_EXPIRED"),
                            QStringLiteral("SOE 保留起点已变化，请重新查询，从当前保留范围读取。"));
                }
                body["retainedFrom"]=lower.value();return response(body);
            }
            if (!m_reader) return error(context, 503, QStringLiteral("HISTORY_QUERY_UNAVAILABLE"),
                QStringLiteral("历史查询暂不可用"));
            const auto rows = m_reader(bounded);
            if (!rows || !validRows(rows.value(), bounded))
                return error(context, 503, QStringLiteral("HISTORY_QUERY_UNAVAILABLE"),
                    QStringLiteral("历史查询暂不可用"));
            collectCalculated(rows.value(),closures);if(const auto denied=authorize())return *denied;
            auto lower=retainedFrom(query,false);if(!lower)return error(context,503,QStringLiteral("HISTORY_RETENTION_UNAVAILABLE"),QStringLiteral("历史保留边界不可用"));
            QJsonArray samples;
            const bool truncated = rows.value().size() > query.limit;
            const qsizetype count = std::min(rows.value().size(), query.limit);
            for (qsizetype i = 0; i < count; ++i) samples.append(sampleJson(rows.value().at(i)));
            return response({{QStringLiteral("schemaVersion"), 1},
                {QStringLiteral("projectId"), query.projectId},
                {QStringLiteral("pointId"), query.pointId},
                {QStringLiteral("from"), instant(query.from)},
                {QStringLiteral("through"), instant(query.through)},
                {QStringLiteral("truncated"), truncated},
                {QStringLiteral("nextAfter"), truncated
                    ? QJsonValue(cursorJson(cursorOf(rows.value().at(count - 1))))
                    : QJsonValue(QJsonValue::Null)},
                {QStringLiteral("retainedFrom"),lower.value()}, {QStringLiteral("samples"), samples}});
        }, {}, session, closures, listed);
}

persistence::DbResult<QJsonValue> HistoryQueryHttpApi::retainedFrom(const HistoryQuery &query,bool events)
{
    using R=persistence::DbResult<QJsonValue>;
    if(!m_retentionBackend)return R::success(QJsonValue(QJsonValue::Null)); // legacy test hosts without retention storage
    auto repository=m_retentionBackend();if(!repository)return R::failure(repository.error());
    auto state=repository.value()->boundary({query.projectId,query.pointId,events?QStringLiteral("soe"):QStringLiteral("history")});
    if(!state)return R::failure(state.error());return R::success(state.value().value("retainedFrom"));
}
QFuture<transport::HttpResponse> HistoryQueryHttpApi::retention(const transport::HttpRequest &request)
{
    const auto context=session_http::responseContext(request);const bool write=request.method==u"POST";
    QJsonObject body;
    if(write) {
        if(!request.query.isEmpty()||request.body.size()>8192||!session_http::contentTypeIsJson(request)||!session_http::originAllowed(request,m_retentionPolicy))
            return QtFuture::makeReadyValueFuture(error(context,403,QStringLiteral("HISTORY_RETENTION_ORIGIN_REJECTED"),QStringLiteral("保留请求来源无效")));
        auto raw=sessionCookie(request);auto expected=session_http::csrfToken(raw);auto supplied=request.headers.value("x-csrf-token").toLatin1();
        const bool csrf=!raw.isEmpty()&&session_http::constantTimeEqual(expected,supplied);session_http::wipe(raw);session_http::wipe(expected);session_http::wipe(supplied);
        if(!csrf)return QtFuture::makeReadyValueFuture(error(context,403,QStringLiteral("AUTH_CSRF_REJECTED"),QStringLiteral("请求校验失败")));
        const auto doc=QJsonDocument::fromJson(request.body);if(!doc.isObject())return QtFuture::makeReadyValueFuture(error(context,400,QStringLiteral("HISTORY_RETENTION_INVALID"),QStringLiteral("保留请求格式无效")));body=doc.object();
    } else {
        if(request.method!=u"GET"||!request.body.isEmpty()||request.query.size()>512)return QtFuture::makeReadyValueFuture(error(context,400,QStringLiteral("HISTORY_RETENTION_INVALID"),QStringLiteral("保留查询无效")));
        for(const auto &field:request.query.split('&')) {const auto pair=field.split('=');if(pair.size()!=2||body.contains(pair[0]))return QtFuture::makeReadyValueFuture(error(context,400,QStringLiteral("HISTORY_RETENTION_INVALID"),QStringLiteral("保留查询无效")));body[pair[0]]=QUrl::fromPercentEncoding(pair[1].toLatin1());}
    }
    const history::HistoryRetentionKey key{body["projectId"].toString(),body["pointId"].toString(),body["kind"].toString()};
    const QString action=write?body["action"].toString():body.contains("operationId")?QStringLiteral("operation"):QStringLiteral("inspect");
    QSet<QString> required{"projectId","pointId","kind"};if(write){required.insert("schemaVersion");required.insert("action");}
    if(action==u"configure")required.unite({"expectedRowVersion","enabled","retentionDays"});
    else if(action==u"prepare")required.unite({"expectedRowVersion","operationId"});
    else if(action==u"execute"||action==u"operation")required.insert("operationId");
    else if(action!=u"inspect")required.clear();
    const auto names=body.keys();bool numberOk=true;quint64 expectedVersion=0;
    if(body.contains("expectedRowVersion")){expectedVersion=body["expectedRowVersion"].toString().toULongLong(&numberOk);numberOk=numberOk&&QString::number(expectedVersion)==body["expectedRowVersion"].toString();}
    static const QRegularExpression id(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9_.:-]{0,63}\\z"));
    if(!history::validateHistoryRetentionKey(key)||required.isEmpty()||QSet<QString>(names.begin(),names.end())!=required||!numberOk
        ||(write&&body["schemaVersion"]!=QJsonValue(1))||((action==u"execute"||action==u"prepare"||action==u"operation")&&!id.match(body["operationId"].toString()).hasMatch())
        ||(action==u"configure"&&(!body["enabled"].isBool()||body["retentionDays"].toDouble()!=body["retentionDays"].toInt()||body["retentionDays"].toInt()<1||body["retentionDays"].toInt()>36500)))
        return QtFuture::makeReadyValueFuture(error(context,400,QStringLiteral("HISTORY_RETENTION_INVALID"),QStringLiteral("保留字段或版本无效")));
    auto session=std::make_shared<identity::CurrentSessionResult>();
    return readAuthorized(request,key.projectId,{key.pointId},false,[this,context,key,action,body,expectedVersion,session](const Reauthorize &reauthorize) {
        if(!m_retentionBackend)return error(context,503,QStringLiteral("HISTORY_RETENTION_UNAVAILABLE"),QStringLiteral("保留仓储未装配"));
        auto repository=m_retentionBackend();if(!repository)return error(context,503,QStringLiteral("HISTORY_RETENTION_UNAVAILABLE"),QStringLiteral("保留仓储不可用"));
        const history::HistoryRetentionAuthorizer authorize=[reauthorize,session] {
            history::HistoryRetentionAuthorization result;if(reauthorize()||!session->succeeded())return result;
            result.actorId=session->success->user.userId;result.sessionId=session->success->session.sessionId;result.authzVersion=session->success->user.authzVersion;result.allowed=true;return result;
        };
        if(action==u"execute"||action==u"operation") {
            auto original=repository.value()->operation(key.projectId,body["operationId"].toString());
            if(!original)return error(context,original.error().code==persistence::DbErrorCode::NotFound?404:503,QStringLiteral("HISTORY_RETENTION_OPERATION_UNAVAILABLE"),QStringLiteral("原操作尚不可用"));
            if(original.value()["pointId"]!=key.pointId||original.value()["kind"]!=key.kind)return error(context,403,QStringLiteral("HISTORY_RETENTION_SCOPE_MISMATCH"),QStringLiteral("操作范围不匹配"));
        }
        persistence::DbResult<QJsonObject> result=action==u"inspect"?repository.value()->inspect(key)
            :action==u"operation"?repository.value()->operation(key.projectId,body["operationId"].toString())
            :action==u"configure"?repository.value()->configure(key,expectedVersion,body["enabled"].toBool(),quint32(body["retentionDays"].toInt()),authorize)
            :action==u"prepare"?repository.value()->prepare(key,body["operationId"].toString(),expectedVersion,authorize)
            :repository.value()->execute(key.projectId,body["operationId"].toString(),authorize);
        if(!result) {const auto &failure=result.error();const int status=failure.code==persistence::DbErrorCode::PermissionDenied?403:failure.code==persistence::DbErrorCode::Conflict?409:failure.code==persistence::DbErrorCode::NotFound?404:503;return error(context,status,failure.diagnosticCode,failure.userMessage);}
        if(action==u"operation"||action==u"execute")if(result.value()["pointId"]!=key.pointId||result.value()["kind"]!=key.kind)return error(context,403,QStringLiteral("HISTORY_RETENTION_SCOPE_MISMATCH"),QStringLiteral("操作范围不匹配"));
        return response({{"schemaVersion",1},{"projectId",key.projectId},{"pointId",key.pointId},{"kind",key.kind},{"result",result.value()}});
    },action==u"execute"?QStringLiteral("history.retention.execute"):QStringLiteral("history.retention.manage"),session);
}

QFuture<transport::HttpResponse> HistoryQueryHttpApi::aggregate(const transport::HttpRequest &request)
{
    auto stripped = request; QStringList fields; quint32 bucketSeconds=0,gapSeconds=0;
    bool valid=true;
    for(const auto &field:request.query.split('&')) {
        const auto pair=field.split('=');
        if(pair.size()==2&&(pair[0]==u"bucketSeconds"||pair[0]==u"gapSeconds")) {
            bool ok=false;const auto number=pair[1].toUInt(&ok);
            auto &target=pair[0]==u"bucketSeconds"?bucketSeconds:gapSeconds;
            if(target||!ok||!number||QString::number(number)!=pair[1])valid=false;
            target=number;
        } else fields.append(field);
    }
    stripped.query=fields.join('&');const auto parsed=parseQuery(stripped,false);
    if(!valid||!parsed||parsed->after||parsed->limit!=ExportPageRows||!bucketSeconds||!gapSeconds
        ||bucketSeconds>history::HistoryTrendReducer::MaximumAggregateBucketSeconds
        ||gapSeconds>history::HistoryTrendReducer::MaximumAggregateWindowSeconds
        ||!boundedWindow(parsed->from,parsed->through,history::HistoryTrendReducer::MaximumAggregateWindowSeconds))return QtFuture::makeReadyValueFuture(error(request,400,
            QStringLiteral("HISTORY_AGGREGATE_INVALID"),QStringLiteral("聚合参数无效")));
    const auto context=session_http::responseContext(request);
    auto closures=std::make_shared<QHash<QString,QStringList>>();
    return readAuthorized(request,parsed->projectId,{parsed->pointId},false,
        [this,context,query=*parsed,bucketSeconds,gapSeconds,closures](const Reauthorize &authorize) {
            const auto unavailable=[&] {return error(context,503,QStringLiteral("HISTORY_AGGREGATE_UNAVAILABLE"),QStringLiteral("聚合快照未完成"));};
            if(!m_snapshotReader)return unavailable();
            QDeadlineTimer deadline(ExportScanMilliseconds);
            auto created=m_snapshotReader();if(!created)return unavailable();auto reader=created.takeValue();
            HistoryQuery part=query;part.limit=ExportPageRows+1;
            QVector<history::HistorySample> samples;qsizetype bytes=0;bool complete=false;
            for(qsizetype page=0;page<MaximumExportPages&&!complete;++page) {
                if(const auto denied=authorize())return *denied;
                if(deadline.hasExpired())return unavailable();
                auto rows=reader(part);if(!rows||!validRows(rows.value(),part))return unavailable();
                collectCalculated(rows.value(),closures);if(const auto denied=authorize())return *denied;
                complete=rows.value().size()<=ExportPageRows;
                const auto count=std::min(rows.value().size(),ExportPageRows);
                for(qsizetype i=0;i<count;++i) {
                    QByteArray encoded;if(!history::HistorySampleCodec::encode(rows.value()[i],&encoded))return unavailable();
                    bytes+=encoded.size();if(bytes>MaximumExportBytes)return error(context,413,QStringLiteral("HISTORY_AGGREGATE_BUDGET"),QStringLiteral("聚合输入超预算"));
                    samples.append(rows.value()[i]);
                }
                if(!complete)part.after=cursorOf(rows.value()[count-1]);
                if(deadline.hasExpired())return unavailable();
            }
            if(!complete)return error(context,413,QStringLiteral("HISTORY_AGGREGATE_BUDGET"),QStringLiteral("聚合输入超过64页"));
            QVector<history::HistoryAggregateBucket> buckets;
            auto outcome=history::HistoryTrendReducer::aggregate(samples,query.from,query.through,bucketSeconds,gapSeconds,&buckets);
            if(outcome!=history::TrendReductionOutcome::Reduced)return error(context,422,QStringLiteral("HISTORY_AGGREGATE_BUDGET"),QStringLiteral("桶数、类型或断点超过预算，请调整范围"));
            QJsonArray result;
            for(const auto &bucket:buckets) {
                QJsonArray segments;
                for(const auto &segment:bucket.segments) {
                    QJsonArray representatives;for(const auto &sample:segment.representatives)representatives.append(sampleJson(sample));
                    segments.append(QJsonObject{{"count",QString::number(segment.count)},{"numeric",segment.numeric},
                        {"minimum",segment.minimum?QJsonValue(sampleJson(*segment.minimum)):QJsonValue(QJsonValue::Null)},
                        {"maximum",segment.maximum?QJsonValue(sampleJson(*segment.maximum)):QJsonValue(QJsonValue::Null)},
                        {"representatives",representatives}});
                }
                result.append(QJsonObject{{"from",instant(bucket.from)},{"through",instant(bucket.through)},
                    {"count",QString::number(bucket.count)},{"missing",bucket.count==0},{"segments",segments}});
            }
            if(const auto denied=authorize())return *denied;
            auto lower=retainedFrom(query,false);if(!lower)return unavailable();
            auto answer=response({{"schemaVersion",1},{"projectId",query.projectId},{"pointId",query.pointId},{"retainedFrom",lower.value()},
                {"from",instant(query.from)},{"through",instant(query.through)},{"timeBasis",closures->isEmpty()?"received":"receivedOrCalculated"},
                {"snapshotConsistency","repeatableRead"},{"complete",true},{"bucketSeconds",int(bucketSeconds)},
                {"maximumGapSeconds",int(gapSeconds)},{"scannedCount",QString::number(samples.size())},{"buckets",result}});
            if(answer.body.size()>MaximumExportBytes)return error(context,413,QStringLiteral("HISTORY_AGGREGATE_BUDGET"),QStringLiteral("聚合输出超预算"));
            return answer;
        }, {}, {}, closures);
}

QFuture<transport::HttpResponse> HistoryQueryHttpApi::exportPoints(const transport::HttpRequest &request)
{ return exportQuery(request, false); }
QFuture<transport::HttpResponse> HistoryQueryHttpApi::exportEvents(const transport::HttpRequest &request)
{ return exportQuery(request, true); }
QFuture<transport::HttpResponse> HistoryQueryHttpApi::exportQuery(const transport::HttpRequest &request, bool events)
{
    const auto parsed = parseQuery(request, events);
    if (!parsed || parsed->newestFirst || parsed->after || parsed->eventAfter || parsed->limit != ExportPageRows
        || !boundedWindow(parsed->from, parsed->through))
        return QtFuture::makeReadyValueFuture(error(request, 400, QStringLiteral("HISTORY_EXPORT_INVALID"), QStringLiteral("导出须从头查询且不超过31天")));
    const auto context = session_http::responseContext(request);
    auto closures=std::make_shared<QHash<QString,QStringList>>();
    return readAuthorized(request, parsed->projectId, {parsed->pointId}, false,
        [this, context, query = *parsed, events,closures](const Reauthorize &authorize) {
            const auto unavailable = [&] { return error(context, 503, QStringLiteral("HISTORY_EXPORT_UNAVAILABLE"), QStringLiteral("历史一致快照导出未完成")); };
            QDeadlineTimer deadline(ExportScanMilliseconds);
            Reader raw; EventReader soe;
            if (events) {
                if (!m_snapshotEvents) return unavailable();
                auto created = m_snapshotEvents(); if (!created) return unavailable(); soe = created.takeValue();
            } else {
                if (!m_snapshotReader) return unavailable();
                auto created = m_snapshotReader(); if (!created) return unavailable(); raw = created.takeValue();
            }
            QJsonArray samples;
            qsizetype bytes = 4096, pageCount = 0;
            HistoryQuery part = query; part.limit = ExportPageRows + 1;
            bool complete = false;
            while (!complete && pageCount < MaximumExportPages) {
                if (deadline.hasExpired()) return error(context, 503, QStringLiteral("HISTORY_EXPORT_BUDGET"), QStringLiteral("导出超过扫描时间预算"));
                if (const auto denied = authorize()) return *denied;
                QJsonArray page;
                if (events) {
                    // Reuse the same strict event codec/range/order validation as the read API.
                    HistoryQuery requested = part; requested.limit = ExportPageRows;
                    auto pageResponse = eventHistoryResponse(context, requested, part, soe);
                    if (pageResponse.status != 200) return unavailable();
                    const auto body = QJsonDocument::fromJson(pageResponse.body).object();
                    page = body.value("samples").toArray();
                    complete = !body.value("truncated").toBool();
                    if (!complete) {
                        const auto cursor = body.value("nextAfter").toObject();
                        part.eventAfter = history::EventHistoryCursor{{cursor.value("seconds").toString().toLongLong(), quint32(cursor.value("nanos").toInt())}, cursor.value("nodeId").toString(), cursor.value("streamId").toString(), cursor.value("sequence").toString().toULongLong()};
                    }
                } else {
                    if (!raw) return unavailable();
                    auto rows = raw(part);
                    if (!rows || !validRows(rows.value(), part)) return unavailable();
                    collectCalculated(rows.value(),closures);if(const auto denied=authorize())return *denied;
                    complete = rows.value().size() <= ExportPageRows;
                    const auto count = std::min(rows.value().size(), ExportPageRows);
                    for (qsizetype i=0; i<count; ++i) page.append(sampleJson(rows.value().at(i)));
                    if (!complete) part.after = cursorOf(rows.value().at(count-1));
                }
                ++pageCount;
                bytes += QJsonDocument(page).toJson(QJsonDocument::Compact).size();
                if (deadline.hasExpired() || bytes > MaximumExportBytes) return error(context, 413, QStringLiteral("HISTORY_EXPORT_BUDGET"), QStringLiteral("导出超过预算，请缩小时间范围"));
                for (const auto &sample : page) samples.append(sample);
            }
            if (!complete) return error(context, 413, QStringLiteral("HISTORY_EXPORT_BUDGET"), QStringLiteral("导出超过64页，请缩小时间范围"));
            if (const auto denied = authorize()) return *denied;
            auto lower=retainedFrom(query,events);if(!lower)return unavailable();
            auto result = response({{"schemaVersion",1},{"retainedFrom",lower.value()},{"kind",events?"soe":"history"},{"projectId",query.projectId},{"pointId",query.pointId},
                {"from",instant(query.from)},{"through",instant(query.through)},{"timeZone","UTC"},{"timeBasis",closures->isEmpty()?"received":"receivedOrCalculated"},
                {"generatedAt",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
                {"producerVersion",QCoreApplication::applicationVersion().isEmpty()?QStringLiteral("development"):QCoreApplication::applicationVersion()},
                {"complete",true},{"snapshotConsistency","repeatableRead"},{"pageCount",int(pageCount)},
                {"sampleCount",int(samples.size())},{"samples",samples}});
            if (result.body.size() > MaximumExportBytes) return error(context,413,QStringLiteral("HISTORY_EXPORT_BUDGET"),QStringLiteral("导出超过字节预算"));
            result.headers.push_back({QByteArrayLiteral("Content-Disposition"),events?QByteArrayLiteral("attachment; filename=\"soe-history-snapshot.json\""):QByteArrayLiteral("attachment; filename=\"history-snapshot.json\"")});
            return result;
        }, events?QStringLiteral("event.export"):QStringLiteral("history.export"), {}, closures);
}

QFuture<transport::HttpResponse> HistoryQueryHttpApi::trends(
    const transport::HttpRequest &request)
{
    const auto parsed = parseTrendQuery(request);
    if (!parsed) return QtFuture::makeReadyValueFuture(error(request, 400,
        QStringLiteral("HISTORY_TREND_QUERY_INVALID"), QStringLiteral("多点历史查询参数无效")));
    const auto context = session_http::responseContext(request);
    auto closures=std::make_shared<QHash<QString,QStringList>>();
    return readAuthorized(request, parsed->projectId, parsed->pointIds, true,
        [this, context, query = *parsed,closures](const Reauthorize &authorize) {
            QJsonArray series;
            for (const auto &pointId : query.pointIds) {
                // Stop before reading another point if any part of the request loses authorization.
                if (const auto denied = authorize()) return *denied;
                HistoryQuery part{query.projectId, pointId, query.from,
                    query.through, query.preserveBreaks
                        ? history::HistoryTrendReducer::MaximumInputSamples + 1
                        : query.perPoint + 1, std::nullopt};
                if (!m_reader) return error(context, 503, QStringLiteral("HISTORY_TREND_UNAVAILABLE"),
                    QStringLiteral("多点历史查询暂不可用"));
                const auto rows = m_reader(part);
                if (!rows || !validRows(rows.value(), part))
                    return error(context, 503, QStringLiteral("HISTORY_TREND_UNAVAILABLE"),
                        QStringLiteral("多点历史查询暂不可用"));
                collectCalculated(rows.value(),closures);if(const auto denied=authorize())return *denied;
                QJsonArray samples;
                QJsonObject item{{QStringLiteral("pointId"), pointId}};
                if (query.preserveBreaks) {
                    if (rows.value().size() > history::HistoryTrendReducer::MaximumInputSamples)
                        return error(context, 409, QStringLiteral("HISTORY_TREND_WINDOW_TOO_DENSE"),
                            QStringLiteral("时间窗样本超过有界扫描范围，请缩小时间窗"));
                    QVector<qsizetype> selected;
                    const auto outcome = history::HistoryTrendReducer::select(rows.value(), query.perPoint, &selected);
                    if (outcome != history::TrendReductionOutcome::Reduced) {
                        const bool budget = outcome == history::TrendReductionOutcome::InsufficientBudget;
                        return error(context, budget ? 422 : 503,
                            budget ? QStringLiteral("HISTORY_TREND_BUDGET_INSUFFICIENT")
                                : QStringLiteral("HISTORY_TREND_UNAVAILABLE"),
                            budget ? QStringLiteral("关键变化超过返回预算，请缩小点集或时间窗")
                                : QStringLiteral("多点历史查询暂不可用"));
                    }
                    for (const qsizetype index : selected) samples.append(sampleJson(rows.value().at(index)));
                    item.insert(QStringLiteral("truncated"), false);
                    item.insert(QStringLiteral("scannedCount"), static_cast<int>(rows.value().size()));
                } else {
                    const bool truncated = rows.value().size() > query.perPoint;
                    const qsizetype count = std::min(rows.value().size(), query.perPoint);
                    for (qsizetype i = 0; i < count; ++i) samples.append(sampleJson(rows.value().at(i)));
                    item.insert(QStringLiteral("truncated"), truncated);
                }
                auto lower=retainedFrom(part,false);if(!lower)return error(context,503,QStringLiteral("HISTORY_RETENTION_UNAVAILABLE"),QStringLiteral("历史保留边界不可用"));
                item.insert(QStringLiteral("retainedFrom"),lower.value());
                item.insert(QStringLiteral("samples"), samples);
                series.append(item);
            }
            return response({{QStringLiteral("schemaVersion"), 1},
                {QStringLiteral("projectId"), query.projectId},
                {QStringLiteral("from"), instant(query.from)},
                {QStringLiteral("through"), instant(query.through)},
                {QStringLiteral("sampling"), query.preserveBreaks
                    ? QStringLiteral("preserveBreaks") : QStringLiteral("raw")},
                {QStringLiteral("requestedMaxSamples"), static_cast<int>(query.maximumSamples)},
                {QStringLiteral("limitPerPoint"), static_cast<int>(query.perPoint)},
                {QStringLiteral("series"), series}});
        }, {}, {}, closures);
}

#include "HistoryRetentionTasks.inc"

} // namespace powercommscada::app
