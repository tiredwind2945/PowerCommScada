#include "ScopeReadTestSupport.h"
#include "powercommscada/app/ForwardIngress.h"
#include "powercommscada/app/RealtimePointSetHttpApi.h"
#include "powercommscada/app/RealtimePointSetWebSocketApi.h"
#include "powercommscada/app/SessionHttpSecurity.h"
#include "powercommscada/identity/AuthenticationWorker.h"
#include "powercommscada/identity/Session.h"
#include "powercommscada/transport/IWebSocketPeer.h"

#include <QEventLoop>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMutex>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QSemaphore>
#include <QScopeGuard>
#include <QTest>
#include <QThread>
#include <QTimer>
#include <QUrl>

#include <atomic>
#include <vector>

using namespace powercommscada;

namespace {
struct IdentityState
{
    QMutex mutex;
    identity::UserAccount user;
    identity::IssuedSession issued;
    identity::AuthorizationSnapshot authorization;
    bool valid = true;
    int ageSeconds = 0;
    std::atomic<int> reads{0};
    std::atomic<bool> hold{false};
    QSemaphore release;
};

std::shared_ptr<IdentityState> state()
{
    auto result = std::make_shared<IdentityState>();
    result->user.userId = QStringLiteral("operator-1");
    result->user.username = QStringLiteral("operator");
    result->user.normalizedUsername = QStringLiteral("operator");
    result->user.displayName = QStringLiteral("测试用户");
    result->user.createdAtUtc = QDateTime::currentDateTimeUtc().addDays(-1);
    result->user.updatedAtUtc = result->user.createdAtUtc;
    result->user.authzVersion = 7;
    result->authorization.authzVersion = 7;
    result->issued = *identity::SessionTokenService{}.issue(
        result->user, QDateTime::currentDateTimeUtc());
    return result;
}

identity::RoleBinding grant(QString pointId,
                            QString permission = QStringLiteral("point.read"))
{
    identity::RoleBinding result;
    result.subjectId = QStringLiteral("operator-1");
    result.projectId = QStringLiteral("project-1");
    result.roleId = QStringLiteral("operator");
    result.scopeType = identity::ScopeType::Point;
    result.scopeId = std::move(pointId);
    result.permissions.insert(permission);
    return result;
}

class Backend final : public identity::IIdentityBackend
{
public:
    explicit Backend(std::shared_ptr<IdentityState> state) : m_state(std::move(state)) {}
    identity::AuthenticationResult authenticate(identity::AuthenticationRequest) override
    { return {}; }
    identity::LogoutResult logout(identity::LogoutRequest) override { return {}; }
    identity::CurrentSessionResult currentSession(identity::CurrentSessionRequest request) override
    {
        ++m_state->reads;
        if (m_state->hold.load()) m_state->release.acquire();
        QMutexLocker lock(&m_state->mutex);
        if (!m_state->valid || request.rawToken != m_state->issued.rawToken)
            return {identity::CurrentSessionOutcome::InvalidSession,
                    identity::CurrentSessionDiagnostic::SessionNotFound, std::nullopt};
        identity::CurrentSessionSuccess success;
        success.user = m_state->user;
        success.authorization = m_state->authorization;
        success.session = m_state->issued.record;
        return {identity::CurrentSessionOutcome::Success,
                identity::CurrentSessionDiagnostic::None,
                success, request.nowUtc.addSecs(-m_state->ageSeconds)};
    }
private:
    std::shared_ptr<IdentityState> m_state;
};

transport::HttpRequest request(const std::shared_ptr<IdentityState> &state,
    QJsonArray references = QJsonArray{
        QJsonObject{{QStringLiteral("nodeId"), QStringLiteral("node-1")},
                    {QStringLiteral("pointId"), QStringLiteral("point-1")}}})
{
    transport::HttpRequest result;
    result.method = QStringLiteral("GET");
    result.path = QStringLiteral("/api/v1/realtime/points/set");
    result.requestId = QStringLiteral("request-1");
    result.query = QStringLiteral("projectId=project-1&points=") + QString::fromLatin1(
        QUrl::toPercentEncoding(QString::fromUtf8(
            QJsonDocument(references).toJson(QJsonDocument::Compact))));
    result.headers.insert(QStringLiteral("cookie"), QString::fromLatin1(
        app::session_http::kSessionCookieName + '=') + state->issued.rawToken);
    result.headers.insert(QStringLiteral("origin"), QStringLiteral("https://scada.example.com"));
    return result;
}

transport::HttpResponse await(QFuture<transport::HttpResponse> future)
{
    QEventLoop loop;
    QFutureWatcher<transport::HttpResponse> watcher;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&watcher, &QFutureWatcherBase::finished, &loop, &QEventLoop::quit);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    watcher.setFuture(future);
    timer.start(5000);
    if (!watcher.isFinished()) loop.exec();
    return watcher.isFinished() ? watcher.result() : transport::HttpResponse{503};
}

std::shared_ptr<realtime::PointPartitionSnapshot> snapshot(QString node = QStringLiteral("node-1"))
{
    auto result = std::make_shared<realtime::PointPartitionSnapshot>();
    result->identity = {QStringLiteral("project-1"), node, QStringLiteral("instance-1"),
                        QStringLiteral("revision-1"), QStringLiteral("stream-1")};
    result->sessionEpoch = 7;
    result->nextSequence = 9007199254740993ULL;
    realtime::PointState point;
    point.pointId = QStringLiteral("point-1");
    point.channelId = QStringLiteral("channel-1");
    point.bindingId = QStringLiteral("binding-1");
    point.sourceGeneration = 9007199254740993ULL;
    point.value = quint64{9007199254740993ULL};
    point.quality.validity = realtime::Validity::Bad;
    point.quality.freshness = realtime::Freshness::Stale;
    point.sourceTime = realtime::SourceInstant{{123, 456789},
        realtime::TimePrecision::Nanosecond, false};
    point.receivedTime = {124, 987654};
    result->points.insert(point.pointId, point);
    return result;
}

class Peer final : public transport::IWebSocketPeer
{
public:
    qint64 backlog = 0;
    bool closed = false;
    bool aborted = false;
    bool sendSucceeds = true;
    QVector<QByteArray> sent;
    bool sendText(const QByteArray &message) override
    {
        if (!sendSucceeds) return false;
        sent.push_back(message);
        return true;
    }
    qint64 queuedBytes() const override { return backlog; }
    void closeWithText(const QByteArray &notice, qint64 limit) override
    {
        if (backlog + notice.size() > limit || !sendText(notice)) abort();
        else close();
    }
    void abort() override { aborted = true; backlog = 0; close(); }
    void close() override
    {
        if (closed) return;
        closed = true;
        emit disconnected();
    }
};
} // namespace

class TestRealtimePointSetApi final : public QObject
{
    Q_OBJECT
private slots:
    void ancestorReadRejectsMovedPointAndOldOutboundGuard();
    void expiringGrantCannotEnqueueOldResponse();
    void invalidationAbortsQueueAndDiscardsLateCallback();
    void subscriptionFinalGuardAbortsWithoutSending();
    void currentViewRequiresSameStreamAndNonRegressingCursorAtEnqueue();
    void subscriptionReauthorizesReplacementWithoutSendingRetiredView();
    void rejectsMalformedAndOversizedReferencesBeforeAuthentication();
    void summarizesGroupsWithoutValuesAndRechecksScope();
    void authorizesEntireSetBeforeReadingAndUsesOneSessionRead();
    void preservesStaleTypedValuesAndMissingPointsAcrossNodes();
    void coverageReadsOnlyAuthorizedPointsWithoutInventingSamples();
    void partitionedReadsKeepHealthyPointsAndEnforceAuthorization();
    void partitionedSessionRequiresAuthenticatedVersionAndCapability();
    void rejectsOldAuthorizationAndOversizedResponses();
    void responseTimeoutDiscardsLateAuthorization();
    void subscriptionChecksOriginCookieAndUnknownMessages();
    void subscriptionRechecksIdleAuthorizationAndCoalescesChanges();
    void cursorOnlyRecheckLeavesNextChangeImmediatelyEligible();
    void slowSubscriptionMeasuresOnlyNewlySentCurrentSamples();
    void subscriptionDispatchesIdleBurstsAndRetainsChangesDuringRead();
    void slowSubscriptionCountsOnlyMatchedUpdatesWhileAwaitingAuthorization();
    void subscriptionRefreshesOnlyChangedPointSetsAndWholePartitionTransitions();
    void subscriptionBoundsQueueAndReportsResync();
    void subscriptionCapacityAndAuthenticationFailureAreBounded();
    void subscriptionWithoutIngressReturnsUnavailable();
};

