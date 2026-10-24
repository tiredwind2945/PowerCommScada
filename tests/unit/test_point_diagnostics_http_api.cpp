#include "ScopeReadTestSupport.h"
#include "powercommscada/app/PointDiagnosticsHttpApi.h"
#include "powercommscada/identity/Session.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QMutexLocker>
#include <QSemaphore>
#include <QTest>
#include <QThread>

#include <atomic>
#include <limits>
#include <thread>

using namespace powercommscada;

namespace {
enum class ReadStage { None, Catalog, Runtime, Baseline };
enum class IdentityChange { None, RevokePermissions, InvalidateSession, ExpireSession };

struct State {
    QMutex mutex;
    identity::UserAccount user;
    identity::AuthorizationSnapshot authorization;
    identity::IssuedSession issued;
    project::RuntimeCatalogSnapshot catalog;
    diagnostics::RuntimeObservation observation;
    ReadStage changeAt = ReadStage::None;
    IdentityChange change = IdentityChange::None;
    bool validSession = true;
    int authenticationAgeMillis = 0;
    std::optional<persistence::DbErrorCode> catalogFailure;
    bool baselineChanged = false;
    bool failRuntime = false;
    std::atomic<bool> holdCatalog{false};
    QSemaphore catalogEntered;
    QSemaphore releaseCatalog;
    std::atomic<bool> holdTimedOut{false};
    std::atomic<bool> wrongThread{false};
    std::atomic<int> repositoriesCreated{0};
    std::atomic<int> repositoriesDestroyed{0};
    std::atomic<int> catalogReads{0};
    std::atomic<int> runtimeReads{0};
    std::atomic<int> baselineReads{0};
    QThread *mainThread = QThread::currentThread();
};

void changeIdentity(State &state, ReadStage stage)
{
    if (state.changeAt != stage) return;
    switch (state.change) {
    case IdentityChange::RevokePermissions:
        state.authorization.bindings.clear();
        break;
    case IdentityChange::InvalidateSession:
        state.validSession = false;
        break;
    case IdentityChange::ExpireSession:
        state.issued.record.idleExpiresAtUtc = QDateTime::currentDateTimeUtc().addSecs(-1);
        break;
    case IdentityChange::None:
        break;
    }
}

identity::RoleBinding grant(QSet<QString> actions,
    identity::ScopeType scope = identity::ScopeType::Point,
    QString scopeId = QStringLiteral("point-1"))
{
    identity::RoleBinding binding;
    binding.subjectId = QStringLiteral("user-1");
    binding.roleId = QStringLiteral("diagnostic-reader");
    binding.projectId = QStringLiteral("project-1");
    binding.scopeType = scope;
    binding.scopeId = std::move(scopeId);
    binding.permissions = std::move(actions);
    return binding;
}

QSet<QString> diagnosticActions()
{
    return {QStringLiteral("workspace.diagnostics.enter"), QStringLiteral("diagnostics.read")};
}

class IdentityBackend final : public identity::IIdentityBackend {
public:
    explicit IdentityBackend(std::shared_ptr<State> state)
        : m_state(std::move(state)), m_thread(QThread::currentThread())
    {
        if (m_thread == m_state->mainThread) m_state->wrongThread = true;
    }
    ~IdentityBackend() override
    {
        if (m_thread != QThread::currentThread()) m_state->wrongThread = true;
    }
    identity::AuthenticationResult authenticate(identity::AuthenticationRequest) override { return {}; }
    identity::LogoutResult logout(identity::LogoutRequest) override { return {}; }
    identity::CurrentSessionResult currentSession(identity::CurrentSessionRequest request) override
    {
        if (m_thread != QThread::currentThread()) m_state->wrongThread = true;
        QMutexLocker lock(&m_state->mutex);
        if (!m_state->validSession || request.rawToken != m_state->issued.rawToken)
            return {identity::CurrentSessionOutcome::InvalidSession,
                identity::CurrentSessionDiagnostic::SessionNotFound, std::nullopt};
        identity::CurrentSessionSuccess result;
        result.user = m_state->user;
        result.session = m_state->issued.record;
        result.authorization = m_state->authorization;
        return {identity::CurrentSessionOutcome::Success, identity::CurrentSessionDiagnostic::None,
            std::move(result), request.nowUtc.addMSecs(-m_state->authenticationAgeMillis)};
    }
private:
    std::shared_ptr<State> m_state;
    QThread *m_thread;
};

class CatalogBackend final : public project::IRuntimeCatalogRepository {
public:
    explicit CatalogBackend(std::shared_ptr<State> state)
        : m_state(std::move(state)), m_thread(QThread::currentThread())
    {
        ++m_state->repositoriesCreated;
        verifyThread();
    }
    ~CatalogBackend() override
    {
        verifyThread();
        ++m_state->repositoriesDestroyed;
    }
    persistence::DbResult<QList<project::Project>> projects(QStringView, int) override
    {
        verifyThread();
        // Point diagnostics must not enumerate the caller's other projects.
        m_state->wrongThread = true;
        return persistence::DbResult<QList<project::Project>>::success({});
    }
    persistence::DbResult<project::RuntimeCatalogSnapshot> snapshot(
        QStringView projectId, project::RuntimeCatalogPurpose purpose) override
    {
        verifyThread();
        ++m_state->catalogReads;
        if (m_state->holdCatalog.load()) {
            m_state->catalogEntered.release();
            if (!m_state->releaseCatalog.tryAcquire(1, 5000)) m_state->holdTimedOut = true;
        }
        QMutexLocker lock(&m_state->mutex);
        if (projectId != m_state->catalog.project.projectId
            || purpose != project::RuntimeCatalogPurpose::Realtime) m_state->wrongThread = true;
        changeIdentity(*m_state, ReadStage::Catalog);
        if (m_state->catalogFailure)
            return persistence::DbResult<project::RuntimeCatalogSnapshot>::failure(
                {*m_state->catalogFailure, {}, {}, false});
        return persistence::DbResult<project::RuntimeCatalogSnapshot>::success(m_state->catalog);
    }
    persistence::DbResult<void> verifyBaseline(const project::Project &baseline) override
    {
        verifyThread();
        ++m_state->baselineReads;
        QMutexLocker lock(&m_state->mutex);
        if (baseline.projectId != m_state->catalog.project.projectId
            || baseline.activeRevisionId != m_state->catalog.project.activeRevisionId
            || baseline.rowVersion != m_state->catalog.project.rowVersion) m_state->wrongThread = true;
        changeIdentity(*m_state, ReadStage::Baseline);
        return m_state->baselineChanged
            ? persistence::DbResult<void>::failure({persistence::DbErrorCode::Conflict, {}, {}, false})
            : persistence::DbResult<void>::success();
    }
private:
    void verifyThread()
    {
        if (m_thread == m_state->mainThread || m_thread != QThread::currentThread())
            m_state->wrongThread = true;
    }
    std::shared_ptr<State> m_state;
    QThread *m_thread;
};

std::shared_ptr<State> initial()
{
    auto state = std::make_shared<State>();
    const auto now = QDateTime::currentDateTimeUtc();
    state->user.userId = QStringLiteral("user-1");
    state->user.username = QStringLiteral("diagnostic-reader");
    state->user.normalizedUsername = state->user.username;
    state->user.displayName = QStringLiteral("诊断只读用户");
    state->user.authzVersion = 7;
    state->user.rowVersion = 1;
    state->user.createdAtUtc = now.addDays(-1);
    state->user.updatedAtUtc = now;
    state->authorization.authzVersion = state->user.authzVersion;
    state->authorization.bindings = {grant(diagnosticActions())};
    state->issued = *identity::SessionTokenService{}.issue(state->user, now);
    state->catalog.project.projectId = QStringLiteral("project-1");
    state->catalog.project.name = QStringLiteral("电站");
    state->catalog.project.status = project::ProjectStatus::Active;
    state->catalog.project.activeRevisionId = QStringLiteral("revision-1");
    state->catalog.project.rowVersion = 3;
    const auto channelKey = project::runtimeCatalogChannelKey(u"node-1", u"channel-1");
    state->catalog.channels = {{channelKey, QStringLiteral("node-1"),
        QStringLiteral("channel-1"), QStringLiteral("已发布采集通道"), false}};
    for (int index = 1; index <= 2; ++index) {
        project::RuntimeCatalogPoint point;
        point.pointId = QStringLiteral("point-%1").arg(index);
        point.name = index == 1 ? QStringLiteral("断路器位置") : QStringLiteral("other-point-secret-name");
        point.unit = QStringLiteral("状态");
        point.valueKind = QStringLiteral("double_point");
        point.metadataRevisionId = QStringLiteral("revision-1");
        point.metadataUnavailable = false;
        point.sourceStatus = QStringLiteral("active");
        point.sources = {{QStringLiteral("node-1"), QStringLiteral("channel-1"),
            QStringLiteral("binding-%1").arg(index), true}};
        point.channelKeys.insert(channelKey);
        state->catalog.points.append(point);
    }
    auto snapshot = std::make_shared<realtime::PointPartitionSnapshot>();
    snapshot->identity = {QStringLiteral("project-1"), QStringLiteral("node-1"),
        QStringLiteral("instance-1"), QStringLiteral("revision-1"), QStringLiteral("stream-1")};
    snapshot->snapshotId = QStringLiteral("snapshot-1");
    snapshot->sessionEpoch = 9007199254740993ULL;
    snapshot->nextSequence = 9007199254740995ULL;
    snapshot->availability = realtime::PartitionAvailability::Current;
    for (int index = 1; index <= 2; ++index) {
        realtime::PointState point;
        point.pointId = QStringLiteral("point-%1").arg(index);
        point.bindingId = QStringLiteral("binding-%1").arg(index);
        point.channelId = QStringLiteral("channel-1");
        point.sourceGeneration = 9007199254740997ULL;
        point.value = QStringLiteral("secret-point-value-%1").arg(index);
        point.quality.validity = realtime::Validity::Good;
        point.quality.freshness = realtime::Freshness::Fresh;
        point.quality.raw = realtime::RawQuality{QStringLiteral("iec104"), std::numeric_limits<quint64>::max()};
        point.sourceTime = realtime::SourceInstant{{-123, 456789123}, realtime::TimePrecision::Nanosecond, false};
        point.receivedTime = {124, 987654321};
        snapshot->sourceGenerations.insert(point.bindingId, point.sourceGeneration);
        snapshot->points.insert(point.pointId, point);
    }
    state->observation.nodeOnline = true;
    state->observation.projectRegistered = true;
    state->observation.expectedRevision = QStringLiteral("revision-1");
    state->observation.reportedRevision = QStringLiteral("revision-1");
    state->observation.authenticatedSessionEpoch = snapshot->sessionEpoch;
    state->observation.snapshot = std::move(snapshot);
    return state;
}

struct Fixture {
    explicit Fixture(std::shared_ptr<State> value = initial())
        : state(std::move(value)), auth([s = state](QString *) {
              return std::make_unique<IdentityBackend>(s);
          }), api(auth, [s = state] { return std::make_unique<CatalogBackend>(s); },
          [s = state](QStringView projectId, QStringView nodeId) {
              ++s->runtimeReads;
              if (QThread::currentThread() == s->mainThread) s->wrongThread = true;
              QMutexLocker lock(&s->mutex);
              if (projectId != u"project-1" || nodeId != u"node-1") s->wrongThread = true;
              changeIdentity(*s, ReadStage::Runtime);
              auto result = s->observation;
              if (s->failRuntime) result.available = false;
              return result;
          }) {}
    ~Fixture()
    {
        state->holdCatalog = false;
        state->releaseCatalog.release(static_cast<int>(app::PointDiagnosticsHttpApi::MaximumInFlight));
        api.stop();
        auth.stop();
    }
    std::shared_ptr<State> state;
    identity::BoundedAuthenticationWorker auth;
    app::PointDiagnosticsHttpApi api;
};

transport::HttpRequest request(const State &state, QString query = QStringLiteral("projectId=project-1&pointId=point-1"))
{
    transport::HttpRequest result;
    result.method = QStringLiteral("GET");
    result.path = QStringLiteral("/api/v1/diagnostics/point");
    result.query = std::move(query);
    result.requestId = QStringLiteral("diagnostics-test");
    result.headers.insert(QStringLiteral("cookie"),
        QString::fromLatin1(app::session_http::kSessionCookieName) + u'=' + state.issued.rawToken);
    return result;
}

transport::HttpResponse read(Fixture &fixture, transport::HttpRequest input)
{
    auto result = fixture.api.point(input);
    result.waitForFinished();
    return result.result();
}
transport::HttpResponse read(Fixture &fixture) { return read(fixture, request(*fixture.state)); }
QJsonObject json(const transport::HttpResponse &response) { return QJsonDocument::fromJson(response.body).object(); }
bool noStore(const transport::HttpResponse &response)
{
    for (const auto &header : response.headers)
        if (header.first.toLower() == "cache-control" && header.second.contains("no-store")) return true;
    return false;
}
bool containsKey(const QJsonValue &value, QStringView key)
{
    if (value.isObject()) {
        const auto object = value.toObject();
        if (object.contains(key.toString())) return true;
        for (auto item = object.constBegin(); item != object.constEnd(); ++item)
            if (containsKey(item.value(), key)) return true;
    } else if (value.isArray()) {
        for (const auto &item : value.toArray()) if (containsKey(item, key)) return true;
    }
    return false;
}
} // namespace

