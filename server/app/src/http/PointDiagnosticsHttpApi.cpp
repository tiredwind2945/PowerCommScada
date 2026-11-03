#include "powercommscada/app/PointDiagnosticsHttpApi.h"
#include "powercommscada/app/ForwardIngress.h"
#include "powercommscada/identity/Session.h"

#include <QDeadlineTimer>
#include <QPromise>
#include <QRunnable>
#include <QThread>
#include <QUrlQuery>
#include <algorithm>

namespace powercommscada::app {
using namespace session_http;
namespace {
struct Query { QString projectId; QString pointId; };

std::optional<Query> parse(const transport::HttpRequest &request)
{
    if (request.method != u"GET" || !request.body.isEmpty() || request.query.size() > 512)
        return std::nullopt;
    Query result;
    QSet<QString> seen;
    for (const auto &field : QUrlQuery(request.query).queryItems(QUrl::FullyDecoded)) {
        if (seen.contains(field.first) || !diagnostics::isDiagnosticIdentifier(field.second))
            return std::nullopt;
        seen.insert(field.first);
        if (field.first == u"projectId") result.projectId = field.second;
        else if (field.first == u"pointId") result.pointId = field.second;
        else return std::nullopt;
    }
    return seen.size() == 2 ? std::optional<Query>{result} : std::nullopt;
}

bool validSession(const identity::CurrentSessionResult &session)
{
    const auto now = QDateTime::currentDateTimeUtc();
    const auto age = session.evaluatedAtUtc.msecsTo(now);
    return session.succeeded() && session.evaluatedAtUtc.isValid()
        && session.evaluatedAtUtc.timeSpec() == Qt::UTC && age >= 0 && age <= 2000
        && session.success->authorization.authzVersion > 0
        && session.success->authorization.authzVersion == session.success->user.authzVersion
        && identity::SessionTokenService{}.evaluate(session.success->session,
            session.success->user, now) == identity::SessionState::Active;
}

bool allowed(const ScopeReadAccess &scope, const identity::CurrentSessionResult &session, const Query &query)
{
    if (!validSession(session)) return false;

    const auto now = QDateTime::currentDateTimeUtc();
    for (const auto &binding : session.success->authorization.bindings) {
        if (scope.allows(session.success->user.userId, {binding},
                u"workspace.diagnostics.enter", query.projectId, query.pointId, now)
            && scope.allows(session.success->user.userId, {binding},
                u"diagnostics.read", query.projectId, query.pointId, now)) return true;
    }
    return false;
}

transport::HttpResponse storageError(const transport::HttpRequest &context,
                                    const persistence::DbError &error)
{
    if (error.code == persistence::DbErrorCode::Conflict)
        return publicError(context, 409, QStringLiteral("DIAGNOSTICS_BASELINE_CHANGED"),
            QStringLiteral("工程生效版本已变化，请重新核对"));
    if (error.code == persistence::DbErrorCode::NotFound)
        return publicError(context, 404, QStringLiteral("DIAGNOSTICS_POINT_NOT_FOUND"),
            QStringLiteral("已发布工程或逻辑点不存在"));
    const bool budget = error.code == persistence::DbErrorCode::CapacityExceeded
        || error.code == persistence::DbErrorCode::Timeout;
    return publicError(context, 503, budget ? QStringLiteral("DIAGNOSTICS_BUDGET_EXCEEDED")
        : QStringLiteral("DIAGNOSTICS_UNAVAILABLE"), QStringLiteral("诊断读取暂不可用"), true);
}

diagnostics::RuntimeObservation runtimeOnIngressThread(ForwardIngress *ingress,
                                                       QStringView projectId, QStringView nodeId)
{
    diagnostics::RuntimeObservation result;
    if (!ingress) return result; // Ingress is not deployed: no live node observation.
    const auto route = ingress->partitionedPointRoute(nodeId, projectId);
    result.partitionedMode = route.has_value();
    if (route) result.partitionedStore = *route;
    else result.snapshot = ingress->pointSnapshot(nodeId, projectId);
    const auto session = ingress->activeSession(nodeId);
    if (session && session->welcome()) {
        const auto *welcome = session->welcome();
        result.nodeOnline = true;
        result.projectRegistered = welcome->expectedConfigRevisions.contains(projectId.toString());
        result.expectedRevision = welcome->expectedConfigRevisions.value(projectId.toString());
        result.reportedRevision = session->reportedActualRevision();
        result.authenticatedSessionEpoch = welcome->sessionEpoch;
    }
    return result;
}
} // namespace

diagnostics::RuntimeObservation readPointDiagnosticRuntime(ForwardIngress *ingress,
                                                           QStringView projectId, QStringView nodeId)
{
    if (!ingress || QThread::currentThread() == ingress->thread())
        return runtimeOnIngressThread(ingress, projectId, nodeId);
    auto promise = std::make_shared<QPromise<diagnostics::RuntimeObservation>>();
    promise->start();
    auto future = promise->future();
    const QPointer<ForwardIngress> owner(ingress);
    const bool queued = QMetaObject::invokeMethod(ingress,
        [owner, promise, project = projectId.toString(), node = nodeId.toString()] {
            diagnostics::RuntimeObservation result;
            result.available = false;
            if (owner) result = runtimeOnIngressThread(owner, project, node);
            promise->addResult(result);
            promise->finish();
        }, Qt::QueuedConnection);
    QDeadlineTimer deadline(2000);
    while (queued && !future.isFinished() && !deadline.hasExpired()) QThread::msleep(2);
    if (future.isFinished()) return future.result();
    diagnostics::RuntimeObservation unavailable;
    unavailable.available = false;
    return unavailable;
}

PointDiagnosticsHttpApi::PointDiagnosticsHttpApi(identity::BoundedAuthenticationWorker &auth,
    RuntimeCatalogBackendFactory backend, diagnostics::PointDiagnosticsService::RuntimeProvider runtime)
    : m_auth(auth), m_backend(std::move(backend)), m_runtime(std::move(runtime))
{
    m_pool.setMaxThreadCount(2);
    m_pool.setExpiryTimeout(-1);
}
PointDiagnosticsHttpApi::~PointDiagnosticsHttpApi() { stop(); }
void PointDiagnosticsHttpApi::resume() { QMutexLocker lock(&m_mutex); m_stopping = false; }
void PointDiagnosticsHttpApi::stop()
{
    { QMutexLocker lock(&m_mutex); m_stopping = true; }
    m_pool.waitForDone();
}
qsizetype PointDiagnosticsHttpApi::inFlight() const { QMutexLocker lock(&m_mutex); return m_inFlight; }
quint64 PointDiagnosticsHttpApi::rejectedCount() const { QMutexLocker lock(&m_mutex); return m_rejected; }

QFuture<transport::HttpResponse> PointDiagnosticsHttpApi::point(const transport::HttpRequest &request)
{
    const auto context = responseContext(request);
    const auto query = parse(request);
    if (!query) return ready(publicError(context, 400, QStringLiteral("DIAGNOSTICS_QUERY_INVALID"),
        QStringLiteral("诊断查询参数无效")));
    auto token = cookie(request, kSessionCookieName);
    if (token.state != CookieState::Found || !canonicalToken(token.value)) {
        wipe(token.value);
        return ready(publicError(context, 401, QStringLiteral("AUTH_SESSION_INVALID"),
            QStringLiteral("登录会话无效或已过期")));
    }
    {
        QMutexLocker lock(&m_mutex);
        if (m_stopping || m_inFlight >= MaximumInFlight) {
            ++m_rejected;
            wipe(token.value);
            return ready(unavailableResponse(context, true));
        }
        ++m_inFlight;
    }
    auto promise = std::make_shared<QPromise<transport::HttpResponse>>();
    promise->start();
    auto future = promise->future();
    m_pool.start(QRunnable::create([this, promise, context, query = *query,
                                  rawToken = QString::fromLatin1(token.value)]() mutable {
        struct TaskEnd {
            PointDiagnosticsHttpApi *self;
            QString &token;
            ~TaskEnd() { wipe(token); QMutexLocker lock(&self->m_mutex); --self->m_inFlight; }
        } end{this, rawToken};
        const auto execute = [&]() -> transport::HttpResponse {
            QDeadlineTimer deadline(20000);
            const auto current = [&]() {
                auto submitted = m_auth.submit(identity::CurrentSessionRequest{rawToken, {}, false});
                if (!submitted.accepted()) return identity::CurrentSessionResult{};
                while (!submitted.result.isFinished() && !deadline.hasExpired()) QThread::msleep(2);
                return submitted.result.isFinished() ? submitted.result.result() : identity::CurrentSessionResult{};
            };
            QVector<identity::ScopeGraphStamp> scopeStamps;
            identity::CurrentSessionResult latestScopeSession;
            const auto authorize = [&]() -> std::optional<transport::HttpResponse> {
                { QMutexLocker lock(&m_mutex); if (m_stopping) return unavailableResponse(context, false); }
                const auto session = current();
                if (!validSession(session)) {
                    if (!session.succeeded() && session.outcome == identity::CurrentSessionOutcome::InvalidSession)
                        return publicError(context, 401, QStringLiteral("AUTH_SESSION_INVALID"),
                            QStringLiteral("登录会话无效或已过期"));
                    return unavailableResponse(context, false);
                }
                if (!m_scopeAccess.capture(query.projectId, scopeStamps) || !m_scopeAccess.current(scopeStamps)
                    || !allowed(m_scopeAccess, session, query))
                    return publicError(context, 403, QStringLiteral("DIAGNOSTICS_ACCESS_DENIED"),
                        QStringLiteral("无权核对该逻辑点来源"));
                latestScopeSession = session;
                return std::nullopt;
            };
            if (auto denied = authorize()) return *denied;
            auto repository = m_backend ? m_backend() : nullptr;
            if (!repository) return storageError(context, {persistence::DbErrorCode::Unavailable, {}, {}, true});
            auto stored = repository->snapshot(query.projectId, project::RuntimeCatalogPurpose::Realtime);
            // Reauthorize before exposing even a storage failure or missing point.
            if (auto denied = authorize()) return *denied;
            if (!stored) return storageError(context, stored.error());
            const auto &catalog = stored.value();
            if (catalog.project.projectId != query.projectId || catalog.project.rowVersion == 0)
                return storageError(context, {persistence::DbErrorCode::InvalidData, {}, {}, false});
            const auto found = std::find_if(catalog.points.cbegin(), catalog.points.cend(),
                [&](const auto &point) { return point.pointId == query.pointId; });
            if (found == catalog.points.cend() || catalog.project.status != project::ProjectStatus::Active
                || catalog.project.activeRevisionId.isEmpty())
                return publicError(context, 404, QStringLiteral("DIAGNOSTICS_POINT_NOT_FOUND"),
                    QStringLiteral("已发布工程或逻辑点不存在"));
            if (found->metadataUnavailable || found->metadataRevisionId != catalog.project.activeRevisionId
                || found->sources.size() > diagnostics::MaximumDiagnosticSources)
                return storageError(context, {persistence::DbErrorCode::InvalidData, {}, {}, false});
            diagnostics::PublishedPointConfiguration published;
            published.projectId = query.projectId;
            published.pointId = query.pointId;
            published.publishedRevision = catalog.project.activeRevisionId;
            published.name = found->name;
            published.unit = found->unit;
            published.valueKind = found->valueKind;
            for (const auto &source : found->sources) {
                QString channelName = source.channelId;
                const auto channel = std::find_if(catalog.channels.cbegin(), catalog.channels.cend(),
                    [&](const auto &candidate) { return candidate.nodeId == source.nodeId
                        && candidate.channelId == source.channelId && !candidate.archived; });
                if (channel != catalog.channels.cend()) channelName = channel->name;
                published.sources.append({source.nodeId, source.channelId, channelName, source.bindingId, source.enabled});
            }
            diagnostics::PointDiagnosticsService service(
                [published](QStringView, QStringView) {
                    return diagnostics::PointConfigurationResult{diagnostics::PointDiagnosticsOutcome::Success, published};
                }, m_runtime);
            const auto report = service.query(query.projectId, query.pointId);
            const auto baseline = repository->verifyBaseline(catalog.project);
            // The storage baseline check can block; authorization must be fresh after it.
            if (auto denied = authorize()) return *denied;
            if (!baseline) return storageError(context, baseline.error());
            if (deadline.hasExpired())
                return storageError(context, {persistence::DbErrorCode::Timeout, {}, {}, true});
            if (!report.succeeded())
                return storageError(context, {persistence::DbErrorCode::Unavailable, {}, {}, true});
            auto response = transport::HttpResponse::json(diagnostics::pointDiagnosticsReportToJson(*report.report));
            if (response.body.size() > MaximumResponseBytes)
                return storageError(context, {persistence::DbErrorCode::CapacityExceeded, {}, {}, true});
            disableCaching(&response);
            if (!m_scopeAccess.protect(response, latestScopeSession, scopeStamps))
                return publicError(context, 403, QStringLiteral("SCOPE_CHANGED"), QStringLiteral("授权范围已变化，请重新读取"));
            return response;
        };
        try { promise->addResult(execute()); }
        catch (...) { promise->addResult(storageError(context, {persistence::DbErrorCode::Unavailable, {}, {}, true})); }
        promise->finish();
    }));
    wipe(token.value);
    return future;
}
} // namespace powercommscada::app