void TestRealtimePointSetApi::partitionedSessionRequiresAuthenticatedVersionAndCapability()
{
    using namespace PowerComm::ForwardWire;
    const auto plan = buildRuntimePartitionPlan("project-1", "revision-1", "node-1", 1,
        {{"point-1", "binding-1", "channel-1"}});
    QVERIFY(plan);
    realtime::PartitionedPointStore store(*plan);
    integration::forward_::ForwardWelcome welcome;
    welcome.nodeId = "node-1"; welcome.instanceId = "instance-1"; welcome.sessionEpoch = 4;
    welcome.expectedConfigRevisions.insert("project-1", "revision-1");
    QVERIFY(!app::openAuthenticatedPartitionStore(store, welcome, u"revision-1"));
    QVERIFY(!store.cursor(plan->partitions.first().partitionId));
    welcome.negotiatedCapabilities.insert("partitionedPointStreamV1");
    QVERIFY(!app::openAuthenticatedPartitionStore(store, welcome, u"old-revision"));
    welcome.nodeId = "node-other";
    QVERIFY(!app::openAuthenticatedPartitionStore(store, welcome, u"revision-1"));
    welcome.nodeId = "node-1";
    QVERIFY(app::openAuthenticatedPartitionStore(store, welcome, u"revision-1"));
    QVERIFY(store.cursor(plan->partitions.first().partitionId));
    QVERIFY(!app::openAuthenticatedPartitionStore(store, welcome, u"revision-1"));
    QVERIFY(!store.cursor(plan->partitions.first().partitionId));
    welcome.sessionEpoch = 5;
    QVERIFY(app::openAuthenticatedPartitionStore(store, welcome, u"revision-1"));
}

void TestRealtimePointSetApi::partitionedReadsKeepHealthyPointsAndEnforceAuthorization()
{
    using namespace PowerComm::ForwardWire;
    const auto definition = buildRuntimePartitionPlan("project-1", "revision-1", "node-1", 1,
        {{"point-1", "binding-1", "channel-1"}, {"point-2", "binding-2", "channel-2"}});
    QVERIFY(definition);
    auto store = std::make_shared<realtime::PartitionedPointStore>(*definition);
    QVERIFY(store->openSession("instance-1", 7));
    for (const auto &partition : definition->partitions) {
        auto value = snapshot();
        auto point = value->points.take("point-1");
        const auto &input = partition.points.first();
        point.pointId = input.pointId; point.bindingId = input.bindingId; point.channelId = input.channelId;
        value->points.insert(point.pointId, point);
        value->sourceGenerations.insert(point.bindingId, point.sourceGeneration);
        value->snapshotId = "snapshot-1";
        const auto cursor = *store->cursor(partition.partitionId);
        QVERIFY(store->installSnapshot(cursor, *value));
        QVERIFY(store->completeSynchronization(cursor, {value->identity.streamId, value->snapshotId, value->nextSequence}));
    }
    const auto identity = state(); identity->authorization.bindings = {grant("point-1"), grant("point-3")};
    identity::BoundedAuthenticationWorker worker([identity](QString *) { return std::make_unique<Backend>(identity); });
    QVERIFY(worker.start());
    int legacyReads = 0, routedReads = 0;
    app::RealtimePointSetHttpApi api(worker, [&](QStringView, QStringView) { ++legacyReads; return snapshot(); });
    bool planLoaded = true;
    api.setPartitionedReader([&](QStringView, QStringView) -> std::optional<std::shared_ptr<realtime::PartitionedPointStore>> {
        ++routedReads; return planLoaded ? store : nullptr;
    });
    const auto query = request(identity, {QJsonObject{{"nodeId","node-1"},{"pointId","point-1"}},
        QJsonObject{{"nodeId","node-1"},{"pointId","point-2"}},
        QJsonObject{{"nodeId","node-1"},{"pointId","point-3"}}});
    QCOMPARE(await(api.latestPoints(query)).status, 403);
    QCOMPARE(routedReads, 0); QCOMPARE(legacyReads, 0);
    identity->authorization.bindings.append(grant("point-2"));
    const auto bad = *store->cursor(definition->partitions.first().partitionId);
    QVERIFY(store->resynchronize(bad));
    const auto result = await(api.latestPoints(query));
    QCOMPARE(result.status, 200); QCOMPARE(routedReads, 1); QCOMPARE(legacyReads, 0);
    const auto points = QJsonDocument::fromJson(result.body).object()["points"].toArray();
    QCOMPARE(points.size(), 3);
    const auto staleId = definition->partitions.first().points.first().pointId;
    for (int i = 0; i < 2; ++i) {
        const auto item = points.at(i).toObject();
        QCOMPARE(item["availability"].toString(), item["pointId"].toString() == staleId ? "stale" : "current");
        QVERIFY(!item["partition"].toObject()["partitionId"].toString().isEmpty());
    }
    QCOMPARE(points.at(2).toObject()["availability"].toString(), "unavailable");
    QVERIFY(points.at(2).toObject()["state"].isNull());
    QVERIFY(!points.at(2).toObject().contains("partition"));
    QVERIFY(result.outboundGuard);
    bool sent = false; QVERIFY(result.outboundGuard([&] { sent = true; })); QVERIFY(sent);
    const auto healthy = *store->cursor(definition->partitions.last().partitionId);
    QVERIFY(store->resynchronize(healthy));
    sent = false; QVERIFY(!result.outboundGuard([&] { sent = true; })); QVERIFY(!sent);
    planLoaded = false;
    const auto awaiting = await(api.latestPoints(query));
    QCOMPARE(awaiting.status, 200); QCOMPARE(legacyReads, 0);
    for (const auto &item : QJsonDocument::fromJson(awaiting.body).object()["points"].toArray())
        QCOMPARE(item.toObject()["availability"].toString(), "unavailable");
    planLoaded = true;
    sent = false; QVERIFY(!awaiting.outboundGuard([&] { sent = true; })); QVERIFY(!sent);
    QVERIFY(worker.stop());
}