class PointDiagnosticsHttpTest final : public QObject {
    Q_OBJECT
private slots:
    void ancestorDiagnosticsRequiresOneBindingAndCurrentGraph();
    void pointScopedDiagnosticDoesNotNeedPointReadOrExposeValues();
    void bindingActionsAndScopeCannotBeCombined_data();
    void bindingActionsAndScopeCannotBeCombined();
    void malformedQueryAndCookie_data();
    void malformedQueryAndCookie();
    void currentAuthorizationIsCheckedAfterEveryRead_data();
    void currentAuthorizationIsCheckedAfterEveryRead();
    void changedBaselineAndUnavailableObservation();
    void missingAndInactivePublishedPoint();
    void disabledAndAmbiguousSourcesNeverReadRuntime_data();
    void disabledAndAmbiguousSourcesNeverReadRuntime();
    void mismatchedVersionsRemainSeparateAndNotCurrent();
    void boundedCapacityStopAndResumeKeepRepositoriesOnTheirThread();
    void stopDuringCatalogReadDoesNotReturnCachedResults();
};

void PointDiagnosticsHttpTest::pointScopedDiagnosticDoesNotNeedPointReadOrExposeValues()
{
    Fixture fixture;
    QVERIFY(fixture.auth.start());
    const auto response = read(fixture);
    QCOMPARE(response.status, 200);
    QVERIFY(noStore(response));
    const auto body = json(response);
    QCOMPARE(body["schemaVersion"].toInt(), 1);
    QCOMPARE(body["projectId"].toString(), QStringLiteral("project-1"));
    QCOMPARE(body["pointId"].toString(), QStringLiteral("point-1"));
    QCOMPARE(body["availability"].toString(), QStringLiteral("current"));
    QVERIFY(body["issues"].toArray().isEmpty());
    QCOMPARE(body["published"].toObject()["revisionId"].toString(), QStringLiteral("revision-1"));
    QCOMPARE(body["published"].toObject()["sources"].toArray().size(), 1);
    QCOMPARE(body["published"].toObject()["sources"].toArray()[0].toObject()["channelName"].toString(),
        QStringLiteral("已发布采集通道"));
    const auto runtime = body["runtime"].toObject();
    QCOMPARE(runtime["authenticatedSessionEpoch"].toString(), QStringLiteral("9007199254740993"));
    const auto snapshot = runtime["snapshot"].toObject();
    QCOMPARE(snapshot["sessionEpoch"].toString(), QStringLiteral("9007199254740993"));
    QCOMPARE(snapshot["nextSequence"].toString(), QStringLiteral("9007199254740995"));
    QCOMPARE(snapshot["expectedSourceGeneration"].toString(), QStringLiteral("9007199254740997"));
    const auto point = snapshot["point"].toObject();
    QCOMPARE(point["sourceGeneration"].toString(), QStringLiteral("9007199254740997"));
    QCOMPARE(point["quality"].toObject()["raw"].toObject()["bits"].toString(), QStringLiteral("18446744073709551615"));
    QCOMPARE(point["sourceTime"].toObject()["seconds"].toString(), QStringLiteral("-123"));
    QCOMPARE(point["sourceTime"].toObject()["nanos"].toInt(), 456789123);
    QCOMPARE(point["sourceTime"].toObject()["trust"].toString(), QStringLiteral("untrusted"));
    QCOMPARE(point["receivedTime"].toObject()["seconds"].toString(), QStringLiteral("124"));
    QCOMPARE(point["receivedTime"].toObject()["nanos"].toInt(), 987654321);
    QVERIFY(!containsKey(body, u"value"));
    QVERIFY(!containsKey(body, u"points"));
    QVERIFY(!containsKey(body, u"sourceGenerations"));
    QVERIFY(!response.body.contains("point-2"));
    QVERIFY(!response.body.contains("binding-2"));
    QVERIFY(!response.body.contains("other-point-secret-name"));
    QVERIFY(!response.body.contains("secret-point-value"));
    QVERIFY(!fixture.state->authorization.bindings[0].permissions.contains(QStringLiteral("point.read")));
    fixture.api.stop();
    QVERIFY(fixture.auth.stop());
    QCOMPARE(fixture.state->repositoriesCreated.load(), 1);
    QCOMPARE(fixture.state->repositoriesDestroyed.load(), 1);
    QVERIFY(!fixture.state->wrongThread);
}

