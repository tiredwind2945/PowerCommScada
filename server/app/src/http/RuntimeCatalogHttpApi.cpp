#include "powercommscada/app/RuntimeCatalogHttpApi.h"
#include "powercommscada/persistence/mysql/MySqlRuntimeCatalogRepository.h"
#include "powercommscada/identity/Session.h"
#include <QDeadlineTimer>
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QRunnable>
#include <QThread>
#include <QUrlQuery>
#include <algorithm>

namespace powercommscada::app {
using namespace session_http;
namespace {
bool stableId(QStringView value)
{
    static const QRegularExpression id(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    return id.matchView(value).hasMatch();
}
bool channelKey(QStringView value)
{
    const auto bytes = value.toString().toLatin1();
    const auto decoded = QByteArray::fromBase64(bytes, QByteArray::Base64UrlEncoding | QByteArray::AbortOnBase64DecodingErrors);
    const auto document = QJsonDocument::fromJson(decoded);
    if (!document.isArray() || document.array().size() != 2) return false;
    const auto array = document.array();
    return array[0].isString() && array[1].isString() && stableId(array[0].toString())
        && stableId(array[1].toString()) && project::runtimeCatalogChannelKey(array[0].toString(), array[1].toString()) == value;
}
struct Query {
    project::RuntimeCatalogPurpose purpose = project::RuntimeCatalogPurpose::Realtime;
    QString purposeName;
    bool equipment = false;
    QString projectId;
    QString q;
    QString after;
    QString filterChannel;
    QString pointKind;
    QString exactPointId;
    QString destinationId;
    QString expected;
    bool expectedSet = false;
    bool sourceOrder = false;
    bool indexOnly = false;
    int limit = 32;
};
std::optional<Query> parse(const transport::HttpRequest &request, int kind)
{
    if (!request.body.isEmpty() || request.query.size() > 4096) return std::nullopt;
    Query result;
    QSet<QString> seen;
    const QString cursor = kind == 0 ? QStringLiteral("afterProjectId")
        : kind == 1 ? QStringLiteral("afterChannelKey") : QStringLiteral("afterPointId");
    for (const auto &field : QUrlQuery(request.query).queryItems(QUrl::FullyDecoded)) {
        if (seen.contains(field.first)) return std::nullopt;
        seen.insert(field.first);
        if (field.first == u"purpose") {
            result.purposeName = field.second;
            if (field.second == u"equipment" && kind == 0) result.equipment = true;
            else if (field.second == u"history") result.purpose = project::RuntimeCatalogPurpose::History;
            else if (field.second != u"realtime") return std::nullopt;
        } else if (field.first == u"q") {
            if (field.second.size() > 128 || field.second.contains(QChar{0})) return std::nullopt;
            result.q = field.second.trimmed();
        } else if (field.first == u"limit") {
            bool valid = false; result.limit = field.second.toInt(&valid);
            if (!valid || QString::number(result.limit) != field.second || result.limit < 1 || result.limit > 400) return std::nullopt;
        } else if (field.first == cursor) {
            if (!field.second.isEmpty() && !(kind == 1 ? channelKey(field.second) : stableId(field.second))) return std::nullopt;
            result.after = field.second;
        } else if (kind != 0 && field.first == u"projectId") {
            if (!stableId(field.second)) return std::nullopt;
            result.projectId = field.second;
        } else if (kind != 0 && field.first == u"expectedActiveRevisionId") {
            if (!field.second.isEmpty() && !stableId(field.second)) return std::nullopt;
            result.expectedSet = true; result.expected = field.second;
        } else if (kind == 2 && field.first == u"channelKey") {
            if (!channelKey(field.second)) return std::nullopt;
            result.filterChannel = field.second;
        } else if (kind == 2 && field.first == u"pointKind") {
            if (field.second != u"signal" && field.second != u"measurement" && field.second != u"other") return std::nullopt;
            result.pointKind = field.second;
        } else if (kind == 2 && field.first == u"exactPointId") {
            if (!stableId(field.second)) return std::nullopt;
            result.exactPointId = field.second;
        } else if (kind == 2 && field.first == u"destinationId") {
            if (!stableId(field.second)) return std::nullopt;
            result.destinationId = field.second;
        } else if (kind == 2 && field.first == u"indexOnly") {
            if (field.second != u"1") return std::nullopt;
            result.indexOnly = true;
        } else if (kind == 2 && field.first == u"order") {
            if (field.second != u"source") return std::nullopt;
            result.sourceOrder = true;
        } else return std::nullopt;
    }
    if (result.purposeName.isEmpty() || (kind != 0 && result.projectId.isEmpty())) return std::nullopt;
    if (result.sourceOrder && (result.purpose!=project::RuntimeCatalogPurpose::Realtime || !result.exactPointId.isEmpty())) return std::nullopt;
    const bool revisionBound = result.expectedSet && !result.expected.isEmpty();
    const bool wideRealtimePage = kind == 2 && result.purpose == project::RuntimeCatalogPurpose::Realtime
        && revisionBound && !result.sourceOrder && result.exactPointId.isEmpty();
    if (result.indexOnly ? !result.sourceOrder || !revisionBound : result.limit > 100 && !wideRealtimePage)
        return std::nullopt;
    if (!result.destinationId.isEmpty() && (!result.sourceOrder || !result.filterChannel.isEmpty())) return std::nullopt;
    if (result.sourceOrder && !result.after.isEmpty() && (!result.expectedSet || result.expected.isEmpty())) return std::nullopt;
    if (!result.exactPointId.isEmpty() && (seen.contains(QStringLiteral("q"))
        || seen.contains(QStringLiteral("afterPointId")) || seen.contains(QStringLiteral("channelKey")))) return std::nullopt;
    return result;
}
bool validSession(const identity::CurrentSessionResult &result)
{
    const auto now = QDateTime::currentDateTimeUtc();
    const auto age = result.evaluatedAtUtc.msecsTo(now);
    return result.succeeded() && result.evaluatedAtUtc.isValid() && result.evaluatedAtUtc.timeSpec() == Qt::UTC
        && age >= 0 && age <= 2000
        && result.success->authorization.authzVersion > 0
        && result.success->authorization.authzVersion == result.success->user.authzVersion
        && identity::SessionTokenService{}.evaluate(result.success->session, result.success->user, now) == identity::SessionState::Active;
}
QString permission(project::RuntimeCatalogPurpose purpose)
{ return purpose == project::RuntimeCatalogPurpose::History ? QStringLiteral("history.read") : QStringLiteral("point.read"); }
// A browser may reuse only a complete index collected under this exact session,
// active grant set, trusted graph, revision and query. Time-window transitions
// change the active flag even when the stored authorization version is unchanged.
QString indexFingerprint(const Query &query, const identity::CurrentSessionResult &auth,
                         const QList<project::Project> &baselines,
                         const QVector<identity::ScopeGraphStamp> &stamps)
{
    QStringList bindings;
    const auto now = auth.evaluatedAtUtc;
    for (const auto &binding : auth.success->authorization.bindings) {
        QStringList permissions = binding.permissions.values(); permissions.sort();
        const bool active = binding.enabled && (!binding.validFrom.isValid() || binding.validFrom <= now)
            && (!binding.validUntil.isValid() || now < binding.validUntil);
        QJsonArray row{binding.subjectId,binding.roleId,binding.projectId,static_cast<int>(binding.scopeType),binding.scopeId,
                       static_cast<int>(binding.scopeMatchPolicy),active, QJsonArray::fromStringList(permissions)};
        bindings.append(QString::fromUtf8(QJsonDocument(row).toJson(QJsonDocument::Compact)));
    }
    bindings.sort();
    QJsonArray graphs;
    for (const auto &stamp : stamps)
        graphs.append(QJsonArray{stamp.projectId,stamp.revisionId,QString::number(stamp.graphVersion),QString::number(stamp.iamVersion)});
    QJsonArray projects;
    for (const auto &baseline : baselines)
        projects.append(QJsonArray{baseline.projectId,baseline.activeRevisionId,QString::number(baseline.rowVersion)});
    QJsonArray parts{QStringLiteral("runtime-index-v1"),auth.success->session.sessionId,auth.success->user.userId,
                     QString::number(auth.success->authorization.authzVersion),query.projectId,query.q,query.pointKind,
                     query.filterChannel,query.destinationId,projects,graphs,QJsonArray::fromStringList(bindings)};
    return QString::fromLatin1(QCryptographicHash::hash(QJsonDocument(parts).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256).toHex());
}
bool allowed(const ScopeReadAccess &scope, const identity::CurrentSessionResult &session, QStringView projectId, QStringView pointId, QStringView action,const QStringList &dependencies = {})
{
    if (!validSession(session)) return false;
    if(!dependencies.isEmpty()) {QStringList ids=dependencies;ids.prepend(pointId.toString());for(const auto &binding:session.success->authorization.bindings){bool covers=true;for(const auto &id:ids)if(!scope.allows(session.success->user.userId,{binding},action,projectId,id,QDateTime::currentDateTimeUtc())){covers=false;break;}if(covers)return true;}return false;}
    return scope.allows(session.success->user.userId, session.success->authorization.bindings,
        action, projectId, pointId, QDateTime::currentDateTimeUtc());
}
bool allowedEquipment(const ScopeReadAccess &scope, const identity::CurrentSessionResult &session,
                      QStringView projectId, QStringView equipmentId)
{
    if (!validSession(session) || !scope.resolver) return false;
    const auto resource = scope.resolver->resolve(projectId, identity::ScopeType::Equipment, equipmentId);
    if (!resource) return false;
    const identity::AuthorizationEvaluator evaluator;
    for (const auto &binding : session.success->authorization.bindings)
        if (evaluator.allowsRead(session.success->user.userId, {binding}, u"equipment.read", *resource, QDateTime::currentDateTimeUtc())
            && evaluator.allowsRead(session.success->user.userId, {binding}, u"workspace.ops.enter", *resource, QDateTime::currentDateTimeUtc())) return true;
    return false;
}
bool candidateProject(const identity::CurrentSessionResult &session, QStringView projectId, QStringView action)
{
    for (const auto &binding : session.success->authorization.bindings) {
        if (binding.projectId != projectId) continue;
        identity::ResourceContext resource;
        resource.projectId = projectId.toString(); resource.scopeIds.insert(binding.scopeType, binding.scopeId);
        if (identity::AuthorizationEvaluator{}.allows(session.success->user.userId, {binding}, action, resource, QDateTime::currentDateTimeUtc())) return true;
    }
    return false;
}
bool allowsForwarding(const identity::CurrentSessionResult &session, QStringView projectId)
{
    if (!validSession(session)) return false;
    identity::ResourceContext resource; resource.projectId=projectId.toString();
    const identity::AuthorizationEvaluator evaluator;
    for (const auto &binding:session.success->authorization.bindings) {
        const QVector<identity::RoleBinding> one{binding};
        if (evaluator.allows(session.success->user.userId,one,u"forwarding.read",resource,session.evaluatedAtUtc)
            && evaluator.allows(session.success->user.userId,one,u"point.read",resource,session.evaluatedAtUtc)
            && (evaluator.allows(session.success->user.userId,one,u"workspace.ops.enter",resource,session.evaluatedAtUtc)
                || evaluator.allows(session.success->user.userId,one,u"workspace.engineering.enter",resource,session.evaluatedAtUtc))) return true;
    }
    return false;
}
bool matches(QStringView name, QStringView id, const QString &query)
{ return query.isEmpty() || name.contains(query, Qt::CaseInsensitive) || id.contains(query, Qt::CaseInsensitive); }
QJsonValue nullable(const QString &text) { return text.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(text); }
transport::HttpResponse storageError(const transport::HttpRequest &context, const persistence::DbError &error)
{
    if (error.code == persistence::DbErrorCode::Conflict)
        return publicError(context, 409, QStringLiteral("RUNTIME_CATALOG_CHANGED"), QStringLiteral("工程生效版本已变化，请重新加载"));
    if (error.code == persistence::DbErrorCode::NotFound)
        return publicError(context, 404, QStringLiteral("RUNTIME_CATALOG_NOT_FOUND"), QStringLiteral("运行目录不存在"));
    return publicError(context, 503, error.code == persistence::DbErrorCode::CapacityExceeded || error.code == persistence::DbErrorCode::Timeout
        ? QStringLiteral("RUNTIME_CATALOG_BUDGET_EXCEEDED") : QStringLiteral("RUNTIME_CATALOG_UNAVAILABLE"), QStringLiteral("运行目录暂不可用"), true);
}
}
RuntimeCatalogBackendFactory createMySqlRuntimeCatalogBackendFactory(AppConfig::IdentitySettings settings,
    std::shared_ptr<const ISecretProvider> secrets)
{
    return [settings = std::move(settings), secrets = std::move(secrets)]() -> std::unique_ptr<project::IRuntimeCatalogRepository> {
        if (!settings.enabled || !secrets) return nullptr;
        QString password;
        struct PasswordEnd { QString &value; ~PasswordEnd() { wipe(value); } } end{password};
        if (!settings.mysql.allowEmptyPassword) {
            const auto resolved = secrets->resolve(settings.mysql.passwordSecretRef);
            if (!resolved.succeeded()) return nullptr;
            password = QString::fromUtf8(resolved.value->bytes());
        }
        persistence::mysql::MySqlProbeConfig config;
        config.host = settings.mysql.host; config.port = settings.mysql.port;
        config.databaseName = settings.mysql.databaseName; config.username = settings.mysql.username;
        config.connectOptions = settings.mysql.connectOptions;
        auto connected = persistence::mysql::MySqlRuntimeCatalogRepository::connect(config, password);
        return connected ? connected.takeValue() : nullptr;
    };
}
RuntimeCatalogHttpApi::RuntimeCatalogHttpApi(identity::BoundedAuthenticationWorker &auth, RuntimeCatalogBackendFactory backend)
    : m_auth(auth), m_backend(std::move(backend))
{ m_pool.setMaxThreadCount(2); m_pool.setExpiryTimeout(-1); }
RuntimeCatalogHttpApi::~RuntimeCatalogHttpApi() { stop(); }
void RuntimeCatalogHttpApi::resume() { QMutexLocker lock(&m_mutex); m_stopping = false; }
void RuntimeCatalogHttpApi::stop() { { QMutexLocker lock(&m_mutex); m_stopping = true; } m_pool.waitForDone(); }
qsizetype RuntimeCatalogHttpApi::inFlight() const { QMutexLocker lock(&m_mutex); return m_inFlight; }
quint64 RuntimeCatalogHttpApi::rejectedCount() const { QMutexLocker lock(&m_mutex); return m_rejected; }
QFuture<transport::HttpResponse> RuntimeCatalogHttpApi::projects(const transport::HttpRequest &request) { return handle(request, 0); }
QFuture<transport::HttpResponse> RuntimeCatalogHttpApi::channels(const transport::HttpRequest &request) { return handle(request, 1); }
QFuture<transport::HttpResponse> RuntimeCatalogHttpApi::points(const transport::HttpRequest &request) { return handle(request, 2); }
QFuture<transport::HttpResponse> RuntimeCatalogHttpApi::handle(const transport::HttpRequest &request, int kind)
{
    const auto context = responseContext(request);
    const auto query = parse(request, kind);
    if (!query) return ready(publicError(context, 400, QStringLiteral("RUNTIME_CATALOG_QUERY_INVALID"), QStringLiteral("运行目录查询参数无效")));
    auto token = cookie(request, kSessionCookieName);
    if (token.state != CookieState::Found || !canonicalToken(token.value)) {
        wipe(token.value);
        return ready(publicError(context, 401, QStringLiteral("AUTH_SESSION_INVALID"), QStringLiteral("登录会话无效或已过期")));
    }
    {
        QMutexLocker lock(&m_mutex);
        if (m_stopping || m_inFlight >= MaximumInFlight) {
            ++m_rejected; wipe(token.value); return ready(unavailableResponse(context, true));
        }
        ++m_inFlight;
    }
    auto promise = std::make_shared<QPromise<transport::HttpResponse>>(); promise->start();
    const auto future = promise->future();
    m_pool.start(QRunnable::create([this, promise, context, query = *query, kind, rawToken = QString::fromLatin1(token.value)]() mutable {
        struct TaskEnd { RuntimeCatalogHttpApi *self; QString &token; ~TaskEnd() { wipe(token); QMutexLocker lock(&self->m_mutex); --self->m_inFlight; } } end{this, rawToken};
        const auto execute = [&]() -> transport::HttpResponse {
            { QMutexLocker lock(&m_mutex); if (m_stopping) return unavailableResponse(context, false); }
            QDeadlineTimer taskDeadline(20000);
            const auto current = [&]() {
                auto submitted = m_auth.submit(identity::CurrentSessionRequest{rawToken, {}, false});
                if (!submitted.accepted()) return identity::CurrentSessionResult{};
                while (!submitted.result.isFinished() && !taskDeadline.hasExpired()) QThread::msleep(2);
                return submitted.result.isFinished() ? submitted.result.result() : identity::CurrentSessionResult{};
            };
            const auto authError = [&](const identity::CurrentSessionResult &auth) {
                return !auth.succeeded() && auth.outcome == identity::CurrentSessionOutcome::InvalidSession
                    ? publicError(context, 401, QStringLiteral("AUTH_SESSION_INVALID"), QStringLiteral("登录会话无效或已过期"))
                    : unavailableResponse(context, false);
            };
            const auto denied = [&]() { return publicError(context, 403, QStringLiteral("RUNTIME_CATALOG_ACCESS_DENIED"), QStringLiteral("无权读取该运行目录")); };
            const auto synchronizing = [&]() {
                return publicError(context, 503, QStringLiteral("RUNTIME_CATALOG_UNAVAILABLE"),
                                   QStringLiteral("设备运行目录尚未就绪，请稍后重试"), true);
            };
            auto auth = current();
            if (!validSession(auth)) return authError(auth);
            if (!query.destinationId.isEmpty() && !allowsForwarding(auth,query.projectId)) return denied();
            const QString action = query.equipment ? QStringLiteral("equipment.read") : permission(query.purpose);
            if (!identity::AuthorizationEvaluator{}.allowsInAnyScope(auth.success->user.userId, auth.success->authorization.bindings, action, auth.evaluatedAtUtc)) return denied();
            if (query.equipment && (!m_scopeAccess.resolver || !m_scopeAccess.equipmentIds)) return denied();
            auto repository = m_backend ? m_backend() : nullptr;
            if (!repository) return unavailableResponse(context, false);
            QJsonObject payload{{QStringLiteral("schemaVersion"), 1}, {QStringLiteral("purpose"), query.purposeName}};
            QVector<identity::ScopeGraphStamp> scopeStamps;
            const auto scopeFailure = [&]() {
                return query.equipment && !m_scopeAccess.current(scopeStamps) ? synchronizing() : denied();
            };
            QList<project::Project> baselines;
            QList<QPair<QString, QString>> returnedPoints;
            QHash<QString,QStringList> calculationClosures;
            const auto remember=[&](const QString &projectId,const project::RuntimeCatalogPoint &point){calculationClosures[projectId+QChar(31)+point.pointId]=point.calculationDependencies;};
            QList<QPair<QString, QString>> returnedEquipment;
            const auto catalog = [&](QStringView projectId) -> persistence::DbResult<project::RuntimeCatalogSnapshot> {
                using R=persistence::DbResult<project::RuntimeCatalogSnapshot>;
                if (query.purpose!=project::RuntimeCatalogPurpose::Realtime) return repository->snapshot(projectId,query.purpose);
                QString after=kind==2 ? query.after : QString{};
                project::RuntimeCatalogSnapshot assembled;
                QMap<QString,project::RuntimeCatalogChannel> channels;
                QSet<QString> witnessedChannels;
                qsizetype scanned=0; bool havePage=false;
                do {
                    auto page=query.sourceOrder
                        ? [&](){auto source=query.indexOnly ? repository->sourceIndexPage(projectId,after,query.q,query.pointKind,query.filterChannel,query.destinationId) : repository->sourcePage(projectId,after,query.q,query.pointKind,query.filterChannel,query.destinationId);using Page=persistence::DbResult<std::optional<project::RuntimeCatalogSnapshot>>;if(!source)return Page::failure(source.error());return Page::success(source.takeValue());}()
                        : repository->partitionPage(projectId,after,kind==2?query.q:QString{},kind==2?query.exactPointId:QString{});
                    if (!page) return R::failure(page.error());
                    if (!page.value()) {
                        if (havePage) return R::failure({persistence::DbErrorCode::Conflict,"运行版本变化","RUNTIME_CATALOG_CHANGED",false});
                        return repository->snapshot(projectId,query.purpose);
                    }
                    const auto &value=*page.value();
                    if (value.points.size()>500 || (!value.nextAfterPointId.isEmpty()
                        && (value.points.isEmpty() || value.nextAfterPointId!=value.points.last().pointId)))
                        return R::failure({persistence::DbErrorCode::InvalidData,"目录页无效","RUNTIME_CATALOG_PAGE_INVALID",false});
                    if (havePage && (assembled.project.rowVersion!=value.project.rowVersion
                        || assembled.project.activeRevisionId!=value.project.activeRevisionId))
                        return R::failure({persistence::DbErrorCode::Conflict,"运行版本变化","RUNTIME_CATALOG_CHANGED",false});
                    assembled.project=value.project; havePage=true;
                    auth=current();
                    if (!validSession(auth)) return R::failure({persistence::DbErrorCode::PermissionDenied,"会话已变化","RUNTIME_CATALOG_ACCESS_DENIED",false});
                    for (const auto &channel:value.channels) channels.insert(channel.channelKey,channel);
                    if (channels.size()>100) return R::failure({persistence::DbErrorCode::CapacityExceeded,"通道超限","RUNTIME_CATALOG_BUDGET_EXCEEDED",false});
                    QString previous=after;QSet<QString> pageIds;
                    for (const auto &point:value.points) {
                        if (!stableId(point.pointId) || (query.sourceOrder ? (point.pointId==after || pageIds.contains(point.pointId)) : point.pointId<=previous))
                            return R::failure({persistence::DbErrorCode::InvalidData,"目录顺序无效","RUNTIME_CATALOG_PAGE_INVALID",false});
                        previous=point.pointId;pageIds.insert(point.pointId);
                        if (++scanned>200000 || taskDeadline.hasExpired())
                            return R::failure({persistence::DbErrorCode::CapacityExceeded,"目录扫描预算用尽","RUNTIME_CATALOG_BUDGET_EXCEEDED",true});
                        // Once a channel has a witness, later points belonging
                        // only to that channel cannot change the directory.
                        // Avoid repeating potentially expensive scope lookups.
                        if (kind==1) {
                            auto fresh=point.channelKeys; fresh.subtract(witnessedChannels);
                            if (fresh.isEmpty()) continue;
                        }
                        if (!allowed(m_scopeAccess,auth,projectId,point.pointId,action,point.calculationDependencies)) continue;
                        if (kind==2 && ((!query.exactPointId.isEmpty() && point.pointId!=query.exactPointId)
                            || !matches(point.name,point.pointId,query.q)
                            || (!query.filterChannel.isEmpty() && !point.channelKeys.contains(query.filterChannel))
                            || (!query.pointKind.isEmpty() && query.pointKind!=(point.valueKind==u"single_point" || point.valueKind==u"double_point" ? u"signal" : point.valueKind==u"analog" ? u"measurement" : u"other")))) continue;
                        if (kind==1) {
                            witnessedChannels.unite(point.channelKeys);
                        }
                        assembled.points.append(point);
                        if (kind==0 || (kind==2 && assembled.points.size()>query.limit)) break;
                    }
                    after=value.nextAfterPointId;
                    if (kind==1 && value.completeChannelSet && witnessedChannels.size()==channels.size()) break;
                    if (kind==0 && !assembled.points.isEmpty() || kind==2 && assembled.points.size()>query.limit) break;
                } while (!after.isEmpty());
                for (const auto &channel:channels) assembled.channels.append(channel);
                return R::success(std::move(assembled));
            };
            if (kind == 0) {
                QJsonArray entries;
                QString after = query.after;
                bool exhausted = false;
                qsizetype scanned = 0;
                while (entries.size() <= query.limit && !exhausted) {
                    auto candidates = repository->projects(after, 100);
                    if (!candidates) return storageError(context, candidates.error());
                    if (candidates.value().size() > 100) return unavailableResponse(context, false);
                    for (const auto &project : candidates.value()) {
                        if (++scanned > MaximumScannedProjects || taskDeadline.hasExpired())
                            return publicError(context, 503, QStringLiteral("RUNTIME_CATALOG_BUDGET_EXCEEDED"), QStringLiteral("目录查询超过扫描预算"), true);
                        if (!stableId(project.projectId) || project.projectId <= after) return unavailableResponse(context, false);
                        after = project.projectId;
                        if (!matches(project.name, project.projectId, query.q) || !candidateProject(auth, project.projectId, action)) continue;
                        if (query.equipment && (project.status != project::ProjectStatus::Active || project.activeRevisionId.isEmpty())) continue;
                        // The active revision commits before the trusted runtime graph reopens.
                        if (!m_scopeAccess.capture(project.projectId, scopeStamps))
                            return query.equipment ? synchronizing() : denied();
                        if (query.equipment) {
                            const auto stamp = m_scopeAccess.resolver->currentStamp(project.projectId);
                            if (!stamp || stamp->revisionId != project.activeRevisionId) return synchronizing();
                            QString visibleEquipment;
                            const auto equipmentIds = m_scopeAccess.equipmentIds(project.projectId);
                            if (equipmentIds.size() > 2000) return publicError(context, 503, QStringLiteral("RUNTIME_CATALOG_BUDGET_EXCEEDED"), QStringLiteral("设备目录超过扫描预算"), true);
                            for (const auto &id : equipmentIds) {
                                if (!stableId(id)) return unavailableResponse(context, false);
                                if (allowedEquipment(m_scopeAccess, auth, project.projectId, id)) { visibleEquipment = id; break; }
                            }
                            if (visibleEquipment.isEmpty()) continue;
                            entries.append(QJsonObject{{QStringLiteral("projectId"), project.projectId}, {QStringLiteral("name"), project.name},
                                {QStringLiteral("status"), project::projectStatusName(project.status)},
                                {QStringLiteral("activeRevisionId"), nullable(project.activeRevisionId)}});
                            baselines.append(project); returnedEquipment.append({project.projectId, visibleEquipment});
                            if (entries.size() > query.limit) break;
                            continue;
                        }
                        auto snapshot = catalog(project.projectId);
                        if (!snapshot) return storageError(context, snapshot.error());
                        auth = current();
                        if (!validSession(auth)) return authError(auth);
                        if (!identity::AuthorizationEvaluator{}.allowsInAnyScope(auth.success->user.userId,
                            auth.success->authorization.bindings, action, QDateTime::currentDateTimeUtc())) return denied();
                        QString visiblePoint;
                        for (const auto &point : snapshot.value().points)
                            if (allowed(m_scopeAccess, auth, project.projectId, point.pointId, action,point.calculationDependencies)) { visiblePoint = point.pointId;remember(project.projectId,point); break; }
                        if (!validSession(auth)) return unavailableResponse(context, false);
                        if (visiblePoint.isEmpty()) continue;
                        entries.append(QJsonObject{{QStringLiteral("projectId"), project.projectId}, {QStringLiteral("name"), snapshot.value().project.name},
                            {QStringLiteral("status"), project::projectStatusName(snapshot.value().project.status)},
                            {QStringLiteral("activeRevisionId"), nullable(snapshot.value().project.activeRevisionId)}});
                        baselines.append(snapshot.value().project); returnedPoints.append({project.projectId, visiblePoint});
                        if (entries.size() > query.limit) break;
                    }
                    exhausted = candidates.value().size() < 100;
                }
                const bool more = entries.size() > query.limit;
                if (more) { entries.removeLast(); baselines.removeLast(); if (query.equipment) returnedEquipment.removeLast(); else returnedPoints.removeLast(); }
                payload.insert(QStringLiteral("projects"), entries);
                payload.insert(QStringLiteral("nextAfterProjectId"), more ? QJsonValue(baselines.last().projectId) : QJsonValue(QJsonValue::Null));
            } else {
                if (!candidateProject(auth, query.projectId, action)) return denied();
                if (!m_scopeAccess.capture(query.projectId, scopeStamps)) return denied();
                auto stored = catalog(query.projectId);
                if (!stored) return storageError(context, stored.error());
                const auto &snapshot = stored.value();
                auth = current();
                if (!validSession(auth)) return authError(auth);
                if (!candidateProject(auth, query.projectId, action)) return denied();
                if (snapshot.project.projectId != query.projectId || !snapshot.project.rowVersion) return unavailableResponse(context, false);
                if (query.expectedSet && snapshot.project.activeRevisionId != query.expected)
                    return publicError(context, 409, QStringLiteral("RUNTIME_CATALOG_CHANGED"), QStringLiteral("工程生效版本已变化，请重新加载"));
                baselines.append(snapshot.project);
                payload.insert(QStringLiteral("projectId"), query.projectId);
                payload.insert(QStringLiteral("activeRevisionId"), nullable(snapshot.project.activeRevisionId));
                QJsonArray entries;
                QString lastKey;
                if (kind == 1) {
                    // A channel only needs one authorized point witness. Do not
                    // repeatedly authorize all points for point-page requests,
                    // nor retain every point as a proof for the channel list.
                    QMap<QString,const project::RuntimeCatalogPoint*> witnesses;
                    for (const auto &point : snapshot.points) {
                        bool needsWitness=false;for(const auto &key:point.channelKeys)if(!witnesses.contains(key)){needsWitness=true;break;}
                        if(needsWitness&&allowed(m_scopeAccess,auth,query.projectId,point.pointId,action,point.calculationDependencies))
                            for(const auto &key:point.channelKeys)if(!witnesses.contains(key))witnesses.insert(key,&point);
                    }
                    if (!validSession(auth)) return unavailableResponse(context, false);
                    QString previous;
                    for (const auto &channel : snapshot.channels) {
                        if (!channelKey(channel.channelKey) || channel.channelKey <= previous) return unavailableResponse(context, false);
                        previous = channel.channelKey;
                        if (channel.channelKey <= query.after || !witnesses.contains(channel.channelKey)
                            || !matches(channel.name, channel.channelId, query.q)) continue;
                        entries.append(QJsonObject{{QStringLiteral("channelKey"), channel.channelKey}, {QStringLiteral("nodeId"), channel.nodeId},
                            {QStringLiteral("channelId"), channel.channelId}, {QStringLiteral("name"), channel.name}, {QStringLiteral("archived"), channel.archived}});
                        if (entries.size() > query.limit) break;
                        lastKey = channel.channelKey;
                        const auto *witness=witnesses.value(channel.channelKey);
                        remember(query.projectId,*witness);returnedPoints.append({query.projectId,witness->pointId});
                    }
                } else {
                    QString previous;QSet<QString> pointIds;
                    for (const auto &point : snapshot.points) {
                        if (!stableId(point.pointId) || (query.sourceOrder ? pointIds.contains(point.pointId) : point.pointId <= previous)) return unavailableResponse(context, false);
                        previous = point.pointId;pointIds.insert(point.pointId);
                        if ((!query.sourceOrder && point.pointId <= query.after) || !allowed(m_scopeAccess, auth, query.projectId, point.pointId, action,point.calculationDependencies)
                            || (!query.exactPointId.isEmpty() && point.pointId != query.exactPointId)
                            || !matches(point.name, point.pointId, query.q)
                            || (!query.pointKind.isEmpty() && query.pointKind != (point.valueKind == u"single_point" || point.valueKind == u"double_point" ? u"signal" : point.valueKind == u"analog" ? u"measurement" : u"other"))
                            || (!query.filterChannel.isEmpty() && !point.channelKeys.contains(query.filterChannel))) continue;
                        if (point.sources.size() > 64)
                            return publicError(context, 503, QStringLiteral("RUNTIME_CATALOG_BUDGET_EXCEEDED"), QStringLiteral("点位来源数量超过响应限制"));
                        if (query.indexOnly) {
                            entries.append(QJsonObject{{QStringLiteral("pointId"), point.pointId}});
                            remember(query.projectId,point);returnedPoints.append({query.projectId,point.pointId});
                            if (entries.size() > query.limit) break;
                            lastKey = point.pointId;
                            continue;
                        }
                        QJsonArray sources;
                        for (const auto &source : point.sources) sources.append(QJsonObject{{QStringLiteral("nodeId"), source.nodeId},
                            {QStringLiteral("channelId"), source.channelId}, {QStringLiteral("bindingId"), source.bindingId}, {QStringLiteral("enabled"), source.enabled}});
                        auto sourceNames = point.historySources.values(); std::sort(sourceNames.begin(), sourceNames.end());
                        QJsonArray historySources; for (const auto &name : sourceNames) historySources.append(name);
                        entries.append(QJsonObject{{QStringLiteral("pointId"), point.pointId}, {QStringLiteral("name"), point.name},
                            {QStringLiteral("unit"), point.unit}, {QStringLiteral("valueKind"), point.valueKind},
                            {QStringLiteral("stateSemantics"), point.stateSemantics
                                ? QJsonValue(QJsonDocument::fromJson(project::encodeSinglePointStateSemantics(*point.stateSemantics)).object())
                                : QJsonValue::Null},
                            {QStringLiteral("metadataRevisionId"), nullable(point.metadataRevisionId)}, {QStringLiteral("metadataUnavailable"), point.metadataUnavailable},
                            {QStringLiteral("sourceStatus"), point.sourceStatus}, {QStringLiteral("sources"), sources},
                            {QStringLiteral("canReadRealtime"), allowed(m_scopeAccess, auth, query.projectId, point.pointId, u"point.read",point.calculationDependencies)},
                            {QStringLiteral("canReadHistory"), allowed(m_scopeAccess, auth, query.projectId, point.pointId, u"history.read",point.calculationDependencies)},
                            {QStringLiteral("historySources"), historySources},
                            {QStringLiteral("historyRecording"), point.historyRecording}});
                        remember(query.projectId,point);returnedPoints.append({query.projectId, point.pointId});
                        if (entries.size() > query.limit) break;
                        lastKey = point.pointId;
                    }
                }
                const bool more = entries.size() > query.limit;
                if (!validSession(auth)) return unavailableResponse(context, false);
                if (more) { entries.removeLast(); if (kind == 2) returnedPoints.removeLast(); }
                payload.insert(kind == 1 ? QStringLiteral("channels") : QStringLiteral("points"), entries);
                payload.insert(kind == 1 ? QStringLiteral("nextAfterChannelKey") : QStringLiteral("nextAfterPointId"), more ? QJsonValue(lastKey) : QJsonValue(QJsonValue::Null));
            }
            auth = current();
            if (!validSession(auth)) return authError(auth);
            if (!query.destinationId.isEmpty() && !allowsForwarding(auth,query.projectId)) return denied();
            if (kind != 0 && !candidateProject(auth, query.projectId, action)) return denied();
            for (const auto &point : returnedPoints) if (!allowed(m_scopeAccess, auth, point.first, point.second, action,calculationClosures.value(point.first+QChar(31)+point.second))) return denied();
            for (const auto &device : returnedEquipment) if (!allowedEquipment(m_scopeAccess, auth, device.first, device.second)) return scopeFailure();
            for (const auto &baseline : baselines) {
                const auto checked = repository->verifyBaseline(baseline);
                if (!checked) return storageError(context, checked.error());
            }
            // Baseline verification may block on storage; authorization must remain fresh after it.
            auth = current();
            if (!validSession(auth)) return authError(auth);
            if (!query.destinationId.isEmpty() && !allowsForwarding(auth,query.projectId)) return denied();
            if (kind != 0 && !candidateProject(auth, query.projectId, action)) return denied();
            for (const auto &point : returnedPoints) if (!allowed(m_scopeAccess, auth, point.first, point.second, action,calculationClosures.value(point.first+QChar(31)+point.second))) return denied();
            for (const auto &device : returnedEquipment) if (!allowedEquipment(m_scopeAccess, auth, device.first, device.second)) return scopeFailure();
            // Permissions displayed in point rows reflect the last authorization snapshot.
            if (kind == 2 && !query.indexOnly) {
                auto entries = payload.value(QStringLiteral("points")).toArray();
                for (qsizetype index = 0; index < entries.size(); ++index) {
                    auto point = entries[index].toObject(); const auto id = point.value(QStringLiteral("pointId")).toString();
                    point.insert(QStringLiteral("canReadRealtime"), allowed(m_scopeAccess, auth, query.projectId, id, u"point.read",calculationClosures.value(query.projectId+QChar(31)+id)));
                    point.insert(QStringLiteral("canReadHistory"), allowed(m_scopeAccess, auth, query.projectId, id, u"history.read",calculationClosures.value(query.projectId+QChar(31)+id))); entries[index] = point;
                }
                payload.insert(QStringLiteral("points"), entries);
            }
            if (kind == 2 && query.sourceOrder)
                payload.insert(QStringLiteral("indexFingerprint"), indexFingerprint(query,auth,baselines,scopeStamps));
            auto response = transport::HttpResponse::json(payload);
            if (response.body.size() > MaximumResponseBytes)
                return publicError(context, 503, QStringLiteral("RUNTIME_CATALOG_BUDGET_EXCEEDED"), QStringLiteral("目录响应超过容量限制"));
            disableCaching(&response);
            if (!m_scopeAccess.protect(response, auth, scopeStamps)) return scopeFailure();
            return response;
        };
        try { promise->addResult(execute()); }
        catch (...) { promise->addResult(unavailableResponse(context, false)); }
        promise->finish();
    }));
    wipe(token.value);
    return future;
}
}