void TestRealtimePointSetApi::ancestorReadRejectsMovedPointAndOldOutboundGuard()
{
    auto identity = state(); auto binding = grant("area-parent"); binding.scopeType = identity::ScopeType::Area;
    binding.scopeMatchPolicy = identity::ScopeMatchPolicy::DescendantReadV1;
    binding.permissions.insert("point.edit"); identity->authorization.bindings = {binding};
    identity::BoundedAuthenticationWorker worker([identity](QString *) { return std::make_unique<Backend>(identity); });
    QVERIFY(worker.start()); int reads = 0;
    app::RealtimePointSetHttpApi api(worker, [&](QStringView, QStringView) { ++reads; return snapshot(); });
    auto resolver = std::make_shared<scope_read_test::Resolver>(); api.setScopeReadAccess(resolver->access());
    const auto accepted = await(api.latestPoints(request(identity))); QCOMPARE(accepted.status, 200); QCOMPARE(reads, 1);
    QVERIFY(accepted.outboundGuard);
    QVERIFY(!resolver->access().allows(binding.subjectId, {binding}, u"point.edit", u"project-1", u"point-1", QDateTime::currentDateTimeUtc()));
    bool initiallySent = false; QVERIFY(accepted.outboundGuard([&] { initiallySent = true; })); QVERIFY(initiallySent);
    resolver->revoke();
    bool revokedSent = false; QVERIFY(!accepted.outboundGuard([&] { revokedSent = true; })); QVERIFY(!revokedSent);
    resolver->movePoint(u"point-1", "equipment-2");
    bool sent = false; QVERIFY(!accepted.outboundGuard([&]{sent = true;})); QVERIFY(!sent);
    QCOMPARE(await(api.latestPoints(request(identity))).status, 403); QCOMPARE(reads, 1);
    resolver->close(); QCOMPARE(await(api.latestPoints(request(identity))).status, 403); QCOMPARE(reads, 1);
    QVERIFY(worker.stop());
}
void TestRealtimePointSetApi::invalidationAbortsQueueAndDiscardsLateCallback()
{
    auto identity = state(); identity->authorization.bindings = {grant("point-1")};
    identity::BoundedAuthenticationWorker worker([identity](QString *) { return std::make_unique<Backend>(identity); });
    QVERIFY(worker.start());
    app::RealtimePointSetHttpApi api(worker, [](QStringView, QStringView) { return snapshot(); });
    auto resolver = std::make_shared<scope_read_test::Resolver>(); api.setScopeReadAccess(resolver->access());
    app::RealtimePointSetWebSocketApi subscriptions(api, nullptr, {"https://scada.example.com"});
    Peer peer; peer.backlog = 4096;
    identity->hold = true;
    const auto releaseOnFailure = qScopeGuard([&] { identity->hold = false; identity->release.release(); });
    subscriptions.accept(request(identity), &peer);
    QTRY_VERIFY_WITH_TIMEOUT(identity->reads.load() > 0, 2000);
    subscriptions.invalidateScopes(u"project-1");
    QVERIFY(peer.aborted); QCOMPARE(peer.backlog, 0); QCOMPARE(subscriptions.activeSubscriptions(), 0);
    identity->hold = false; identity->release.release();
    QTest::qWait(100);
    QVERIFY(peer.sent.isEmpty());
    QVERIFY(worker.stop());
}
void TestRealtimePointSetApi::expiringGrantCannotEnqueueOldResponse()
{
    auto identity = state(); auto binding = grant("point-1");
    binding.validUntil = QDateTime::currentDateTimeUtc().addSecs(2);
    identity->authorization.bindings = {binding};
    identity::BoundedAuthenticationWorker worker([identity](QString *) { return std::make_unique<Backend>(identity); });
    QVERIFY(worker.start());
    app::RealtimePointSetHttpApi api(worker, [](QStringView, QStringView) { return snapshot(); });
    auto resolver = std::make_shared<scope_read_test::Resolver>(); api.setScopeReadAccess(resolver->access());
    const auto accepted = await(api.latestPoints(request(identity)));
    QCOMPARE(accepted.status, 200); QVERIFY(accepted.outboundGuard);
    QTest::qWait(qMax<qint64>(0, QDateTime::currentDateTimeUtc().msecsTo(binding.validUntil)) + 10);
    bool sent = false; QVERIFY(!accepted.outboundGuard([&] { sent = true; })); QVERIFY(!sent);
    QVERIFY(worker.stop());
}
void TestRealtimePointSetApi::subscriptionFinalGuardAbortsWithoutSending()
{
    auto identity = state(); identity->authorization.bindings = {grant("point-1")};
    identity::BoundedAuthenticationWorker worker([identity](QString *) { return std::make_unique<Backend>(identity); });
    QVERIFY(worker.start());
    auto resolver = std::make_shared<scope_read_test::Resolver>();
    app::RealtimePointSetHttpApi api(worker, [&](QStringView, QStringView) {
        resolver->revoke(); // authz changes after authorization, before actual sendText
        return snapshot();
    });
    int rechecks = 0;
    api.setOutboundViewReader([&](QStringView, QStringView) {
        ++rechecks;
        return realtime::PointPartitionView{};
    });
    api.setScopeReadAccess(resolver->access());
    app::RealtimePointSetWebSocketApi subscriptions(api, nullptr, {"https://scada.example.com"});
    Peer peer; peer.backlog = 1024;
    subscriptions.accept(request(identity), &peer);
    QTRY_VERIFY_WITH_TIMEOUT(peer.aborted, 2000);
    QCOMPARE(rechecks, 0);
    QVERIFY(peer.sent.isEmpty()); QCOMPARE(peer.backlog, 0); QCOMPARE(subscriptions.activeSubscriptions(), 0);
    QVERIFY(worker.stop());
}
void TestRealtimePointSetApi::currentViewRequiresSameStreamAndNonRegressingCursorAtEnqueue()
{
    auto identity = state(); identity->authorization.bindings = {grant("point-1")};
    identity::BoundedAuthenticationWorker worker([identity](QString *) { return std::make_unique<Backend>(identity); });
    QVERIFY(worker.start());
    auto data = snapshot();
    data->snapshotId = "display-snapshot";
    std::weak_ptr<realtime::PointPartitionSnapshot> original = data;
    int reads = 0;
    app::RealtimePointSetHttpApi api(worker, [&](QStringView, QStringView) { ++reads; return data; });
    api.setOutboundViewReader([&](QStringView node, QStringView project) -> realtime::PointPartitionView {
        return node == u"node-1" && project == u"project-1" ? data : nullptr;
    });
    const auto response = await(api.latestPoints(request(identity)));
    QCOMPARE(response.status, 200);
    QVERIFY(response.outboundGuard);
    const auto expected = *data;
    data = std::make_shared<realtime::PointPartitionSnapshot>(expected);
    QVERIFY(original.expired());
    int sent = 0;
    const auto enqueue = [&] { ++sent; };
    ++data->nextSequence;
    QVERIFY(response.outboundGuard(enqueue));
    const auto reject = [&](auto change) {
        *data = expected;
        change(*data);
        return !response.outboundGuard(enqueue);
    };
    QVERIFY(reject([](auto &v) { --v.nextSequence; }));
    QVERIFY(reject([](auto &v) { ++v.sessionEpoch; }));
    QVERIFY(reject([](auto &v) { v.snapshotId = "replacement"; }));
    QVERIFY(reject([](auto &v) { v.identity.streamId = "business-stream"; }));
    QVERIFY(reject([](auto &v) { v.identity.instanceId = "instance-2"; }));
    QVERIFY(reject([](auto &v) { v.identity.nodeId = "node-2"; }));
    QVERIFY(reject([](auto &v) { v.identity.projectId = "project-2"; }));
    QVERIFY(reject([](auto &v) { v.identity.configRevision = "revision-2"; }));
    QVERIFY(reject([](auto &v) { v.availability = realtime::PartitionAvailability::Stale; }));
    data.reset();
    QVERIFY(!response.outboundGuard(enqueue));
    QCOMPARE(sent, 1);
    QCOMPARE(reads, 1);
    QVERIFY(worker.stop());
}

void TestRealtimePointSetApi::subscriptionReauthorizesReplacementWithoutSendingRetiredView()
{
    auto identity = state(); identity->authorization.bindings = {grant("point-1")};
    identity::BoundedAuthenticationWorker worker([identity](QString *) { return std::make_unique<Backend>(identity); });
    QVERIFY(worker.start());
    auto data = snapshot();
    int reads = 0, rechecks = 0;
    app::RealtimePointSetHttpApi api(worker, [&](QStringView, QStringView) { ++reads; return data; });
    auto resolver = std::make_shared<scope_read_test::Resolver>();
    api.setScopeReadAccess(resolver->access());
    api.setOutboundViewReader([&](QStringView, QStringView) {
        if (++rechecks == 1) {
            data->identity.streamId = "business-stream";
            data->snapshotId = "business-snapshot";
            data->nextSequence = 1;
        }
        return data;
    });
    app::RealtimePointSetWebSocketApi subscriptions(api, nullptr, {"https://scada.example.com"});
    Peer peer;
    subscriptions.accept(request(identity), &peer);
    QTRY_COMPARE_WITH_TIMEOUT(peer.sent.size(), 1, 2000);
    const auto points = QJsonDocument::fromJson(peer.sent.first()).object()["states"].toObject()["points"].toArray();
    QCOMPARE(points.size(), 1);
    QCOMPARE(points.first().toObject()["state"].toObject()["streamId"].toString(), "business-stream");
    QCOMPARE(reads, 2);
    QCOMPARE(rechecks, 2);
    QCOMPARE(identity->reads.load(), 2);
    QVERIFY(!peer.closed);
    QVERIFY(worker.stop());
}
void TestRealtimePointSetApi::rejectsMalformedAndOversizedReferencesBeforeAuthentication()
{
    const auto identity = state();
    identity::BoundedAuthenticationWorker worker([identity](QString *) {
        return std::make_unique<Backend>(identity);
    });
    QVERIFY(worker.start());
    int snapshots = 0;
    app::RealtimePointSetHttpApi api(worker, [&](QStringView, QStringView) {
        ++snapshots;
        return snapshot();
    });
    auto valid = request(identity);
    QVERIFY(app::RealtimePointSetHttpApi::parseQuery(valid));
    QVector<transport::HttpRequest> malformed;
    auto changed = valid;
    changed.body = "{}";
    malformed.push_back(changed);
    changed = valid;
    changed.query += QStringLiteral("&projectId=project-1");
    malformed.push_back(changed);
    changed = valid;
    changed.query += QStringLiteral("&other=1");
    malformed.push_back(changed);
    changed = valid;
    changed.query = QStringLiteral("projectId=project-1&points=%ZZ");
    malformed.push_back(changed);
    changed = valid;
    changed.query = QStringLiteral("projectId=project-1&points=%FF");
    malformed.push_back(changed);
    changed = valid;
    changed.query = QStringLiteral("projectId=project-1&points=") + QString::fromLatin1(
        QUrl::toPercentEncoding(QStringLiteral("[{\"nodeId\":\"node-1\",\"nodeId\":\"node-2\",\"pointId\":\"point-1\"}]")));
    malformed.push_back(changed);
    changed.query = QStringLiteral("projectId=project-1&points=") + QString::fromLatin1(
        QUrl::toPercentEncoding(QStringLiteral("[{\"nodeId\":\"node-1\",\"pointId\":\"point-1\",\"n\\u006fdeId\":\"node-2\"}]")));
    malformed.push_back(changed);
    malformed.push_back(request(identity, {}));
    auto references = QJsonArray{
        QJsonObject{{QStringLiteral("nodeId"), QStringLiteral("node-1")},
                    {QStringLiteral("pointId"), QStringLiteral("point-1")}}};
    references.push_back(references.first());
    malformed.push_back(request(identity, references));
    references = {};
    for (int i = 0; i < 33; ++i)
        references.push_back(QJsonObject{{QStringLiteral("nodeId"), QStringLiteral("node-1")},
            {QStringLiteral("pointId"), QStringLiteral("point-%1").arg(i)}});
    malformed.push_back(request(identity, references));
    changed = valid;
    changed.query = QString(app::RealtimePointSetHttpApi::MaximumQueryCharacters + 1, u'x');
    malformed.push_back(changed);
    for (const auto &query : malformed) QCOMPARE(await(api.latestPoints(query)).status, 400);
    QCOMPARE(identity->reads.load(), 0);
    QCOMPARE(snapshots, 0);
    changed = valid;
    changed.headers[QStringLiteral("cookie")] += u';' + changed.headers.value(QStringLiteral("cookie"));
    QCOMPARE(await(api.latestPoints(changed)).status, 401);
    QCOMPARE(identity->reads.load(), 0);
    QVERIFY(worker.stop());
}