void PointDiagnosticsHttpTest::bindingActionsAndScopeCannotBeCombined_data()
{
    QTest::addColumn<int>("scenario");
    QTest::newRow("missing-workspace") << 0;
    QTest::newRow("missing-diagnostic-action") << 1;
    QTest::newRow("split-actions-on-same-point") << 2;
    QTest::newRow("diagnostic-and-workspace-different-points") << 3;
    QTest::newRow("full-actions-wrong-point-plus-point-read") << 4;
    QTest::newRow("point-read-alone") << 5;
    QTest::newRow("untrusted-station-ancestor") << 6;
    QTest::newRow("project-workspace-and-point-diagnostic-split") << 7;
}
void PointDiagnosticsHttpTest::bindingActionsAndScopeCannotBeCombined()
{
    QFETCH(int, scenario);
    Fixture fixture;
    const QSet<QString> diagnostic{QStringLiteral("diagnostics.read")};
    const QSet<QString> workspace{QStringLiteral("workspace.diagnostics.enter")};
    switch (scenario) {
    case 0: fixture.state->authorization.bindings = {grant(diagnostic)}; break;
    case 1: fixture.state->authorization.bindings = {grant(workspace)}; break;
    case 2: fixture.state->authorization.bindings = {grant(diagnostic), grant(workspace)}; break;
    case 3: fixture.state->authorization.bindings = {grant(diagnostic), grant(workspace,
        identity::ScopeType::Point, QStringLiteral("point-2"))}; break;
    case 4: fixture.state->authorization.bindings = {grant(diagnosticActions(), identity::ScopeType::Point,
        QStringLiteral("point-2")), grant({QStringLiteral("point.read")})}; break;
    case 5: fixture.state->authorization.bindings = {grant({QStringLiteral("point.read")})}; break;
    case 6: fixture.state->authorization.bindings = {grant(diagnosticActions(), identity::ScopeType::Station,
        QStringLiteral("station-1"))}; break;
    case 7: fixture.state->authorization.bindings = {grant(diagnostic), grant(workspace,
        identity::ScopeType::Project, QStringLiteral("project-1"))}; break;
    }
    QVERIFY(fixture.auth.start());
    const auto response = read(fixture);
    QCOMPARE(response.status, 403);
    QVERIFY(noStore(response));
    QVERIFY(!json(response).contains("published"));
    QCOMPARE(fixture.state->repositoriesCreated.load(), 0);
    QCOMPARE(fixture.state->runtimeReads.load(), 0);
}

