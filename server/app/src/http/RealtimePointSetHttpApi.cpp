#include "PointReadingJson_p.h"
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

constexpr qsizetype MaximumHomeSummaryPoints = 2000;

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
    return readPoints(request, *query, ReadContext::PointSet);
}
QFuture<transport::HttpResponse> RealtimePointSetHttpApi::summarize(const transport::HttpRequest &request)
{
    const auto invalid = [&] { return session_http::ready(error(request,400,"POINT_SUMMARY_INVALID","点组摘要参数无效或超出预算")); };
    if (request.method!="GET" || !request.body.isEmpty() || request.query.size()>32768) return invalid();
    QMap<QString,QString> parameters;
    for(const auto &field:request.query.split('&')) {
        const auto separator=field.indexOf('=');
        if(separator<=0 || field.indexOf('=',separator+1)>=0) return invalid();
        const auto name=field.left(separator);
        const auto value=decode(field.mid(separator+1));
        if(!value || parameters.contains(name) || (name!="projectId"&&name!="revisionId"&&name!="groups")) return invalid();
        parameters.insert(name,*value);
    }
    if(parameters.size()!=3) return invalid();
    RealtimePointSetQuery query;
    query.projectId=parameters["projectId"];
    query.expectedRevision=parameters["revisionId"];
    static const QRegularExpression id("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$");
    if (!id.match(query.projectId).hasMatch() || !id.match(query.expectedRevision).hasMatch()) return invalid();
    QJsonParseError failure;
    const auto raw=parameters["groups"];
    if(raw.contains('\\'))return invalid();
    const auto document=QJsonDocument::fromJson(raw.toUtf8(),&failure);
    if(failure.error!=QJsonParseError::NoError || !document.isArray() || document.array().isEmpty() || document.array().size()>64) return invalid();
    QSet<QString> references;qsizetype fields=2*document.array().size();
    for(const auto &value:document.array()) {
        const auto group=value.toObject();const auto key=group["key"].toString();
        if(group.size()!=2 || !id.match(key).hasMatch() || query.summaryGroups.contains(key) || !group["points"].isArray() || group["points"].toArray().isEmpty()) return invalid();
        QSet<QString> local;
        for(const auto &entry:group["points"].toArray()) {
            fields+=2;
            const auto point=entry.toObject();const auto node=point["nodeId"].toString(),pointId=point["pointId"].toString();
            const auto ref=node+"/"+pointId;
            if(point.size()!=2 || !id.match(node).hasMatch() || !id.match(pointId).hasMatch() || local.contains(ref)) return invalid();
            local.insert(ref);query.summaryGroups[key].append({node,pointId});
            if(!references.contains(ref)){references.insert(ref);query.points.append({node,pointId});}
            if(references.size()>128) return invalid();
        }
    }
    if(raw.count(QRegularExpression(QStringLiteral("\"[^\"]*\"\\s*:")))!=fields)return invalid();
    return readPoints(request, query, ReadContext::PointSet);
}

QFuture<transport::HttpResponse> RealtimePointSetHttpApi::summarizeHome(
    const transport::HttpRequest &request, const AuthenticationHttpPolicy &policy)
{
    session_http::CookieResult session;
    if (auto rejection = session_http::readMutationSession(request, policy, session))
        return session_http::ready(std::move(*rejection));
    session_http::wipe(session.value);
    const auto invalid = [&] { return session_http::ready(error(request, 400,
        "POINT_SUMMARY_INVALID", "首页点组摘要参数无效或超出预算")); };
    if (request.method != "POST" || !request.query.isEmpty() || request.body.size() > 2 * 1024 * 1024
        || !session_http::contentTypeIsJson(request) || request.body.contains('\\')) return invalid();
    const auto body = QJsonDocument::fromJson(request.body).object();
    const auto groups = body["groups"].toArray();
    RealtimePointSetQuery query;
    query.projectId = body["projectId"].toString();
    query.expectedRevision = body["revisionId"].toString();
    static const QRegularExpression id("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$");
    if (body.size() != 4 || body["schemaVersion"] != QJsonValue(1)
        || !id.match(query.projectId).hasMatch() || !id.match(query.expectedRevision).hasMatch()
        || groups.isEmpty() || groups.size() > MaximumHomeSummaryPoints) return invalid();

    static const QSet<QString> kinds{"singlePoint", "doublePoint", "float64", "int64",
        "uint64", "decimal", "enumeration", "text"};
    GroupRequirements requirements;
    QSet<QString> references;
    qsizetype members = 0;
    qsizetype properties = 4;
    for (const auto &value : groups) {
        const auto group = value.toObject();
        const auto key = group["key"].toString();
        const auto points = group["points"].toArray();
        if (group.size() != 2 || !id.match(key).hasMatch() || requirements.contains(key)
            || points.isEmpty() || points.size() > 128) return invalid();
        members += points.size();
        if (members > 8000) return invalid();
        properties += group.size();
        auto &checks = requirements[key];
        for (const auto &entry : points) {
            const auto point = entry.toObject();
            const auto node = point["nodeId"].toString(), pointId = point["pointId"].toString();
            const auto ref = node + u'/' + pointId;
            const bool typed = point.contains("kinds");
            if (point.size() != (typed ? 5 : 4) || !id.match(node).hasMatch() || !id.match(pointId).hasMatch()
                || !id.match(point["bindingId"].toString()).hasMatch() || !id.match(point["channelId"].toString()).hasMatch()
                || checks.contains(ref)) return invalid();
            if (typed) {
                const auto accepted = point["kinds"].toArray();
                if (accepted.isEmpty() || accepted.size() > kinds.size()) return invalid();
                for (const auto &kind : accepted)
                    if (!kinds.contains(kind.toString())) return invalid();
            }
            properties += point.size();
            checks.insert(ref, point);
            query.summaryGroups[key].append({node, pointId});
            if (!references.contains(ref)) {
                references.insert(ref);
                query.points.append({node, pointId});
                if (references.size() > MaximumHomeSummaryPoints) return invalid();
            }
        }
    }
    static const QRegularExpression property(QStringLiteral("\"[^\"]*\"\\s*:"));
    if (QString::fromUtf8(request.body).count(property) != properties) return invalid();
    return readPoints(request, query, ReadContext::PointSet, std::move(requirements));
}