void TestRealtimePointSetApi::summarizesGroupsWithoutValuesAndRechecksScope()
{
    const auto identity=state();identity->authorization.bindings={grant("point-1"),grant("point-2")};
    identity::BoundedAuthenticationWorker worker([identity](QString *){return std::make_unique<Backend>(identity);});
    QVERIFY(worker.start());auto image=snapshot();image->points["point-1"].quality.validity=realtime::Validity::Good;
    image->points["point-1"].quality.freshness=realtime::Freshness::Fresh;
    int reads=0;app::RealtimePointSetHttpApi api(worker,[&](QStringView,QStringView){++reads;return image;});
    QJsonArray refs{QJsonObject{{"nodeId","node-1"},{"pointId","point-1"}},QJsonObject{{"nodeId","node-1"},{"pointId","point-2"}}};
    auto query=request(identity,refs);
    const QJsonArray groups{QJsonObject{{"key","device-1"},{"points",refs}}};
    query.query="projectId=project-1&revisionId=revision-1&groups="+QString::fromLatin1(QUrl::toPercentEncoding(QString::fromUtf8(QJsonDocument(groups).toJson(QJsonDocument::Compact))));
    auto response=await(api.summarize(query));QCOMPARE(response.status,200);
    auto body=QJsonDocument::fromJson(response.body).object();QVERIFY(!body.contains("points"));
    auto group=body["groups"].toArray().first().toObject();QCOMPARE(group["current"].toInt(),1);QCOMPARE(group["unknown"].toInt(),1);QCOMPARE(reads,1);
    image->points["point-1"].quality.test=true;
    response=await(api.summarize(query));QCOMPARE(response.status,200);QCOMPARE(QJsonDocument::fromJson(response.body).object()["groups"].toArray().first().toObject()["unknown"].toInt(),2);
    image->identity.configRevision="revision-2";QCOMPARE(await(api.summarize(query)).status,409);
    {QMutexLocker lock(&identity->mutex);identity->authorization.bindings={grant("point-1")};}
    const int before=reads;QCOMPARE(await(api.summarize(query)).status,403);QCOMPARE(reads,before);
    const auto validQuery=query.query;
    query.query+="&projectId=project-1";QCOMPARE(await(api.summarize(query)).status,400);
    query.query=validQuery+"%zz";QCOMPARE(await(api.summarize(query)).status,400);
    query.query="projectId=project-1&revisionId=revision-1&groups="+QString::fromLatin1(QUrl::toPercentEncoding(
        "[{\"key\":\"a\",\"key\":\"b\",\"points\":[{\"nodeId\":\"node-1\",\"pointId\":\"point-1\"}]}"));
    QCOMPARE(await(api.summarize(query)).status,400);
    QJsonArray oversized;for(int i=0;i<129;++i)oversized.append(QJsonObject{{"nodeId","node-1"},{"pointId",QString("p-%1").arg(i)}});
    query.query="projectId=project-1&revisionId=revision-1&groups="+QString::fromLatin1(QUrl::toPercentEncoding(QString::fromUtf8(
        QJsonDocument(QJsonArray{QJsonObject{{"key","a"},{"points",oversized}}}).toJson(QJsonDocument::Compact))));
    QCOMPARE(await(api.summarize(query)).status,400);QCOMPARE(reads,before);
    worker.stop();
}

void TestRealtimePointSetApi::authorizesEntireSetBeforeReadingAndUsesOneSessionRead()
{
    const auto identity = state();
    identity->authorization.bindings = {grant(QStringLiteral("point-1")),
        grant(QStringLiteral("point-2"), QStringLiteral("history.read"))};
    identity::BoundedAuthenticationWorker worker([identity](QString *) {
        return std::make_unique<Backend>(identity);
    });
    QVERIFY(worker.start());
    int snapshots = 0;
    app::RealtimePointSetHttpApi api(worker, [&](QStringView, QStringView) {
        ++snapshots;
        return snapshot();
    });
    const auto query = request(identity, {
        QJsonObject{{QStringLiteral("nodeId"), QStringLiteral("node-1")},
                    {QStringLiteral("pointId"), QStringLiteral("point-1")}},
        QJsonObject{{QStringLiteral("nodeId"), QStringLiteral("node-1")},
                    {QStringLiteral("pointId"), QStringLiteral("point-2")}}});
    QCOMPARE(await(api.latestPoints(query)).status, 403);
    QCOMPARE(snapshots, 0);
    QCOMPARE(identity->reads.load(), 1);
    {
        QMutexLocker lock(&identity->mutex);
        identity->authorization.bindings.push_back(grant(QStringLiteral("point-2")));
    }
    const auto allowed = await(api.latestPoints(query));
    QCOMPARE(allowed.status, 200);
    QCOMPARE(identity->reads.load(), 2);
    QCOMPARE(snapshots, 1); // One immutable partition view for both points.
    QCOMPARE(QJsonDocument::fromJson(allowed.body).object().value(QStringLiteral("points"))
        .toArray().size(), 2);
    {
        QMutexLocker lock(&identity->mutex);
        identity->authorization.bindings.clear();
    }
    QCOMPARE(await(api.latestPoints(query)).status, 403);
    QCOMPARE(snapshots, 1);
    QVERIFY(worker.stop());
}