void PointDiagnosticsHttpTest::malformedQueryAndCookie_data()
{
    QTest::addColumn<QString>("query");
    QTest::addColumn<QString>("method");
    QTest::addColumn<QByteArray>("body");
    QTest::addColumn<QString>("cookieMode");
    QTest::addColumn<int>("status");
    const QString good = QStringLiteral("projectId=project-1&pointId=point-1");
    const auto badQuery = [&](const char *name, QString value) {
        QTest::newRow(name) << value << QStringLiteral("GET") << QByteArray{} << QStringLiteral("valid") << 400;
    };
    badQuery("missing-point", QStringLiteral("projectId=project-1"));
    badQuery("missing-project", QStringLiteral("pointId=point-1"));
    badQuery("empty", {});
    badQuery("duplicate-point", good + QStringLiteral("&pointId=point-1"));
    badQuery("duplicate-project", good + QStringLiteral("&projectId=project-1"));
    badQuery("node-selected-by-client", good + QStringLiteral("&nodeId=node-1"));
    badQuery("revision-selected-by-client", good + QStringLiteral("&configRevision=revision-1"));
    badQuery("invalid-id", QStringLiteral("projectId=project-1&pointId=point%2F1"));
    badQuery("invalid-leading-character", QStringLiteral("projectId=-project&pointId=point-1"));
    badQuery("oversized-query", good + QStringLiteral("&unknown=") + QString(512, u'x'));
    QTest::newRow("wrong-method") << good << QStringLiteral("POST") << QByteArray{} << QStringLiteral("valid") << 400;
    QTest::newRow("request-body") << good << QStringLiteral("GET") << QByteArrayLiteral("{}") << QStringLiteral("valid") << 400;
    QTest::newRow("missing-cookie") << good << QStringLiteral("GET") << QByteArray{} << QStringLiteral("missing") << 401;
    QTest::newRow("malformed-cookie") << good << QStringLiteral("GET") << QByteArray{} << QStringLiteral("malformed") << 401;
    QTest::newRow("duplicate-cookie") << good << QStringLiteral("GET") << QByteArray{} << QStringLiteral("duplicate") << 401;
}
void PointDiagnosticsHttpTest::malformedQueryAndCookie()
{
    QFETCH(QString, query);
    QFETCH(QString, method);
    QFETCH(QByteArray, body);
    QFETCH(QString, cookieMode);
    QFETCH(int, status);
    Fixture fixture;
    QVERIFY(fixture.auth.start());
    auto input = request(*fixture.state, query);
    input.method = method;
    input.body = body;
    if (cookieMode == u"missing") input.headers.remove(QStringLiteral("cookie"));
    if (cookieMode == u"malformed") input.headers[QStringLiteral("cookie")] =
        QString::fromLatin1(app::session_http::kSessionCookieName) + QStringLiteral("=invalid");
    if (cookieMode == u"duplicate") input.headers[QStringLiteral("cookie")] +=
        QStringLiteral("; ") + input.headers[QStringLiteral("cookie")];
    const auto response = read(fixture, input);
    QCOMPARE(response.status, status);
    QVERIFY(noStore(response));
    QCOMPARE(fixture.state->repositoriesCreated.load(), 0);
    QVERIFY(!json(response).contains("published"));
}