QFuture<transport::HttpResponse> RealtimePointSetHttpApi::latestScreenPoints(const transport::HttpRequest &request,
    const RealtimePointSetQuery &query, bool requiresEquipmentRead)
{
    if (query.points.size() > 288 || query.expectedRevision.isEmpty() || !query.summaryGroups.isEmpty())
        return session_http::ready(error(request, 400, "POINT_SET_QUERY_INVALID", "画面点集参数无效或超限"));
    return readPoints(request, query, requiresEquipmentRead ? ReadContext::EquipmentScreen : ReadContext::Screen);
}
QFuture<transport::HttpResponse> RealtimePointSetHttpApi::readPoints(const transport::HttpRequest &request,
    const RealtimePointSetQuery &resolved, ReadContext source, GroupRequirements requirements,
    std::shared_ptr<ReadTiming> timing)
{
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
        [this, pending, context, query = resolved, source, requirements = std::move(requirements), timing](
            identity::CurrentSessionResult result) {
        Q_ASSERT(QThread::currentThread() == thread());
        if (timing) {
            timing->sessionMicros = timing->elapsed.nsecsElapsed() / 1000;
            timing->sessionQueueMicros = result.queueMicros;
            timing->sessionBackendMicros = result.backendMicros;
        }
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
        const bool screen = source != ReadContext::PointSet;
        if(screen){
            identity::ResourceContext resource;resource.projectId=query.projectId;
            bool permitted=false;identity::AuthorizationEvaluator evaluator;
            for(const auto &binding:session.authorization.bindings) permitted |= evaluator.allows(session.user.userId,{binding},QStringLiteral("screen.view"),resource,now)
                && (source != ReadContext::EquipmentScreen
                    || evaluator.allows(session.user.userId,{binding},QStringLiteral("equipment.read"),resource,now));
            if(!permitted)return error(context,403,"SCREEN_ACCESS_DENIED","画面或设备授权失效");
        }
        QVector<identity::ScopeGraphStamp> scopeStamps;
        if (!m_scopeAccess.capture(query.projectId, scopeStamps))
            return error(context, 403, QStringLiteral("POINT_ACCESS_DENIED"), QStringLiteral("点位范围尚不可用"));
        if (!requirements.isEmpty() && scopeStamps.size() != 1)
            return error(context, 503, "POINT_SUMMARY_SCOPE_UNAVAILABLE", "首页摘要的发布范围尚不可用");
        const bool checkRevision = screen || !query.summaryGroups.isEmpty();
        if(checkRevision) for(const auto &stamp:scopeStamps)
            if(stamp.revisionId!=query.expectedRevision)
                return error(context,409,"REALTIME_ROUTE_CHANGED","运行版本已变化，请重新读取");
        for (const auto &reference : query.points) {
            if (!m_scopeAccess.allows(session.user.userId, session.authorization.bindings,
                u"point.read", query.projectId, reference.pointId, now))
                return error(context, 403, QStringLiteral("POINT_ACCESS_DENIED"),
                             QStringLiteral("无权读取请求点集"));
        }
        if (timing) timing->scopeMicros = timing->elapsed.nsecsElapsed() / 1000 - timing->sessionMicros;
        QHash<QString, realtime::PointPartitionView> snapshots;
        QHash<QString, QVector<QString>> requestedByNode;
        for (const auto &reference : query.points) requestedByNode[reference.nodeId].append(reference.pointId);
        QHash<QString, std::optional<realtime::PartitionedPointRead>> partitioned;
        QHash<QString, std::shared_ptr<realtime::PartitionedPointStore>> routedStores;
        QString fixedRevision;
        if (m_partitionedReader) for (auto it = requestedByNode.cbegin(); it != requestedByNode.cend(); ++it) {
            const auto route = m_partitionedReader(it.key(), query.projectId);
            if (!route) continue;
            const auto store = *route;
            routedStores.insert(it.key(), store);
            if (!store) { partitioned.insert(it.key(), std::nullopt); continue; }
            if(checkRevision && store->revisionId()!=query.expectedRevision)
                return error(context,409,"REALTIME_ROUTE_CHANGED","运行版本已变化，请重新读取");
            if (store->projectId() != query.projectId || store->nodeId() != it.key()
                || (!fixedRevision.isEmpty() && fixedRevision != store->revisionId()))
                return error(context, 503, QStringLiteral("REALTIME_ROUTE_CHANGED"), QStringLiteral("运行版本已变化，请重新读取"));
            fixedRevision = store->revisionId();
            const auto limit = !requirements.isEmpty() ? MaximumHomeSummaryPoints
                : !query.summaryGroups.isEmpty() ? 128 : screen ? 288 : MaximumPoints;
            partitioned.insert(it.key(), store->read(it.value(), limit, true));
        }
        QHash<QString, QHash<QString, realtime::PartitionPointRead>> routedPoints;
        for (auto it = partitioned.cbegin(); it != partitioned.cend(); ++it)
            if (it.value()) for (const auto &point : it.value()->points)
                routedPoints[it.key()].insert(point.pointId, point);
        QJsonArray output;bool coveredResponse=false;
        CurrentPointViews views;
        const auto addReading = [&coveredResponse](QJsonObject &item, const realtime::PointPartitionView &view,
                                                   const QString &id, CurrentPointViews *guard = nullptr,
                                                   realtime::UtcInstant *received = nullptr) {
            const auto reading = pointReadingJson(view, id, guard, received);
            if (reading.isEmpty()) return;
            item["availability"] = reading["availability"];
            if (!reading["point"].isNull()) item["state"] = reading;
            if (reading.contains("coverage")) {
                item["coverage"] = reading["coverage"];
                item["configRevision"] = view.identity().configRevision;
                coveredResponse = true;
            }
        };
        for (const auto &reference : query.points) {
            auto *received = timing && output.size() < MaximumPoints ? &timing->received[output.size()] : nullptr;
            if (!partitioned.contains(reference.nodeId) && !snapshots.contains(reference.nodeId))
                snapshots.insert(reference.nodeId, m_reader(reference.nodeId, query.projectId));
            QJsonObject item{{QStringLiteral("nodeId"), reference.nodeId},
                             {QStringLiteral("pointId"), reference.pointId},
                             {QStringLiteral("availability"), QStringLiteral("unavailable")},
                             {QStringLiteral("state"), QJsonValue::Null}};
            if (partitioned.contains(reference.nodeId)) {
                // Do not fall back to a legacy snapshot if a published route is
                // present but the point or its partition has no current value.
                const auto points = routedPoints.constFind(reference.nodeId);
                if (points != routedPoints.cend()) {
                    const auto found = points->constFind(reference.pointId);
                    if (found != points->cend()) {
                        const auto &entry = found.value();
                        if (!entry.cursor.partitionId.isEmpty()) item.insert(QStringLiteral("partition"), QJsonObject{
                            {QStringLiteral("partitionId"), entry.cursor.partitionId},
                            {QStringLiteral("planSha256"), QString::fromLatin1(entry.cursor.planSha256)},
                            {QStringLiteral("sessionEpoch"), QString::number(entry.cursor.sessionEpoch)},
                            {QStringLiteral("incarnation"), QString::number(entry.cursor.incarnation)}});
                        if (screen && entry.view) {
                            // A covered point may be stale or still awaiting its first value
                            // while other points in this partition are already current.
                            addReading(item, entry.view, reference.pointId);
                        } else if (entry.view && entry.value) {
                            item.insert(QStringLiteral("availability"), entry.view.availability() == realtime::PartitionAvailability::Current
                                ? QStringLiteral("current") : QStringLiteral("stale"));
                            item.insert(QStringLiteral("state"), pointReadingJson(
                                entry.view, entry.value->pointId, nullptr, received));
                        }
                    }
                }
                output.push_back(item);
                continue;
            }
            const auto snapshot = snapshots.value(reference.nodeId);
            if(checkRevision && snapshot && snapshot.identity().configRevision!=query.expectedRevision)
                return error(context,409,"REALTIME_ROUTE_CHANGED","运行版本已变化，请重新读取");
            if (snapshot && !fixedRevision.isEmpty() && snapshot.identity().configRevision != fixedRevision)
                return error(context, 503, QStringLiteral("REALTIME_ROUTE_CHANGED"), QStringLiteral("运行版本已变化，请重新读取"));
            if (snapshot && snapshot.identity().projectId == query.projectId && snapshot.identity().nodeId == reference.nodeId)
                addReading(item, snapshot, reference.pointId, m_outboundViewReader ? &views : nullptr, received);
            output.push_back(item);
        }
        QJsonObject body{{"schemaVersion",coveredResponse?2:1},{"projectId",query.projectId}};
        if(query.summaryGroups.isEmpty()) body["points"]=output;
        else {
            body["schemaVersion"]=1;
            QHash<QString,QJsonObject> current;
            for(const auto &value:output) {
                const auto item=value.toObject(),state=item["state"].toObject();
                if(!state.isEmpty() && state["configRevision"]!=query.expectedRevision)
                    return error(context,409,"REALTIME_ROUTE_CHANGED","运行版本已变化，请重新读取");
                const auto point=state["point"].toObject();
                const auto quality=point["quality"].toObject();
                if(item["availability"]=="current" && (requirements.isEmpty() || state["availability"]=="current")
                    && quality["validity"]=="good" && quality["freshness"]=="fresh"
                    && quality["test"]==false && quality["substituted"]==false)
                    current.insert(item["nodeId"].toString()+"/"+item["pointId"].toString(),point);
            }
            QJsonArray groups;
            for(auto it=query.summaryGroups.cbegin();it!=query.summaryGroups.cend();++it) {
                int valid=0;
                const auto checks = requirements.constFind(it.key());
                for (const auto &ref : it.value()) {
                    const auto key = ref.nodeId + u'/' + ref.pointId;
                    const auto point = current.constFind(key);
                    if (point == current.cend()) continue;
                    if (checks != requirements.cend()) {
                        const auto check = checks->value(key);
                        if ((*point)["bindingId"] != check["bindingId"] || (*point)["channelId"] != check["channelId"]
                            || (check.contains("kinds") && !check["kinds"].toArray().contains((*point)["value"].toObject()["kind"]))) continue;
                    }
                    ++valid;
                }
                groups.append(QJsonObject{{"key",it.key()},{"total",int(it.value().size())},{"current",valid},{"unknown",int(it.value().size())-valid}});
            }
            body["configRevision"]=query.expectedRevision;body["groups"]=groups;
        }
        auto response=transport::HttpResponse::json(body);
        if (response.body.size() > MaximumResponseBytes)
            return error(context, 503, QStringLiteral("REALTIME_RESPONSE_LIMIT"),
                         QStringLiteral("点集响应超出上限，请缩小页大小"));
        session_http::disableCaching(&response);
        if (!m_scopeAccess.protect(response, result, scopeStamps))
            return error(context, 403, QStringLiteral("SCOPE_CHANGED"), QStringLiteral("授权范围已变化，请重新读取"));
        if (!routedStores.isEmpty()) {
            const auto priorGuard = response.outboundGuard;
            const auto reader = m_partitionedReader;
            QHash<QString, QHash<QString, realtime::RuntimePartitionCursor>> cursors;
            for (auto node = partitioned.cbegin(); node != partitioned.cend(); ++node)
                if (node.value()) for (const auto &point : node.value()->points)
                    if (!point.cursor.partitionId.isEmpty() && point.cursor.sessionEpoch)
                        cursors[node.key()].insert(point.cursor.partitionId, point.cursor);
            const auto projectId = query.projectId;
            response.outboundGuard = [reader, routedStores, cursors, projectId, priorGuard](const std::function<void()> &enqueue) {
                for (auto it = routedStores.cbegin(); it != routedStores.cend(); ++it) {
                    const auto currentRoute = reader(it.key(), projectId);
                    if (!currentRoute || *currentRoute != it.value()) return false;
                    if (!it.value()) continue;
                    for (const auto &expected : cursors.value(it.key())) {
                        const auto current = it.value()->cursor(expected.partitionId);
                        if (!current || current->planSha256 != expected.planSha256
                            || current->sessionEpoch != expected.sessionEpoch || current->incarnation != expected.incarnation)
                            return false;
                    }
                }
                if (priorGuard) return priorGuard(enqueue);
                enqueue(); return true;
            };
        }
        views.protect(response, m_outboundViewReader,
            timing ? std::shared_ptr<bool>(timing, &timing->viewChanged) : std::shared_ptr<bool>{});
        return response;
    }).then(this, [pending](transport::HttpResponse response) {
        pending->complete(std::move(response));
    });
    return pending->promise.future();
}

} // namespace powercommscada::app