void TestRealtimePointSetApi::coverageReadsOnlyAuthorizedPointsWithoutInventingSamples()
{
    auto identity=state();
    identity->authorization.bindings={grant(QStringLiteral("point-1")),grant(QStringLiteral("missing"))};
    identity::BoundedAuthenticationWorker worker([identity](QString *){return std::make_unique<Backend>(identity);});
    QVERIFY(worker.start());auto image=snapshot();image->snapshotId="snapshot-1";
    image->sourceGenerations.insert("binding-1",image->points["point-1"].sourceGeneration);
    const QVector<PowerComm::ForwardWire::PointCoverageBinding> bindings{{"point-1","binding-1","channel-1","iec104","uint64",15},{"missing","binding-2","channel-1","iec104","uint64",15}};
    image->coverage=realtime::PointCoverageSnapshot{PowerComm::ForwardWire::pointCoverageCatalogDigest(u"project-1",u"revision-1",u"node-1",bindings),{}};
    for(const auto &binding:bindings)image->coverage->entries.insert(binding.pointId,{binding,binding.pointId=="missing"?realtime::PointAvailability::MissingFirstValue:realtime::PointAvailability::Current,1});
    realtime::PointPartitionStore store;QVERIFY(store.installSnapshot(*image));
    app::RealtimePointSetHttpApi api(worker,[&](QStringView,QStringView){return store.readView();});
    api.setOutboundViewReader([&](QStringView, QStringView) { return store.readView(); });
    const auto query=request(identity,{QJsonObject{{"nodeId","node-1"},{"pointId","point-1"}},QJsonObject{{"nodeId","node-1"},{"pointId","missing"}}});
    auto response=await(api.latestPoints(query));QCOMPARE(response.status,200);
    auto body=QJsonDocument::fromJson(response.body).object();QCOMPARE(body["schemaVersion"],QJsonValue(2));
    auto points=body["points"].toArray();QCOMPARE(points[0].toObject()["availability"],QJsonValue("current"));
    QCOMPARE(points[0].toObject()["state"].toObject()["point"].toObject()["quality"].toObject()["validity"],QJsonValue("bad"));
    QVERIFY(points[1].toObject()["state"].isNull());QCOMPARE(points[1].toObject()["coverage"].toObject()["pointAvailability"],QJsonValue("missingFirstValue"));
    QVERIFY(response.outboundGuard);
    int sent = 0;
    QVERIFY(response.outboundGuard([&] { ++sent; }));
    QVERIFY(store.applyEvidence({image->identity,7,image->coverage->catalogDigest,{{image->nextSequence,realtime::PointEvidenceKind::ChannelUnavailable,"channel-1",realtime::PointAvailability::ChannelDisconnected,{}}}}));
    QVERIFY(!response.outboundGuard([&] { ++sent; }));
    QCOMPARE(sent, 1);
    response=await(api.latestPoints(query));QCOMPARE(response.status,200);points=QJsonDocument::fromJson(response.body).object()["points"].toArray();
    QCOMPARE(points[0].toObject()["availability"],QJsonValue("stale"));QVERIFY(points[1].toObject()["state"].isNull());
    QCOMPARE(points[0].toObject()["state"].toObject()["point"].toObject()["sourceGeneration"],QString::number(image->points["point-1"].sourceGeneration));
    QCOMPARE(store.metrics().materializations,quint64(0));
    {QMutexLocker lock(&identity->mutex);identity->authorization.bindings.clear();}
    QCOMPARE(await(api.latestPoints(query)).status,403);QVERIFY(worker.stop());
}

void TestRealtimePointSetApi::preservesStaleTypedValuesAndMissingPointsAcrossNodes()
{
    const auto identity = state();
    identity->authorization.bindings = {grant(QStringLiteral("point-1")),
        grant(QStringLiteral("point-2")), grant(QStringLiteral("missing"))};
    identity::BoundedAuthenticationWorker worker([identity](QString *) {
        return std::make_unique<Backend>(identity);
    });
    QVERIFY(worker.start());
    auto first = snapshot();
    first->availability = realtime::PartitionAvailability::Stale;
    auto second = snapshot(QStringLiteral("node-2"));
    auto point = second->points.take(QStringLiteral("point-1"));
    point.pointId = QStringLiteral("point-2");
    second->points.insert(point.pointId, point);
    int snapshots = 0;
    bool onOwningThread = true;
    app::RealtimePointSetHttpApi api(worker, [&](QStringView nodeId, QStringView projectId)
        -> std::shared_ptr<const realtime::PointPartitionSnapshot> {
        onOwningThread = onOwningThread && QThread::currentThread() == api.thread();
        ++snapshots;
        if (projectId != u"project-1") return nullptr;
        return nodeId == u"node-1" ? first : second;
    });
    const auto result = await(api.latestPoints(request(identity, {
        QJsonObject{{QStringLiteral("nodeId"), QStringLiteral("node-1")},
                    {QStringLiteral("pointId"), QStringLiteral("point-1")}},
        QJsonObject{{QStringLiteral("nodeId"), QStringLiteral("node-2")},
                    {QStringLiteral("pointId"), QStringLiteral("point-2")}},
        QJsonObject{{QStringLiteral("nodeId"), QStringLiteral("node-1")},
                    {QStringLiteral("pointId"), QStringLiteral("missing")}}})));
    QCOMPARE(result.status, 200);
    QCOMPARE(snapshots, 2);
    QVERIFY(onOwningThread);
    const auto points = QJsonDocument::fromJson(result.body).object()
        .value(QStringLiteral("points")).toArray();
    QCOMPARE(points.at(0).toObject().value(QStringLiteral("availability")).toString(),
        QStringLiteral("stale"));
    const auto fullState = points.at(0).toObject().value(QStringLiteral("state")).toObject();
    QCOMPARE(fullState.value(QStringLiteral("nextSequence")).toString(), QStringLiteral("9007199254740993"));
    const auto output = fullState.value(QStringLiteral("point")).toObject();
    QCOMPARE(output.value(QStringLiteral("value")).toObject().value(QStringLiteral("value")).toString(),
        QStringLiteral("9007199254740993"));
    QCOMPARE(output.value(QStringLiteral("quality")).toObject().value(QStringLiteral("validity")).toString(),
        QStringLiteral("bad"));
    QCOMPARE(output.value(QStringLiteral("sourceTime")).toObject().value(QStringLiteral("nanos")).toInt(), 456789);
    QCOMPARE(output.value(QStringLiteral("receivedTime")).toObject().value(QStringLiteral("nanos")).toInt(), 987654);
    QCOMPARE(points.at(1).toObject().value(QStringLiteral("availability")).toString(), QStringLiteral("current"));
    QCOMPARE(points.at(2).toObject().value(QStringLiteral("availability")).toString(), QStringLiteral("unavailable"));
    QVERIFY(points.at(2).toObject().value(QStringLiteral("state")).isNull());
    QVERIFY(result.headers.contains({QByteArrayLiteral("Cache-Control"), QByteArrayLiteral("no-store")}));
    QVERIFY(worker.stop());
}

void TestRealtimePointSetApi::rejectsOldAuthorizationAndOversizedResponses()
{
    const auto identity = state();
    auto projectGrant = grant({});
    projectGrant.scopeType = identity::ScopeType::Project;
    projectGrant.scopeId = QStringLiteral("project-1");
    identity->authorization.bindings = {projectGrant};
    identity->ageSeconds = 3;
    identity::BoundedAuthenticationWorker worker([identity](QString *) {
        return std::make_unique<Backend>(identity);
    });
    QVERIFY(worker.start());
    auto data = snapshot();
    int snapshots = 0;
    app::RealtimePointSetHttpApi api(worker, [&](QStringView, QStringView) {
        ++snapshots;
        return data;
    });
    QCOMPARE(await(api.latestPoints(request(identity))).status, 503);
    QCOMPARE(snapshots, 0);
    {
        QMutexLocker lock(&identity->mutex);
        identity->ageSeconds = 0;
        identity->authorization.authzVersion = 8;
    }
    QCOMPARE(await(api.latestPoints(request(identity))).status, 403);
    QCOMPARE(snapshots, 0);
    {
        QMutexLocker lock(&identity->mutex);
        identity->authorization.authzVersion = 7;
    }
    QJsonArray refs;
    const auto prototype = data->points.value(QStringLiteral("point-1"));
    data->points.clear();
    for (int i = 0; i < 32; ++i) {
        auto point = prototype;
        point.pointId = QStringLiteral("point-%1").arg(i);
        point.value = QString(4096, QChar(1));
        data->points.insert(point.pointId, point);
        refs.push_back(QJsonObject{{QStringLiteral("nodeId"), QStringLiteral("node-1")},
                                  {QStringLiteral("pointId"), point.pointId}});
    }
    const auto limit = await(api.latestPoints(request(identity, refs)));
    QCOMPARE(limit.status, 503);
    QCOMPARE(QJsonDocument::fromJson(limit.body).object().value(QStringLiteral("code")).toString(),
        QStringLiteral("REALTIME_RESPONSE_LIMIT"));
    QVERIFY(limit.body.size() < app::RealtimePointSetHttpApi::MaximumResponseBytes);
    QVERIFY(worker.stop());
}