void PointDiagnosticsHttpTest::currentAuthorizationIsCheckedAfterEveryRead_data()
{
    QTest::addColumn<int>("stage");
    QTest::addColumn<int>("change");
    QTest::addColumn<int>("status");
    const char *stages[] = {"catalog", "runtime", "baseline"};
    const char *changes[] = {"revoke", "invalidate-session", "expire-session"};
    for (int stage = 1; stage <= 3; ++stage)
        for (int change = 1; change <= 3; ++change) {
            const auto name = QByteArray(stages[stage - 1]) + '-' + changes[change - 1];
            QTest::newRow(name.constData()) << stage << change << (change == 1 ? 403 : change == 2 ? 401 : 503);
        }
}
void PointDiagnosticsHttpTest::currentAuthorizationIsCheckedAfterEveryRead()
{
    QFETCH(int, stage);
    QFETCH(int, change);
    QFETCH(int, status);
    Fixture fixture;
    fixture.state->changeAt = static_cast<ReadStage>(stage);
    fixture.state->change = static_cast<IdentityChange>(change);
    // Permission/session failure also takes precedence over a concurrent storage conflict.
    fixture.state->baselineChanged = stage == static_cast<int>(ReadStage::Baseline);
    QVERIFY(fixture.auth.start());
    const auto response = read(fixture);
    QCOMPARE(response.status, status);
    QVERIFY(noStore(response));
    QVERIFY(!json(response).contains("published"));
    QVERIFY(!json(response).contains("runtime"));
    QVERIFY(!response.body.contains("secret-point-value"));
    if (stage == static_cast<int>(ReadStage::Catalog)) QCOMPARE(fixture.state->runtimeReads.load(), 0);
    QVERIFY(!fixture.state->wrongThread);
}