void TestRealtimePointSetApi::responseTimeoutDiscardsLateAuthorization()
{
    const auto identity = state();
    identity->authorization.bindings = {grant(QStringLiteral("point-1"))};
    identity->hold = true;
    identity::BoundedAuthenticationWorker worker([identity](QString *) {
        return std::make_unique<Backend>(identity);
    });
    QVERIFY(worker.start());
    auto releaseWorker = qScopeGuard([identity] {
        identity->hold = false;
        identity->release.release();
    });
    int snapshots = 0;
    app::RealtimePointSetHttpApi api(worker, [&](QStringView, QStringView) {
        ++snapshots;
        return snapshot();
    });
    const auto query = request(identity);
    auto future = api.latestPoints(query);
    QTRY_COMPARE_WITH_TIMEOUT(identity->reads.load(), 1, 3000);
    auto *deadline = api.findChild<QTimer *>(QStringLiteral("realtimePointSetResponseDeadline"));
    QVERIFY(deadline);
    QCOMPARE(deadline->interval(), app::RealtimePointSetHttpApi::ResponseTimeoutMilliseconds);
    QVERIFY(QMetaObject::invokeMethod(deadline, "timeout", Qt::DirectConnection));
    QCOMPARE(await(future).status, 503);
    QCOMPARE(snapshots, 0);
    identity->hold = false;
    identity->release.release();
    releaseWorker.dismiss();
    QCOMPARE(await(api.latestPoints(query)).status, 200);
    QCOMPARE(snapshots, 1); // The timed-out request never reads after its late completion.
    QVERIFY(worker.stop());
}

void TestRealtimePointSetApi::subscriptionChecksOriginCookieAndUnknownMessages()
{
    const auto identity = state();
    identity->authorization.bindings = {grant(QStringLiteral("point-1"))};
    identity::BoundedAuthenticationWorker worker([identity](QString *) {
        return std::make_unique<Backend>(identity);
    });
    QVERIFY(worker.start());
    app::ForwardIngress ingress;
    app::RealtimePointSetHttpApi api(worker, [](QStringView, QStringView) { return snapshot(); });
    app::RealtimePointSetWebSocketApi subscriptions(api, ingress, {QStringLiteral("https://scada.example.com")});
    const auto valid = request(identity);
    QVector<transport::HttpRequest> denied;
    auto changed = valid;
    changed.headers[QStringLiteral("origin")] = QStringLiteral("https://evil.example.com");
    denied.push_back(changed);
    changed = valid;
    changed.headers[QStringLiteral("origin")] += QStringLiteral(", https://scada.example.com");
    denied.push_back(changed);
    changed = valid;
    changed.headers.remove(QStringLiteral("cookie"));
    denied.push_back(changed);
    changed = valid;
    changed.headers[QStringLiteral("cookie")] += u';' + changed.headers.value(QStringLiteral("cookie"));
    denied.push_back(changed);
    for (const auto &query : denied) {
        Peer peer;
        QVERIFY(!subscriptions.canAccept(query));
        subscriptions.accept(query, &peer);
        QVERIFY(peer.closed);
        QCOMPARE(peer.sent.size(), 0);
    }
    QCOMPARE(identity->reads.load(), 0);
    {
        QMutexLocker lock(&identity->mutex);
        identity->valid = false;
    }
    Peer invalidSession;
    QVERIFY(subscriptions.canAccept(valid)); // Structural Cookie validation is not authentication.
    subscriptions.accept(valid, &invalidSession);
    QTRY_VERIFY_WITH_TIMEOUT(invalidSession.closed, 3000);
    QCOMPARE(invalidSession.sent.size(), 0);
    {
        QMutexLocker lock(&identity->mutex);
        identity->valid = true;
    }
    Peer peer;
    QVERIFY(subscriptions.canAccept(valid));
    subscriptions.accept(valid, &peer);
    QTRY_COMPARE_WITH_TIMEOUT(peer.sent.size(), 1, 3000);
    QCOMPARE(subscriptions.activeSubscriptions(), 1);
    QCOMPARE(QJsonDocument::fromJson(peer.sent.first()).object().value(QStringLiteral("messageType")).toString(),
        QStringLiteral("PointStates"));
    emit peer.textReceived(QStringLiteral("{\"messageType\":\"Subscribe\"}"));
    QVERIFY(peer.closed);
    QCOMPARE(subscriptions.activeSubscriptions(), 0);
    QVERIFY(worker.stop());
}

void TestRealtimePointSetApi::subscriptionRechecksIdleAuthorizationAndCoalescesChanges()
{
    const auto identity = state();
    identity->authorization.bindings = {grant(QStringLiteral("point-1"))};
    identity::BoundedAuthenticationWorker worker([identity](QString *) {
        return std::make_unique<Backend>(identity);
    });
    QVERIFY(worker.start());
    auto data = snapshot();
    app::ForwardIngress ingress;
    app::RealtimePointSetHttpApi api(worker, [data](QStringView, QStringView) { return data; });
    app::RealtimePointSetWebSocketApi subscriptions(api, ingress, {QStringLiteral("https://scada.example.com")});
    Peer peer;
    subscriptions.accept(request(identity), &peer);
    QTRY_COMPARE_WITH_TIMEOUT(peer.sent.size(), 1, 3000);
    const int initialReads = identity->reads.load();
    data->nextSequence += 100;
    for (int i = 0; i < 100; ++i)
        emit ingress.pointPartitionChanged(QStringLiteral("node-1"), QStringLiteral("project-1"));
    QTRY_COMPARE_WITH_TIMEOUT(peer.sent.size(), 2, 3000);
    QCOMPARE(identity->reads.load(), initialReads + 1);
    const auto current = QJsonDocument::fromJson(peer.sent.last()).object()
        .value(QStringLiteral("states")).toObject().value(QStringLiteral("points")).toArray()
        .first().toObject().value(QStringLiteral("state")).toObject();
    QCOMPARE(current.value(QStringLiteral("nextSequence")).toString(), QStringLiteral("9007199254741093"));
    {
        QMutexLocker lock(&identity->mutex);
        identity->authorization.bindings.clear();
    }
    auto *recheck = subscriptions.findChild<QTimer *>(QStringLiteral("realtimePointSetRecheck"));
    QVERIFY(recheck);
    QCOMPARE(recheck->interval(), 10000);
    QVERIFY(QMetaObject::invokeMethod(recheck, "timeout", Qt::DirectConnection));
    QTRY_VERIFY_WITH_TIMEOUT(peer.closed, 3000);
    QCOMPARE(peer.sent.size(), 2);
    QCOMPARE(subscriptions.activeSubscriptions(), 0);
    QVERIFY(worker.stop());
}

void TestRealtimePointSetApi::cursorOnlyRecheckLeavesNextChangeImmediatelyEligible()
{
    const auto identity = state();
    identity->authorization.bindings = {grant("point-1")};
    identity::BoundedAuthenticationWorker worker([identity](QString *) {
        return std::make_unique<Backend>(identity);
    });
    QVERIFY(worker.start());
    auto data = snapshot();
    app::ForwardIngress ingress;
    app::RealtimePointSetHttpApi api(worker, [data](QStringView, QStringView) { return data; });
    app::RealtimePointSetWebSocketApi subscriptions(api, ingress, {"https://scada.example.com"});
    auto *recheck = subscriptions.findChild<QTimer *>("realtimePointSetRecheck");
    auto *flush = subscriptions.findChild<QTimer *>("realtimePointSetFlush");
    QVERIFY(flush && recheck);
    Peer peer;
    subscriptions.accept(request(identity), &peer);
    QTRY_COMPARE(peer.sent.size(), 1);
    QTest::qWait(110);

    // An unrelated point advanced the cursor, so the authorized recheck
    // still sends the new metadata without consuming a change refresh.
    ++data->nextSequence;
    QVERIFY(QMetaObject::invokeMethod(recheck, "timeout", Qt::DirectConnection));
    QTRY_COMPARE(peer.sent.size(), 2);
    QCOMPARE(identity->reads.load(), 2);
    ++data->nextSequence;
    ++data->points["point-1"].receivedTime.seconds;
    emit ingress.pointDisplayValuesChanged({data->identity, data->sessionEpoch,
        {{data->nextSequence - 1, data->points.value("point-1")}}});
    QVERIFY(flush->isActive());
    QCOMPARE(flush->interval(), 0);
    QTRY_COMPARE(peer.sent.size(), 3);
    QCOMPARE(identity->reads.load(), 3);

    // A recheck that sees no change also keeps the idle deadline.
    QTest::qWait(110);
    QVERIFY(QMetaObject::invokeMethod(recheck, "timeout", Qt::DirectConnection));
    QTRY_COMPARE(identity->reads.load(), 4);
    QTRY_VERIFY(!api.findChild<QTimer *>("realtimePointSetResponseDeadline"));
    ++data->nextSequence;
    emit ingress.pointPartitionChanged("node-1", "project-1");
    QVERIFY(flush->isActive());
    QCOMPARE(flush->interval(), 0);
    QTRY_COMPARE(peer.sent.size(), 4);
    QCOMPARE(identity->reads.load(), 5);
    QVERIFY(worker.stop());
}

void TestRealtimePointSetApi::slowSubscriptionMeasuresOnlyNewlySentCurrentSamples()
{
    const auto identity = state();
    identity->authorization.bindings = {grant("point-1"), grant("point-2")};
    identity::BoundedAuthenticationWorker worker([identity](QString *) {
        return std::make_unique<Backend>(identity);
    });
    QVERIFY(worker.start());
    auto data = snapshot();
    const auto now = QDateTime::currentMSecsSinceEpoch() / 1000;
    data->points["point-1"].receivedTime = {now - 4, 5};
    auto second = data->points["point-1"];
    second.pointId = "point-2";
    data->points.insert(second.pointId, second);
    app::ForwardIngress ingress;
    app::RealtimePointSetHttpApi api(worker, [data](QStringView, QStringView) { return data; });
    app::RealtimePointSetWebSocketApi subscriptions(api, ingress, {"https://scada.example.com"});
    Peer peer;
    subscriptions.accept(request(identity, {
        QJsonObject{{"nodeId", "node-1"}, {"pointId", "point-1"}},
        QJsonObject{{"nodeId", "node-1"}, {"pointId", "point-2"}}}), &peer);
    QTRY_COMPARE(peer.sent.size(), 1);
    // An old full snapshot and cursor-only refresh cannot count as a new
    // sample. A nanosecond advance in the same millisecond can.
    ++data->nextSequence;
    emit ingress.pointPartitionChanged("node-1", "project-1");
    QTRY_COMPARE(peer.sent.size(), 2);
    ++data->points["point-1"].receivedTime.nanos;
    ++data->nextSequence;
    QTest::ignoreMessage(QtWarningMsg, QRegularExpression(
        QStringLiteral(R"(POINT_SET_TIMING (?=.*"newSamples":1[,}])(?=.*"maxSampleAgeMillis":[1-9][0-9]{3,})(?=.*"recheck":0)(?=.*"at_ms":[1-9]))")));
    emit ingress.pointPartitionChanged("node-1", "project-1");
    QTRY_COMPARE(peer.sent.size(), 3);
    QVERIFY(worker.stop());
}

void TestRealtimePointSetApi::subscriptionDispatchesIdleBurstsAndRetainsChangesDuringRead()
{
    auto identity = state();
    identity->authorization.bindings = {grant("point-1")};
    identity::BoundedAuthenticationWorker worker([identity](QString *) { return std::make_unique<Backend>(identity); });
    QVERIFY(worker.start());
    const auto unblock = qScopeGuard([identity] {
        identity->hold = false;
        identity->release.release();
    });
    auto data = snapshot();
    app::ForwardIngress ingress;
    int snapshots = 0;
    app::RealtimePointSetHttpApi api(worker, [&](QStringView, QStringView) {
        ++snapshots;
        return data;
    });
    app::RealtimePointSetWebSocketApi subscriptions(api, ingress, {"https://scada.example.com"});
    auto *flush = subscriptions.findChild<QTimer *>("realtimePointSetFlush");
    QVERIFY(flush && flush->isSingleShot() && !flush->isActive());
    Peer peer;
    auto req = request(identity);
    subscriptions.accept(req, &peer);
    QTRY_COMPARE(peer.sent.size(), 1);
    const auto initial = QJsonDocument::fromJson(peer.sent.first()).object();
    QCOMPARE(initial["messageType"], QJsonValue("PointStates"));
    QCOMPARE(initial["schemaVersion"], QJsonValue(1));
    QCOMPARE(initial["states"].toObject(), QJsonDocument::fromJson(await(api.latestPoints(req)).body).object());
    QTest::qWait(110);
    const auto notify = [&] {
        emit ingress.pointPartitionChanged("node-1", "project-1");
    };
    const auto reads = identity->reads.load();
    const int before = snapshots;
    identity->hold = true;
    for (int i = 0; i < 100; ++i) notify();
    // An idle subscription wakes on the next event turn, not on a poll.
    QVERIFY(flush->isActive());
    QCOMPARE(flush->interval(), 0);
    QTRY_COMPARE(identity->reads.load(), reads + 1);
    QVERIFY(!flush->isActive());
    for (int i = 0; i < 100; ++i) notify();
    QTest::qWait(120);
    QCOMPARE(identity->reads.load(), reads + 1);
    QVERIFY(!flush->isActive());
    identity->hold = false;
    identity->release.release();
    // First read returns the same value. A single follow-up still rechecks
    // current access for changes that arrived while it was outstanding.
    QTRY_COMPARE(snapshots, before + 2);
    QCOMPARE(identity->reads.load(), reads + 2);
    QCOMPARE(peer.sent.size(), 1);
    QVERIFY(!flush->isActive());
    ++data->nextSequence;
    notify();
    QTRY_COMPARE(peer.sent.size(), 2);
    QCOMPARE(identity->reads.load(), reads + 3);
    QVERIFY(worker.stop());
}

void TestRealtimePointSetApi::slowSubscriptionCountsOnlyMatchedUpdatesWhileAwaitingAuthorization()
{
    const auto identity = state();
    identity->authorization.bindings = {grant("point-1"), grant("point-2")};
    identity::BoundedAuthenticationWorker worker([identity](QString *) {
        return std::make_unique<Backend>(identity);
    });
    QVERIFY(worker.start());
    identity->hold = true;
    auto release = qScopeGuard([&] {
        identity->hold = false;
        identity->release.release();
    });
    auto data = snapshot();
    const auto first = data->points.value("point-1");
    auto second = first;
    second.pointId = "point-2";
    data->points.insert(second.pointId, second);
    app::ForwardIngress ingress;
    int snapshots = 0;
    app::RealtimePointSetHttpApi api(worker, [&](QStringView, QStringView) { ++snapshots; return data; });
    app::RealtimePointSetWebSocketApi subscriptions(api, ingress, {"https://scada.example.com"});
    Peer one, both;
    subscriptions.accept(request(identity), &one);
    subscriptions.accept(request(identity, {
        QJsonObject{{"nodeId", "node-1"}, {"pointId", "point-1"}},
        QJsonObject{{"nodeId", "node-1"}, {"pointId", "point-2"}}}), &both);
    QTRY_COMPARE(identity->reads.load(), 1);
    realtime::PointPartitionBatch batch{data->identity, data->sessionEpoch,
        {{data->nextSequence, first}, {data->nextSequence + 1, second}}};
    auto unrelated = batch;
    unrelated.identity.projectId = "other-project";
    emit ingress.pointValuesChanged(unrelated);
    emit ingress.pointValuesChanged(batch);
    QTest::qWait(525);
    emit ingress.pointDisplayValuesChanged(batch);
    QCOMPARE(snapshots, 0);
    // Two affected clients sharing a queue must not hide one another.
    for (int points : {1, 2}) {
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(
            QStringLiteral(R"(POINT_SET_TIMING (?=.*"at_ms":[1-9])(?=.*"pendingUpdates":%1[,}])(?=.*"pendingPoints":%2[,}])(?=.*"pendingSpanMillis":[1-9]))")
            .arg(points * 2).arg(points)));
    }
    identity->hold = false;
    identity->release.release();
    release.dismiss();
    QTRY_COMPARE(both.sent.size(), 1);
    QTRY_COMPARE(one.sent.size(), 1);
    QTRY_COMPARE(snapshots, 4);
    QVERIFY(worker.stop());
}