void PointDiagnosticsHttpTest::changedBaselineAndUnavailableObservation()
{
    Fixture fixture;
    QVERIFY(fixture.auth.start());
    fixture.state->baselineChanged = true;
    auto response = read(fixture);
    QCOMPARE(response.status, 409);
    QVERIFY(!json(response).contains("published"));
    { QMutexLocker lock(&fixture.state->mutex); fixture.state->baselineChanged = false; fixture.state->failRuntime = true; }
    response = read(fixture);
    QCOMPARE(response.status, 503);
    QVERIFY(noStore(response));
    QVERIFY(!json(response).contains("runtime"));
    { QMutexLocker lock(&fixture.state->mutex);
      fixture.state->failRuntime = false;
      fixture.state->observation = diagnostics::RuntimeObservation{}; }
    response = read(fixture);
    QCOMPARE(response.status, 200);
    QCOMPARE(json(response)["availability"].toString(), QStringLiteral("offline"));
    QVERIFY(!json(response)["runtime"].toObject()["nodeOnline"].toBool());
    QVERIFY(json(response)["runtime"].toObject()["snapshot"].isNull());
    { QMutexLocker lock(&fixture.state->mutex); fixture.state->catalogFailure = persistence::DbErrorCode::CapacityExceeded; }
    response = read(fixture);
    QCOMPARE(response.status, 503);
    QVERIFY(!json(response).contains("published"));
    { QMutexLocker lock(&fixture.state->mutex); fixture.state->catalogFailure.reset(); fixture.state->authenticationAgeMillis = 3000; }
    response = read(fixture);
    QCOMPARE(response.status, 503);
    QVERIFY(!json(response).contains("published"));
}

void PointDiagnosticsHttpTest::missingAndInactivePublishedPoint()
{
    Fixture fixture;
    QVERIFY(fixture.auth.start());
    { QMutexLocker lock(&fixture.state->mutex); fixture.state->catalog.points.removeFirst(); }
    auto response = read(fixture);
    QCOMPARE(response.status, 404);
    QCOMPARE(fixture.state->runtimeReads.load(), 0);
    QVERIFY(!json(response).contains("published"));
    { QMutexLocker lock(&fixture.state->mutex); fixture.state->catalog.project.status = project::ProjectStatus::PendingActivation; }
    response = read(fixture);
    QCOMPARE(response.status, 404);
    QCOMPARE(fixture.state->runtimeReads.load(), 0);
}

void PointDiagnosticsHttpTest::disabledAndAmbiguousSourcesNeverReadRuntime_data()
{
    QTest::addColumn<int>("scenario");
    QTest::addColumn<QString>("sourceStatus");
    QTest::newRow("no-source") << 0 << QStringLiteral("missing");
    QTest::newRow("disabled-source") << 1 << QStringLiteral("disabled");
    QTest::newRow("ambiguous-source") << 2 << QStringLiteral("ambiguous");
}
void PointDiagnosticsHttpTest::disabledAndAmbiguousSourcesNeverReadRuntime()
{
    QFETCH(int, scenario);
    QFETCH(QString, sourceStatus);
    Fixture fixture;
    auto &sources = fixture.state->catalog.points[0].sources;
    if (scenario == 0) sources.clear();
    if (scenario == 1) sources[0].enabled = false;
    if (scenario == 2) sources.append({QStringLiteral("node-2"), QStringLiteral("channel-2"),
        QStringLiteral("binding-extra"), true});
    QVERIFY(fixture.auth.start());
    const auto response = read(fixture);
    QCOMPARE(response.status, 200);
    const auto body = json(response);
    QCOMPARE(body["published"].toObject()["sourceStatus"].toString(), sourceStatus);
    QCOMPARE(body["availability"].toString(), QStringLiteral("no_observation"));
    QVERIFY(body["runtime"].isNull());
    QCOMPARE(fixture.state->runtimeReads.load(), 0);
    QCOMPARE(fixture.state->baselineReads.load(), 1);
}

void PointDiagnosticsHttpTest::mismatchedVersionsRemainSeparateAndNotCurrent()
{
    Fixture fixture;
    fixture.state->observation.reportedRevision = QStringLiteral("revision-old");
    QVERIFY(fixture.auth.start());
    auto response = read(fixture);
    QCOMPARE(response.status, 200);
    auto body = json(response);
    QCOMPARE(body["published"].toObject()["revisionId"].toString(), QStringLiteral("revision-1"));
    QCOMPARE(body["runtime"].toObject()["expectedRevision"].toString(), QStringLiteral("revision-1"));
    QCOMPARE(body["runtime"].toObject()["reportedRevision"].toString(), QStringLiteral("revision-old"));
    QCOMPARE(body["runtime"].toObject()["snapshot"].toObject()["configRevision"].toString(), QStringLiteral("revision-1"));
    QVERIFY(body["availability"].toString() != u"current");
    QVERIFY(body["issues"].toArray().contains(QStringLiteral("reported_revision_mismatch")));
    { QMutexLocker lock(&fixture.state->mutex);
      fixture.state->observation.reportedRevision = QStringLiteral("revision-1");
      fixture.state->observation.authenticatedSessionEpoch += 1; }
    response = read(fixture);
    QCOMPARE(response.status, 200);
    body = json(response);
    QVERIFY(body["availability"].toString() != u"current");
    QVERIFY(body["issues"].toArray().contains(QStringLiteral("session_epoch_mismatch")));
}