void TestRealtimePointSetApi::subscriptionRefreshesOnlyChangedPointSetsAndWholePartitionTransitions()
{
    const auto identity = state();
    identity->authorization.bindings = {grant(QStringLiteral("point-1")), grant(QStringLiteral("point-2"))};
    identity::BoundedAuthenticationWorker worker([identity](QString *) { return std::make_unique<Backend>(identity); });
    QVERIFY(worker.start());
    auto data = snapshot();
    auto second = data->points.value(QStringLiteral("point-1"));
    second.pointId = QStringLiteral("point-2");
    data->points.insert(second.pointId, second);
    app::ForwardIngress ingress;
    app::RealtimePointSetHttpApi api(worker, [data](QStringView, QStringView) { return data; });
    app::RealtimePointSetWebSocketApi subscriptions(api, ingress, {QStringLiteral("https://scada.example.com")});
    Peer firstPeer, secondPeer;
    subscriptions.accept(request(identity), &firstPeer);
    subscriptions.accept(request(identity, {QJsonObject{{"nodeId", "node-1"}, {"pointId", "point-2"}}}), &secondPeer);
    QTRY_COMPARE(firstPeer.sent.size(), 1);
    QTRY_COMPARE(secondPeer.sent.size(), 1);
    const int initialReads = identity->reads.load();
    realtime::PointPartitionBatch changed{data->identity, data->sessionEpoch, {{data->nextSequence, second}}};
    ++data->nextSequence;
    auto unrelated = changed;
    unrelated.identity.projectId = QStringLiteral("other-project");
    emit ingress.pointValuesChanged(unrelated);
    unrelated = changed;
    unrelated.identity.nodeId = QStringLiteral("other-node");
    emit ingress.pointValuesChanged(unrelated);
    // A burst on point-2 must leave point-1's socket and authorization idle.
    for (int i = 0; i < 100; ++i) emit ingress.pointValuesChanged(changed);
    QTRY_COMPARE(secondPeer.sent.size(), 2);
    QCOMPARE(firstPeer.sent.size(), 1);
    QCOMPARE(identity->reads.load(), initialReads + 1);
    // The display-only stream invalidates the same matching socket without
    // using the business-consumer signal.
    ++data->nextSequence;
    emit ingress.pointDisplayValuesChanged(changed);
    QTRY_COMPARE(secondPeer.sent.size(), 3);QCOMPARE(firstPeer.sent.size(),1);
    QCOMPARE(identity->reads.load(),initialReads+2);
    data->availability = realtime::PartitionAvailability::Stale;
    emit ingress.pointPartitionChanged(QStringLiteral("node-1"), QStringLiteral("project-1"));
    QTRY_COMPARE(firstPeer.sent.size(), 2);
    QTRY_COMPARE(secondPeer.sent.size(), 4);
    QCOMPARE(identity->reads.load(), initialReads + 4);
    const auto states = QJsonDocument::fromJson(firstPeer.sent.last()).object().value("states").toObject();
    QCOMPARE(states.value("points").toArray().first().toObject().value("availability").toString(), QStringLiteral("stale"));
    QVERIFY(worker.stop());
}

void TestRealtimePointSetApi::subscriptionBoundsQueueAndReportsResync()
{
    const auto identity = state();
    identity->authorization.bindings = {grant(QStringLiteral("point-1"))};
    identity::BoundedAuthenticationWorker worker([identity](QString *) {
        return std::make_unique<Backend>(identity);
    });
    QVERIFY(worker.start());
    app::ForwardIngress ingress;
    app::RealtimePointSetHttpApi api(worker, [](QStringView, QStringView) { return snapshot(); });
    app::RealtimePointSetWebSocketApi subscriptions(api, ingress, {QStringLiteral("https://scada.example.com")});
    Peer slow;
    slow.backlog = app::RealtimePointSetWebSocketApi::MaximumQueuedBytes - 512;
    subscriptions.accept(request(identity), &slow);
    QTRY_COMPARE_WITH_TIMEOUT(slow.sent.size(), 1, 3000);
    QCOMPARE(QJsonDocument::fromJson(slow.sent.first()).object().value(QStringLiteral("messageType")).toString(),
        QStringLiteral("ResyncRequired"));
    QCOMPARE(subscriptions.resyncCount(), quint64{1});
    QVERIFY(slow.backlog + slow.sent.first().size() <= app::RealtimePointSetWebSocketApi::MaximumQueuedBytes);
    QTRY_VERIFY_WITH_TIMEOUT(slow.closed, 2000);
    Peer failed;
    failed.sendSucceeds = false;
    subscriptions.accept(request(identity), &failed);
    QTRY_VERIFY_WITH_TIMEOUT(failed.closed, 3000);
    QCOMPARE(failed.sent.size(), 0);
    Peer tooSlow;
    tooSlow.backlog = app::RealtimePointSetWebSocketApi::MaximumQueuedBytes + 1;
    subscriptions.accept(request(identity), &tooSlow);
    QTRY_VERIFY_WITH_TIMEOUT(tooSlow.closed, 3000);
    QCOMPARE(tooSlow.sent.size(), 0);
    QCOMPARE(subscriptions.activeSubscriptions(), 0);
    QVERIFY(worker.stop());
}

void TestRealtimePointSetApi::subscriptionCapacityAndAuthenticationFailureAreBounded()
{
    const auto identity = state();
    identity->authorization.bindings = {grant(QStringLiteral("point-1"))};
    identity::BoundedAuthenticationWorker worker([identity](QString *) {
        return std::make_unique<Backend>(identity);
    });
    QVERIFY(worker.start());
    app::ForwardIngress ingress;
    app::RealtimePointSetHttpApi api(worker, [](QStringView, QStringView) { return snapshot(); });
    app::RealtimePointSetWebSocketApi subscriptions(api, ingress, {QStringLiteral("https://scada.example.com")});
    const auto valid = request(identity);
    std::vector<std::unique_ptr<Peer>> peers;
    for (qsizetype i = 0; i < app::RealtimePointSetWebSocketApi::MaximumClients; ++i) {
        peers.push_back(std::make_unique<Peer>());
        subscriptions.accept(valid, peers.back().get());
    }
    QCOMPARE(subscriptions.activeSubscriptions(), app::RealtimePointSetWebSocketApi::MaximumClients);
    Peer extra;
    QVERIFY(!subscriptions.canAccept(valid));
    subscriptions.accept(valid, &extra);
    QVERIFY(extra.closed);
    QCOMPARE(extra.sent.size(), 0);
    QTRY_COMPARE_WITH_TIMEOUT(peers.back()->sent.size(), 1, 3000);
    QCOMPARE(identity->reads.load(), app::RealtimePointSetWebSocketApi::MaximumClients);
    for (auto &peer : peers) peer->close();
    QCOMPARE(subscriptions.activeSubscriptions(), 0);
    QVERIFY(worker.stop());
    Peer unavailable;
    subscriptions.accept(valid, &unavailable);
    QTRY_COMPARE_WITH_TIMEOUT(unavailable.sent.size(), 1, 3000);
    const auto message = QJsonDocument::fromJson(unavailable.sent.first()).object();
    QCOMPARE(message.value(QStringLiteral("messageType")).toString(), QStringLiteral("ResyncRequired"));
    QCOMPARE(message.value(QStringLiteral("reason")).toString(), QStringLiteral("authUnavailable"));
    QTRY_VERIFY_WITH_TIMEOUT(unavailable.closed, 2000);
    QVERIFY(!unavailable.aborted);
    QCOMPARE(subscriptions.resyncCount(), quint64{1});
    QCOMPARE(subscriptions.activeSubscriptions(), 0);
}

void TestRealtimePointSetApi::subscriptionWithoutIngressReturnsUnavailable()
{
    const auto identity = state();
    identity->authorization.bindings = {grant(QStringLiteral("point-1"))};
    identity::BoundedAuthenticationWorker worker([identity](QString *) {
        return std::make_unique<Backend>(identity);
    });
    QVERIFY(worker.start());
    app::RealtimePointSetHttpApi api(worker, [](QStringView, QStringView)
        -> std::shared_ptr<const realtime::PointPartitionSnapshot> { return nullptr; });
    app::RealtimePointSetWebSocketApi subscriptions(api, nullptr, {QStringLiteral("https://scada.example.com")});
    Peer peer;
    subscriptions.accept(request(identity), &peer);
    QTRY_COMPARE_WITH_TIMEOUT(peer.sent.size(), 1, 3000);
    const auto points = QJsonDocument::fromJson(peer.sent.first()).object()
        .value(QStringLiteral("states")).toObject().value(QStringLiteral("points")).toArray();
    QCOMPARE(points.size(), 1);
    QCOMPARE(points.first().toObject().value(QStringLiteral("availability")).toString(), QStringLiteral("unavailable"));
    QVERIFY(points.first().toObject().value(QStringLiteral("state")).isNull());
    {
        QMutexLocker lock(&identity->mutex);
        identity->authorization.bindings.clear();
    }
    auto *recheck = subscriptions.findChild<QTimer *>(QStringLiteral("realtimePointSetRecheck"));
    QVERIFY(recheck);
    QVERIFY(QMetaObject::invokeMethod(recheck, "timeout", Qt::DirectConnection));
    QTRY_VERIFY_WITH_TIMEOUT(peer.closed, 3000);
    QCOMPARE(peer.sent.size(), 1);
    QVERIFY(worker.stop());
}

QTEST_GUILESS_MAIN(TestRealtimePointSetApi)
#include "test_realtime_point_set_api.moc"