void PointDiagnosticsHttpTest::boundedCapacityStopAndResumeKeepRepositoriesOnTheirThread()
{
    Fixture fixture;
    QVERIFY(fixture.auth.start());
    fixture.state->holdCatalog = true;
    QVector<QFuture<transport::HttpResponse>> admitted;
    for (qsizetype index = 0; index < app::PointDiagnosticsHttpApi::MaximumInFlight; ++index)
        admitted.append(fixture.api.point(request(*fixture.state)));
    QCOMPARE(fixture.api.inFlight(), app::PointDiagnosticsHttpApi::MaximumInFlight);
    QVERIFY(fixture.state->catalogEntered.tryAcquire(2, 3000));
    const auto rejected = read(fixture);
    QCOMPARE(rejected.status, 503);
    QCOMPARE(fixture.api.rejectedCount(), quint64{1});
    QVERIFY(!json(rejected).contains("published"));
    fixture.state->holdCatalog = false;
    fixture.state->releaseCatalog.release(static_cast<int>(admitted.size()));
    for (auto &future : admitted) {
        future.waitForFinished();
        QCOMPARE(future.result().status, 200);
    }
    QTRY_COMPARE(fixture.api.inFlight(), qsizetype{0});
    fixture.api.stop();
    QCOMPARE(read(fixture).status, 503);
    QCOMPARE(fixture.api.rejectedCount(), quint64{2});
    fixture.api.resume();
    QCOMPARE(read(fixture).status, 200);
    fixture.api.stop();
    QVERIFY(fixture.auth.stop());
    QCOMPARE(fixture.state->repositoriesCreated.load(), fixture.state->repositoriesDestroyed.load());
    QVERIFY(!fixture.state->wrongThread);
    QVERIFY(!fixture.state->holdTimedOut);
}

void PointDiagnosticsHttpTest::stopDuringCatalogReadDoesNotReturnCachedResults()
{
    Fixture fixture;
    QVERIFY(fixture.auth.start());
    fixture.state->holdCatalog = true;
    auto future = fixture.api.point(request(*fixture.state));
    QVERIFY(fixture.state->catalogEntered.tryAcquire(1, 3000));
    std::thread release([state = fixture.state] {
        QThread::msleep(20);
        state->holdCatalog = false;
        state->releaseCatalog.release();
    });
    fixture.api.stop();
    release.join();
    QVERIFY(future.isFinished());
    QCOMPARE(future.result().status, 503);
    QVERIFY(!json(future.result()).contains("published"));
    QCOMPARE(fixture.api.inFlight(), qsizetype{0});
    fixture.api.resume();
    QCOMPARE(read(fixture).status, 200);
    fixture.api.stop();
    QVERIFY(fixture.auth.stop());
    QVERIFY(!fixture.state->wrongThread);
    QVERIFY(!fixture.state->holdTimedOut);
}

void PointDiagnosticsHttpTest::ancestorDiagnosticsRequiresOneBindingAndCurrentGraph()
{
    Fixture fixture; QVERIFY(fixture.auth.start());
    auto inherited = scope_read_test::descendant(grant(diagnosticActions(), identity::ScopeType::Area, "area-parent"));
    fixture.state->authorization.bindings = {inherited};
    auto resolver = std::make_shared<scope_read_test::Resolver>(); fixture.api.setScopeReadAccess(resolver->access());
    auto response = fixture.api.point(request(*fixture.state)); response.waitForFinished(); QCOMPARE(response.result().status, 200);
    auto onlyEntry = inherited; onlyEntry.permissions = {"workspace.diagnostics.enter"};
    auto onlyRead = inherited; onlyRead.permissions = {"diagnostics.read"};
    { QMutexLocker lock(&fixture.state->mutex); fixture.state->authorization.bindings = {onlyEntry, onlyRead}; }
    auto denied = fixture.api.point(request(*fixture.state)); denied.waitForFinished(); QCOMPARE(denied.result().status, 403);
    resolver->close();
    { QMutexLocker lock(&fixture.state->mutex); fixture.state->authorization.bindings = {grant(diagnosticActions(), identity::ScopeType::Project, "project-1")}; }
    denied = fixture.api.point(request(*fixture.state)); denied.waitForFinished(); QCOMPARE(denied.result().status, 403);
}

QTEST_GUILESS_MAIN(PointDiagnosticsHttpTest)
#include "test_point_diagnostics_http_api.moc"
