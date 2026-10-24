#include "ScopeReadTestSupport.h"
#include "powercommscada/app/AuthenticationHttpApi.h"
#include "powercommscada/app/HistoryQueryHttpApi.h"
#include "powercommscada/identity/AuthenticationWorker.h"
#include "powercommscada/identity/Session.h"

#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMutexLocker>
#include <QSemaphore>
#include <QTest>
#include <QThread>

#include <algorithm>
#include <atomic>
#include <limits>
#include <stdexcept>
#include <thread>
#include <tuple>

using namespace powercommscada;

namespace {
enum class Endpoint { Points, Events, RawTrend, PreservedTrend };
enum class Change {
    None, Revoke, Invalidate, Expire, ZeroVersion, VersionMismatch,
    AuthenticationFailure, OldEvaluation, FutureEvaluation, HoldAuthentication,
    SessionVersionChanged, RevokeSecondPoint, MissingEvaluation, NonUtcEvaluation
};

struct State {
    QMutex mutex;
    identity::UserAccount user;
    identity::AuthorizationSnapshot authorization;
    identity::IssuedSession issued;
    bool validSession = true;
    bool authenticationUnavailable = false;
    int authenticationAgeMillis = 0;
    int evaluationMode = 0;
    Change changeDuringRead = Change::None;
    QStringList pointsRead;
    std::optional<app::HistoryQuery> lastQuery;
    std::atomic<bool> holdReader{false};
    std::atomic<bool> holdAuthentication{false};
    QSemaphore readerEntered;
    QSemaphore releaseReader;
    QSemaphore authenticationEntered;
    QSemaphore releaseAuthentication;
    std::atomic<bool> holdTimedOut{false};
    std::atomic<bool> throwReader{false};
    std::atomic<bool> emptyRows{false};
    std::atomic<bool> readerFailure{false};
    std::atomic<int> sampleCount{2};
    std::atomic<bool> discreteChanges{false};
    std::atomic<bool> invalidRows{false};
    std::atomic<bool> wrongThread{false};
    std::atomic<int> reads{0};
    std::atomic<int> sessionReads{0};
    std::atomic<int> backendsCreated{0};
    std::atomic<int> backendsDestroyed{0};
    std::atomic<int> readerScopesCreated{0};
    std::atomic<int> readerScopesDestroyed{0};
    QThread *mainThread = QThread::currentThread();
};

identity::RoleBinding grant(QString pointId, QSet<QString> actions = {QStringLiteral("history.read")})
{
    identity::RoleBinding result;
    result.subjectId = QStringLiteral("user-1");
    result.roleId = QStringLiteral("history-reader");
    result.projectId = QStringLiteral("project-1");
    result.scopeType = identity::ScopeType::Point;
    result.scopeId = std::move(pointId);
    result.permissions = std::move(actions);
    return result;
}

std::shared_ptr<State> initial()
{
    auto result = std::make_shared<State>();
    const auto now = QDateTime::currentDateTimeUtc();
    result->user.userId = QStringLiteral("user-1");
    result->user.username = QStringLiteral("history-reader");
    result->user.normalizedUsername = result->user.username;
    result->user.displayName = QStringLiteral("历史只读用户");
    result->user.authzVersion = 7;
    result->user.rowVersion = 1;
    result->user.createdAtUtc = now.addDays(-1);
    result->user.updatedAtUtc = now;
    result->authorization.authzVersion = result->user.authzVersion;
    result->authorization.bindings = {grant(QStringLiteral("point-1")), grant(QStringLiteral("point-2"))};
    result->issued = *identity::SessionTokenService{}.issue(result->user, now);
    return result;
}

void applyChange(State &state, Change change)
{
    switch (change) {
    case Change::Revoke: state.authorization.bindings.clear(); break;
    case Change::Invalidate: state.validSession = false; break;
    case Change::Expire: {
        const auto now = QDateTime::currentDateTimeUtc();
        state.issued.record.createdAtUtc = now.addSecs(-60);
        state.issued.record.lastActivityAtUtc = now.addSecs(-60);
        state.issued.record.idleExpiresAtUtc = now.addSecs(-1);
        break;
    }
    case Change::ZeroVersion: state.authorization.authzVersion = 0; break;
    case Change::VersionMismatch: ++state.authorization.authzVersion; break;
    case Change::AuthenticationFailure: state.authenticationUnavailable = true; break;
    case Change::OldEvaluation: state.authenticationAgeMillis = 3000; break;
    case Change::FutureEvaluation: state.authenticationAgeMillis = -3000; break;
    case Change::MissingEvaluation: state.evaluationMode = 1; break;
    case Change::NonUtcEvaluation: state.evaluationMode = 2; break;
    case Change::HoldAuthentication: state.holdAuthentication = true; break;
    case Change::SessionVersionChanged: ++state.user.authzVersion; ++state.authorization.authzVersion; break;
    case Change::RevokeSecondPoint:
        state.authorization.bindings.erase(std::remove_if(state.authorization.bindings.begin(),
            state.authorization.bindings.end(), [](const auto &binding) {
                return binding.scopeId == u"point-2";
            }), state.authorization.bindings.end());
        break;
    case Change::None: break;
    }
}

class IdentityBackend final : public identity::IIdentityBackend {
public:
    explicit IdentityBackend(std::shared_ptr<State> state)
        : m_state(std::move(state)), m_thread(QThread::currentThread())
    {
        ++m_state->backendsCreated;
        verifyThread();
    }
    ~IdentityBackend() override { verifyThread(); ++m_state->backendsDestroyed; }
    identity::AuthenticationResult authenticate(identity::AuthenticationRequest) override { return {}; }
    identity::LogoutResult logout(identity::LogoutRequest) override { return {}; }
    identity::CurrentSessionResult currentSession(identity::CurrentSessionRequest request) override
    {
        verifyThread();
        ++m_state->sessionReads;
        if (m_state->holdAuthentication.load()) {
            m_state->authenticationEntered.release();
            if (!m_state->releaseAuthentication.tryAcquire(1, 5000)) m_state->holdTimedOut = true;
        }
        QMutexLocker lock(&m_state->mutex);
        if (m_state->authenticationUnavailable) return {};
        if (!m_state->validSession || request.rawToken != m_state->issued.rawToken)
            return {identity::CurrentSessionOutcome::InvalidSession,
                identity::CurrentSessionDiagnostic::SessionNotFound, std::nullopt};
        identity::CurrentSessionSuccess result;
        result.user = m_state->user;
        result.session = m_state->issued.record;
        result.authorization = m_state->authorization;
        auto evaluatedAt = request.nowUtc.addMSecs(-m_state->authenticationAgeMillis);
        if (m_state->evaluationMode == 1) evaluatedAt = {};
        if (m_state->evaluationMode == 2) evaluatedAt = evaluatedAt.toOffsetFromUtc(3600);
        return {identity::CurrentSessionOutcome::Success, identity::CurrentSessionDiagnostic::None,
            std::move(result), evaluatedAt};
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

// Represents the lifetime of a connection owned by an injected reader. In particular,
// exception and stop paths must destroy it on the thread that performed the read.
struct ReaderScope {
    explicit ReaderScope(std::shared_ptr<State> value)
        : state(std::move(value)), thread(QThread::currentThread())
    {
        ++state->readerScopesCreated;
        if (thread == state->mainThread) state->wrongThread = true;
    }
    ~ReaderScope()
    {
        if (thread != QThread::currentThread()) state->wrongThread = true;
        ++state->readerScopesDestroyed;
    }
    std::shared_ptr<State> state;
    QThread *thread;
};

void beginRead(State &state, const app::HistoryQuery &query)
{
    ++state.reads;
    if (state.holdReader.load()) {
        state.readerEntered.release();
        if (!state.releaseReader.tryAcquire(1, 5000)) state.holdTimedOut = true;
    }
    QMutexLocker lock(&state.mutex);
    state.pointsRead.append(query.pointId);
    state.lastQuery = query;
    applyChange(state, state.changeDuringRead);
}

history::HistorySample pointSample(const app::HistoryQuery &query, quint64 sequence)
{
    history::HistorySample result;
    result.identity = {query.projectId, QStringLiteral("node-1"), QStringLiteral("instance-1"),
        QStringLiteral("revision-old"), QStringLiteral("stream-1")};
    result.sessionEpoch = 9007199254740993ULL;
    result.sequence = sequence;
    result.point.pointId = query.pointId;
    result.point.bindingId = QStringLiteral("binding-1");
    result.point.channelId = QStringLiteral("channel-1");
    result.point.sourceGeneration = 9007199254740997ULL;
    result.point.value = quint64{9007199254740993ULL};
    result.point.quality.validity = realtime::Validity::Suspect;
    result.point.quality.freshness = realtime::Freshness::Stale;
    result.point.quality.raw = realtime::RawQuality{QStringLiteral("iec104"), std::numeric_limits<quint64>::max()};
    result.point.sourceTime = realtime::SourceInstant{{-123, 456789123}, realtime::TimePrecision::Nanosecond, false};
    result.point.receivedTime = {11, 140000000};
    return result;
}

history::EventHistorySample eventSample(const app::HistoryQuery &query, quint64 sequence)
{
    return {{query.projectId, QStringLiteral("node-1"), QStringLiteral("events-1")}, {
        {"eventId", QStringLiteral("event-%1").arg(sequence)}, {"eventKind", "pointTransition"},
        {"pointId", query.pointId}, {"bindingId", "binding-1"}, {"channelId", "channel-1"},
        {"sourceGeneration", "9007199254740997"}, {"sequence", QString::number(sequence)},
        {"sourceEventId", "设备事件 5"}, {"sourceSequence", "77"},
        {"effectiveConfigRevision", "revision-old"}, {"origin", "replay"},
        {"value", QJsonObject{{"kind", "doublePoint"}, {"value", "intermediate"}}},
        {"quality", QJsonObject{{"validity", "suspect"}, {"freshness", "stale"},
            {"test", false}, {"substituted", false},
            {"raw", QJsonObject{{"protocol", "iec104"}, {"bits", "128"}}}}},
        {"sourceTime", QJsonObject{{"seconds", "-123"}, {"nanos", 456789123},
            {"precision", "nanosecond"}, {"trust", "untrusted"}}},
        {"receivedTime", QJsonObject{{"seconds", "11"}, {"nanos", 140000000}}}
    }};
}

struct Fixture {
    Fixture() : state(initial()), auth([s = state](QString *) {
        return std::make_unique<IdentityBackend>(s);
    }), api(auth, [s = state](const app::HistoryQuery &query) {
        ReaderScope owner(s);
        beginRead(*s, query);
        if (s->throwReader.load()) throw std::runtime_error("private reader exception");
        if (s->readerFailure.load())
            return persistence::DbResult<QVector<history::HistorySample>>::failure(
                {persistence::DbErrorCode::Unavailable, {}, QStringLiteral("private database failure"), false});
        QVector<history::HistorySample> rows;
        if (s->emptyRows.load())
            return persistence::DbResult<QVector<history::HistorySample>>::success(std::move(rows));
        for (quint64 sequence = 1; sequence <= static_cast<quint64>(s->sampleCount.load()); ++sequence) {
            if (query.after && sequence <= query.after->sequence) continue;
            auto sample = pointSample(query, sequence);
            if (s->discreteChanges.load()) sample.point.value = sequence;
            if (s->invalidRows.load()) sample.identity.projectId = QStringLiteral("private-other-project");
            rows.append(std::move(sample));
        }
        return persistence::DbResult<QVector<history::HistorySample>>::success(std::move(rows));
    })
    {
        api.setEventReader([s = state](const app::HistoryQuery &query) {
            ReaderScope owner(s);
            beginRead(*s, query);
            if (s->throwReader.load()) throw std::runtime_error("private event reader exception");
            if (s->readerFailure.load())
                return persistence::DbResult<QVector<history::EventHistorySample>>::failure(
                    {persistence::DbErrorCode::Unavailable, {}, QStringLiteral("private database failure"), false});
            QVector<history::EventHistorySample> rows;
            if (s->emptyRows.load())
                return persistence::DbResult<QVector<history::EventHistorySample>>::success(std::move(rows));
            for (quint64 sequence : {18ULL, 19ULL}) {
                if (query.eventAfter && sequence <= query.eventAfter->sequence) continue;
                auto sample = eventSample(query, sequence);
                if (s->invalidRows.load()) sample.stream.projectId = QStringLiteral("private-other-project");
                rows.append(std::move(sample));
            }
            return persistence::DbResult<QVector<history::EventHistorySample>>::success(std::move(rows));
        });
    }
    ~Fixture()
    {
        state->holdReader = false;
        state->holdAuthentication = false;
        state->releaseReader.release(32);
        state->releaseAuthentication.release(32);
        api.stop();
        auth.stop();
    }
    std::shared_ptr<State> state;
    identity::BoundedAuthenticationWorker auth;
    app::HistoryQueryHttpApi api;
};

transport::HttpRequest request(const State &state, Endpoint endpoint = Endpoint::Points)
{
    transport::HttpRequest result;
    result.method = QStringLiteral("GET");
    result.requestId = QStringLiteral("history-current-authorization-test");
    const bool trend = endpoint == Endpoint::RawTrend || endpoint == Endpoint::PreservedTrend;
    result.path = trend ? QStringLiteral("/api/v1/history/trends")
        : endpoint == Endpoint::Events ? QStringLiteral("/api/v1/history/events")
        : QStringLiteral("/api/v1/history/points");
    result.query = trend ? QStringLiteral("projectId=project-1&pointIds=point-1%2Cpoint-2&"
        "fromSeconds=10&fromNanos=0&throughSeconds=12&throughNanos=0&maxSamples=4&sampling=")
        + (endpoint == Endpoint::RawTrend ? QStringLiteral("raw") : QStringLiteral("preserveBreaks"))
        : QStringLiteral("projectId=project-1&pointId=point-1&"
            "fromSeconds=10&fromNanos=0&throughSeconds=12&throughNanos=0&limit=1");
    result.headers.insert(QStringLiteral("cookie"), QString::fromLatin1(
        app::AuthenticationHttpApi::sessionCookieName()) + u'=' + state.issued.rawToken);
    return result;
}

QFuture<transport::HttpResponse> submit(Fixture &fixture, Endpoint endpoint,
                                       const transport::HttpRequest &input)
{
    if (endpoint == Endpoint::Events) return fixture.api.queryEvents(input);
    if (endpoint == Endpoint::RawTrend || endpoint == Endpoint::PreservedTrend) return fixture.api.trends(input);
    return fixture.api.query(input);
}

transport::HttpResponse await(QFuture<transport::HttpResponse> future, int timeoutMillis = 8000)
{
    QElapsedTimer timer;
    timer.start();
    while (!future.isFinished() && timer.elapsed() < timeoutMillis) QTest::qWait(1);
    return future.isFinished() && future.resultCount() == 1 ? future.result()
        : transport::HttpResponse{599};
}

transport::HttpResponse read(Fixture &fixture, Endpoint endpoint = Endpoint::Points)
{
    return await(submit(fixture, endpoint, request(*fixture.state, endpoint)));
}
QJsonObject json(const transport::HttpResponse &response) { return QJsonDocument::fromJson(response.body).object(); }
bool noStore(const transport::HttpResponse &response)
{
    for (const auto &header : response.headers)
        if (header.first.toLower() == "cache-control" && header.second.contains("no-store")) return true;
    return false;
}
bool noSamples(const transport::HttpResponse &response)
{
    const auto body = json(response);
    return !body.contains("samples") && !body.contains("nextAfter") && !body.contains("series")
        && !response.body.contains("9007199254740993") && !response.body.contains("revision-old")
        && !response.body.contains("private reader exception")
        && !response.body.contains("private event reader exception");
}

void addEndpoints()
{
    QTest::addColumn<int>("endpoint");
    QTest::newRow("point-history") << static_cast<int>(Endpoint::Points);
    QTest::newRow("event-history") << static_cast<int>(Endpoint::Events);
    QTest::newRow("raw-trend") << static_cast<int>(Endpoint::RawTrend);
    QTest::newRow("preserved-trend") << static_cast<int>(Endpoint::PreservedTrend);
}
} // namespace

class HistoryQueryHttpTest final : public QObject {
    Q_OBJECT
private slots:
    void ancestorHistoryUsesCurrentTombstoneAndFinalEnqueueFence();
    void currentIdentityIsCheckedAfterReading_data();
    void currentIdentityIsCheckedAfterReading();
    void invalidIdentityNeverInvokesReader_data();
    void invalidIdentityNeverInvokesReader();
    void revokingOnePointRejectsEntireTrendBeforeNextRead_data();
    void revokingOnePointRejectsEntireTrendBeforeNextRead();
    void actionsAndScopeCannotBeCombined_data();
    void actionsAndScopeCannotBeCombined();
    void pointsPreservePaginationSourceTimeAndTypedValue();
    void eventsPreservePaginationOriginalProvenanceAndDoublePoint();
    void trendSuccessPreservesTypedValues_data();
    void trendSuccessPreservesTypedValues();
    void readerExceptionCompletesAndReleasesCapacity_data();
    void readerExceptionCompletesAndReleasesCapacity();
    void invalidRowsNeverLeak_data();
    void invalidRowsNeverLeak();
    void errorsAndEmptyRowsStillRequireCurrentAuthorization_data();
    void errorsAndEmptyRowsStillRequireCurrentAuthorization();
    void trendReductionFailureStillRequiresCurrentAuthorization_data();
    void trendReductionFailureStillRequiresCurrentAuthorization();
    void unavailableAuthenticationNeverInvokesReader_data();
    void unavailableAuthenticationNeverInvokesReader();
    void authenticationStoppedDuringReadDoesNotReturnSamples_data();
    void authenticationStoppedDuringReadDoesNotReturnSamples();
    void authenticationWaitIsBounded();
    void capacityStopAndResumePreserveThreadOwnership();
    void stopDuringReadFinishesWithoutSamples();
    void stopBeforeAuthenticationCompletesDoesNotNeedMainEventLoop();
};

void HistoryQueryHttpTest::ancestorHistoryUsesCurrentTombstoneAndFinalEnqueueFence()
{
    Fixture fixture; QVERIFY(fixture.auth.start());
    auto inherited = grant("area-parent"); inherited.scopeType = identity::ScopeType::Area;
    inherited.scopeMatchPolicy = identity::ScopeMatchPolicy::DescendantReadV1;
    fixture.state->authorization.bindings = {inherited};
    auto resolver = std::make_shared<scope_read_test::Resolver>();
    resolver->movePoint(u"point-1", "equipment-1", true);
    fixture.api.setScopeReadAccess(resolver->access());
    for (auto endpoint : {Endpoint::Points, Endpoint::Events, Endpoint::RawTrend}) {
        auto result = endpoint == Endpoint::Events ? fixture.api.queryEvents(request(*fixture.state, endpoint))
            : endpoint == Endpoint::Points ? fixture.api.query(request(*fixture.state, endpoint))
            : fixture.api.trends(request(*fixture.state, endpoint));
        result.waitForFinished(); QCOMPARE(result.result().status, 200);
        QVERIFY(result.result().outboundGuard);
    }
    auto old = fixture.api.queryEvents(request(*fixture.state, Endpoint::Events)); old.waitForFinished();
    resolver->movePoint(u"point-1", "equipment-2", true);
    bool sent = false; QVERIFY(!old.result().outboundGuard([&]{sent = true;})); QVERIFY(!sent);
    auto denied = fixture.api.queryEvents(request(*fixture.state, Endpoint::Events)); denied.waitForFinished();
    QCOMPARE(denied.result().status, 403);
    fixture.api.stop(); fixture.auth.stop();
}
void HistoryQueryHttpTest::currentIdentityIsCheckedAfterReading_data()
{
    QTest::addColumn<int>("endpoint");
    QTest::addColumn<int>("change");
    QTest::addColumn<int>("status");
    const char *endpoints[] = {"point-history", "event-history", "raw-trend", "preserved-trend"};
    const std::tuple<Change, const char *, int> changes[] = {
        {Change::Revoke, "revoke", 403}, {Change::Invalidate, "invalidate", 401},
        {Change::Expire, "expire", 401}, {Change::ZeroVersion, "zero-version", 503},
        {Change::VersionMismatch, "version-mismatch", 503},
        {Change::AuthenticationFailure, "authentication-failure", 503},
        {Change::OldEvaluation, "old-evaluation", 503},
        {Change::FutureEvaluation, "future-evaluation", 503},
        {Change::MissingEvaluation, "missing-evaluation", 503},
        {Change::NonUtcEvaluation, "non-utc-evaluation", 503},
        {Change::SessionVersionChanged, "session-version-changed", 401}
    };
    for (int endpoint = 0; endpoint < 4; ++endpoint)
        for (const auto &[change, name, status] : changes) {
            const auto row = QByteArray(endpoints[endpoint]) + '-' + name;
            QTest::newRow(row.constData()) << endpoint << static_cast<int>(change) << status;
        }
}
void HistoryQueryHttpTest::currentIdentityIsCheckedAfterReading()
{
    QFETCH(int, endpoint);
    QFETCH(int, change);
    QFETCH(int, status);
    Fixture fixture;
    fixture.state->changeDuringRead = static_cast<Change>(change);
    QVERIFY(fixture.auth.start());
    const auto response = read(fixture, static_cast<Endpoint>(endpoint));
    QCOMPARE(response.status, status);
    QVERIFY(noStore(response));
    QVERIFY(noSamples(response));
    QCOMPARE(fixture.state->reads.load(), 1);
    QVERIFY(fixture.state->sessionReads.load() >= 2);
    QTRY_COMPARE(fixture.api.inFlight(), qsizetype{0});
    QVERIFY(!fixture.state->wrongThread);
}

void HistoryQueryHttpTest::invalidIdentityNeverInvokesReader_data()
{
    currentIdentityIsCheckedAfterReading_data();
}
void HistoryQueryHttpTest::invalidIdentityNeverInvokesReader()
{
    QFETCH(int, endpoint);
    QFETCH(int, change);
    QFETCH(int, status);
    Fixture fixture;
    applyChange(*fixture.state, static_cast<Change>(change));
    QVERIFY(fixture.auth.start());
    const auto response = read(fixture, static_cast<Endpoint>(endpoint));
    QCOMPARE(response.status, status);
    QVERIFY(noSamples(response));
    QVERIFY(noStore(response));
    QCOMPARE(fixture.state->reads.load(), 0);
}

void HistoryQueryHttpTest::revokingOnePointRejectsEntireTrendBeforeNextRead_data()
{
    QTest::addColumn<int>("endpoint");
    QTest::newRow("raw") << static_cast<int>(Endpoint::RawTrend);
    QTest::newRow("preserve-breaks") << static_cast<int>(Endpoint::PreservedTrend);
}
void HistoryQueryHttpTest::revokingOnePointRejectsEntireTrendBeforeNextRead()
{
    QFETCH(int, endpoint);
    Fixture fixture;
    fixture.state->changeDuringRead = Change::RevokeSecondPoint;
    QVERIFY(fixture.auth.start());
    const auto response = read(fixture, static_cast<Endpoint>(endpoint));
    QCOMPARE(response.status, 403);
    QVERIFY(noSamples(response));
    QCOMPARE(fixture.state->reads.load(), 1);
    QCOMPARE(fixture.state->pointsRead, QStringList{QStringLiteral("point-1")});
}

void HistoryQueryHttpTest::actionsAndScopeCannotBeCombined_data() { addEndpoints(); }
void HistoryQueryHttpTest::actionsAndScopeCannotBeCombined()
{
    QFETCH(int, endpoint);
    Fixture fixture;
    fixture.state->authorization.bindings = {
        grant(QStringLiteral("point-outside")),
        grant(QStringLiteral("point-1"), {QStringLiteral("point.read")}),
        grant(QStringLiteral("point-2"), {QStringLiteral("point.read")})};
    QVERIFY(fixture.auth.start());
    const auto response = read(fixture, static_cast<Endpoint>(endpoint));
    QCOMPARE(response.status, 403);
    QVERIFY(noSamples(response));
    QCOMPARE(fixture.state->reads.load(), 0);
}

void HistoryQueryHttpTest::pointsPreservePaginationSourceTimeAndTypedValue()
{
    Fixture fixture;
    QVERIFY(fixture.auth.start());
    auto response = read(fixture);
    QCOMPARE(response.status, 200);
    QVERIFY(noStore(response));
    const auto body = json(response);
    QCOMPARE(body["schemaVersion"].toInt(), 1);
    QCOMPARE(body["truncated"], QJsonValue(true));
    const auto samples = body["samples"].toArray();
    QCOMPARE(samples.size(), 1);
    const auto sample = samples.first().toObject();
    QCOMPARE(sample["sessionEpoch"].toString(), QStringLiteral("9007199254740993"));
    QCOMPARE(sample["configRevision"].toString(), QStringLiteral("revision-old"));
    const auto point = sample["point"].toObject();
    QCOMPARE(point["value"].toObject()["value"].toString(), QStringLiteral("9007199254740993"));
    QCOMPARE(point["sourceGeneration"].toString(), QStringLiteral("9007199254740997"));
    QCOMPARE(point["quality"].toObject()["validity"].toString(), QStringLiteral("suspect"));
    QCOMPARE(point["quality"].toObject()["raw"].toObject()["bits"].toString(), QStringLiteral("18446744073709551615"));
    QCOMPARE(point["sourceTime"].toObject()["seconds"].toString(), QStringLiteral("-123"));
    QCOMPARE(point["sourceTime"].toObject()["nanos"].toInt(), 456789123);
    QCOMPARE(point["sourceTime"].toObject()["trust"].toString(), QStringLiteral("untrusted"));
    QCOMPARE(point["receivedTime"].toObject()["seconds"].toString(), QStringLiteral("11"));
    QCOMPARE(body["nextAfter"].toObject()["sequence"].toString(), QStringLiteral("1"));
    QCOMPARE(fixture.state->lastQuery->limit, qsizetype{2});
    auto input = request(*fixture.state);
    input.query += QStringLiteral("&afterSeconds=11&afterNanos=140000000&"
        "afterNodeId=node-1&afterInstanceId=instance-1&afterStreamId=stream-1&"
        "afterSessionEpoch=9007199254740993&afterSequence=1");
    response = await(fixture.api.query(input));
    QCOMPARE(response.status, 200);
    QCOMPARE(json(response)["truncated"], QJsonValue(false));
    QVERIFY(json(response)["nextAfter"].isNull());
    QCOMPARE(json(response)["samples"].toArray().first().toObject()["sequence"].toString(), QStringLiteral("2"));
    QVERIFY(fixture.state->lastQuery->after.has_value());
    QCOMPARE(fixture.state->lastQuery->after->sessionEpoch, quint64{9007199254740993ULL});
    QCOMPARE(fixture.state->lastQuery->after->receivedTime.nanos, quint32{140000000});
}

void HistoryQueryHttpTest::eventsPreservePaginationOriginalProvenanceAndDoublePoint()
{
    Fixture fixture;
    QVERIFY(fixture.auth.start());
    const auto response = read(fixture, Endpoint::Events);
    QCOMPARE(response.status, 200);
    const auto body = json(response);
    QCOMPARE(body["truncated"], QJsonValue(true));
    const auto sample = body["samples"].toArray().first().toObject();
    const auto event = sample["event"].toObject();
    QCOMPARE(event, eventSample(*fixture.state->lastQuery, 18).event);
    QCOMPARE(event["value"].toObject()["kind"].toString(), QStringLiteral("doublePoint"));
    QCOMPARE(event["value"].toObject()["value"].toString(), QStringLiteral("intermediate"));
    QVERIFY(!sample.contains("sessionEpoch"));
    QVERIFY(!sample.contains("instanceId"));
    const auto cursor = body["nextAfter"].toObject();
    QCOMPARE(cursor["sequence"].toString(), QStringLiteral("18"));
    QVERIFY(!cursor.contains("sessionEpoch"));
    QVERIFY(!cursor.contains("instanceId"));
    auto input = request(*fixture.state, Endpoint::Events);
    input.query += QStringLiteral("&afterSeconds=11&afterNanos=140000000&"
        "afterNodeId=node-1&afterStreamId=events-1&afterSequence=18");
    const auto next = await(fixture.api.queryEvents(input));
    QCOMPARE(next.status, 200);
    QCOMPARE(json(next)["truncated"], QJsonValue(false));
    QVERIFY(json(next)["nextAfter"].isNull());
    QCOMPARE(json(next)["samples"].toArray().first().toObject()["event"].toObject()["sequence"].toString(), QStringLiteral("19"));
    QVERIFY(fixture.state->lastQuery->eventAfter.has_value());
    QVERIFY(!fixture.state->lastQuery->after.has_value());
}

void HistoryQueryHttpTest::trendSuccessPreservesTypedValues_data()
{
    revokingOnePointRejectsEntireTrendBeforeNextRead_data();
}
void HistoryQueryHttpTest::trendSuccessPreservesTypedValues()
{
    QFETCH(int, endpoint);
    Fixture fixture;
    QVERIFY(fixture.auth.start());
    const auto response = read(fixture, static_cast<Endpoint>(endpoint));
    QCOMPARE(response.status, 200);
    const auto series = json(response)["series"].toArray();
    QCOMPARE(series.size(), 2);
    for (int index = 0; index < series.size(); ++index) {
        const auto item = series.at(index).toObject();
        QCOMPARE(item["pointId"].toString(), QStringLiteral("point-%1").arg(index + 1));
        const auto sample = item["samples"].toArray().first().toObject();
        QCOMPARE(sample["point"].toObject()["value"].toObject()["value"].toString(), QStringLiteral("9007199254740993"));
        if (static_cast<Endpoint>(endpoint) == Endpoint::PreservedTrend)
            QCOMPARE(item["scannedCount"].toInt(), 2);
    }
}

void HistoryQueryHttpTest::readerExceptionCompletesAndReleasesCapacity_data() { addEndpoints(); }
void HistoryQueryHttpTest::readerExceptionCompletesAndReleasesCapacity()
{
    QFETCH(int, endpoint);
    Fixture fixture;
    QVERIFY(fixture.auth.start());
    fixture.state->throwReader = true;
    const auto response = read(fixture, static_cast<Endpoint>(endpoint));
    QCOMPARE(response.status, 503);
    QVERIFY(noSamples(response));
    QVERIFY(noStore(response));
    QTRY_COMPARE(fixture.api.inFlight(), qsizetype{0});
    QCOMPARE(fixture.state->readerScopesCreated.load(), fixture.state->readerScopesDestroyed.load());
    fixture.state->throwReader = false;
    QCOMPARE(read(fixture, static_cast<Endpoint>(endpoint)).status, 200);
    QVERIFY(!fixture.state->wrongThread);
}

void HistoryQueryHttpTest::invalidRowsNeverLeak_data() { addEndpoints(); }
void HistoryQueryHttpTest::invalidRowsNeverLeak()
{
    QFETCH(int, endpoint);
    Fixture fixture;
    QVERIFY(fixture.auth.start());
    fixture.state->invalidRows = true;
    const auto response = read(fixture, static_cast<Endpoint>(endpoint));
    QCOMPARE(response.status, 503);
    QVERIFY(noSamples(response));
    QVERIFY(!response.body.contains("private-other-project"));
}

void HistoryQueryHttpTest::errorsAndEmptyRowsStillRequireCurrentAuthorization_data()
{
    QTest::addColumn<int>("endpoint");
    QTest::addColumn<int>("readerOutcome");
    const char *endpoints[] = {"point-history", "event-history", "raw-trend", "preserved-trend"};
    const char *outcomes[] = {"empty", "database-failure", "exception", "invalid-rows"};
    for (int endpoint = 0; endpoint < 4; ++endpoint)
        for (int outcome = 0; outcome < 4; ++outcome) {
            const auto row = QByteArray(endpoints[endpoint]) + '-' + outcomes[outcome];
            QTest::newRow(row.constData()) << endpoint << outcome;
        }
}
void HistoryQueryHttpTest::errorsAndEmptyRowsStillRequireCurrentAuthorization()
{
    QFETCH(int, endpoint);
    QFETCH(int, readerOutcome);
    Fixture fixture;
    fixture.state->changeDuringRead = Change::Revoke;
    fixture.state->emptyRows = readerOutcome == 0;
    fixture.state->readerFailure = readerOutcome == 1;
    fixture.state->throwReader = readerOutcome == 2;
    fixture.state->invalidRows = readerOutcome == 3;
    QVERIFY(fixture.auth.start());
    const auto response = read(fixture, static_cast<Endpoint>(endpoint));
    QCOMPARE(response.status, 403);
    QVERIFY(noSamples(response));
    QVERIFY(!response.body.contains("private database failure"));
    QCOMPARE(fixture.state->reads.load(), 1);
    QTRY_COMPARE(fixture.api.inFlight(), qsizetype{0});
}

void HistoryQueryHttpTest::trendReductionFailureStillRequiresCurrentAuthorization_data()
{
    QTest::addColumn<int>("rowCount");
    QTest::addColumn<bool>("discreteChanges");
    QTest::addColumn<int>("status");
    QTest::newRow("dense-window") << 1000 << false << 409;
    QTest::newRow("insufficient-boundary-budget") << 3 << true << 422;
}
void HistoryQueryHttpTest::trendReductionFailureStillRequiresCurrentAuthorization()
{
    QFETCH(int, rowCount);
    QFETCH(bool, discreteChanges);
    QFETCH(int, status);
    Fixture fixture;
    fixture.state->sampleCount = rowCount;
    fixture.state->discreteChanges = discreteChanges;
    QVERIFY(fixture.auth.start());
    const auto original = read(fixture, Endpoint::PreservedTrend);
    QCOMPARE(original.status, status);
    QVERIFY(noSamples(original));
    QCOMPARE(fixture.state->reads.load(), 1);
    { QMutexLocker lock(&fixture.state->mutex); fixture.state->changeDuringRead = Change::Revoke; }
    const auto revoked = read(fixture, Endpoint::PreservedTrend);
    QCOMPARE(revoked.status, 403);
    QVERIFY(noSamples(revoked));
    QCOMPARE(fixture.state->reads.load(), 2);
}

void HistoryQueryHttpTest::unavailableAuthenticationNeverInvokesReader_data() { addEndpoints(); }
void HistoryQueryHttpTest::unavailableAuthenticationNeverInvokesReader()
{
    QFETCH(int, endpoint);
    Fixture fixture;
    const auto response = read(fixture, static_cast<Endpoint>(endpoint));
    QCOMPARE(response.status, 503);
    QVERIFY(noSamples(response));
    QCOMPARE(fixture.state->reads.load(), 0);
    QCOMPARE(fixture.state->sessionReads.load(), 0);
}

void HistoryQueryHttpTest::authenticationStoppedDuringReadDoesNotReturnSamples_data() { addEndpoints(); }
void HistoryQueryHttpTest::authenticationStoppedDuringReadDoesNotReturnSamples()
{
    QFETCH(int, endpoint);
    Fixture fixture;
    QVERIFY(fixture.auth.start());
    fixture.state->holdReader = true;
    auto future = submit(fixture, static_cast<Endpoint>(endpoint), request(*fixture.state, static_cast<Endpoint>(endpoint)));
    QTRY_VERIFY(fixture.state->readerEntered.available() > 0);
    QVERIFY(fixture.auth.stop());
    fixture.state->holdReader = false;
    fixture.state->releaseReader.release();
    const auto response = await(future);
    QCOMPARE(response.status, 503);
    QVERIFY(noSamples(response));
    QCOMPARE(fixture.state->reads.load(), 1);
    QTRY_COMPARE(fixture.api.inFlight(), qsizetype{0});
    QVERIFY(!fixture.state->wrongThread);
}

void HistoryQueryHttpTest::authenticationWaitIsBounded()
{
    Fixture fixture;
    QVERIFY(fixture.auth.start());
    const auto leaseProof = fixture.auth.authorizationLeaseProof();
    const auto oldEpoch = leaseProof->stamp();
    QVERIFY(leaseProof->usable(oldEpoch));
    fixture.state->changeDuringRead = Change::HoldAuthentication;
    auto future = fixture.api.query(request(*fixture.state));
    QTRY_VERIFY_WITH_TIMEOUT(fixture.state->authenticationEntered.available() > 0, 2000);
    QElapsedTimer timer;
    timer.start();
    const auto response = await(future, 2600);
    QCOMPARE(response.status, 503);
    QVERIFY(timer.elapsed() < 2600);
    QVERIFY(noSamples(response));
    // The deliberately blocked owner outlives its 1500 ms lease evidence.
    // Releasing the backend cannot revive that epoch, even when it succeeds.
    QVERIFY(!leaseProof->usable(oldEpoch));
    QTRY_COMPARE(fixture.api.inFlight(), qsizetype{0});
    fixture.state->holdAuthentication = false;
    fixture.state->releaseAuthentication.release();
    { QMutexLocker lock(&fixture.state->mutex); fixture.state->changeDuringRead = Change::None; }
    QCOMPARE(read(fixture).status, 503);
    QVERIFY(!leaseProof->usable(oldEpoch));
    QVERIFY(fixture.auth.stop());
    QVERIFY(fixture.auth.start());
    QVERIFY(leaseProof->stamp() != oldEpoch);
    QVERIFY(leaseProof->usable());
    QCOMPARE(read(fixture).status, 200);
    QVERIFY(!fixture.state->holdTimedOut);
}

void HistoryQueryHttpTest::capacityStopAndResumePreserveThreadOwnership()
{
    Fixture fixture;
    QVERIFY(fixture.auth.start());
    fixture.state->holdReader = true;
    QVector<QFuture<transport::HttpResponse>> admitted;
    for (qsizetype index = 0; index < app::HistoryQueryHttpApi::MaximumInFlight; ++index)
        admitted.append(fixture.api.query(request(*fixture.state)));
    QTRY_COMPARE(fixture.api.inFlight(), app::HistoryQueryHttpApi::MaximumInFlight);
    QTRY_VERIFY(fixture.state->readerEntered.available() >= 2);
    const auto rejected = read(fixture);
    QCOMPARE(rejected.status, 503);
    QVERIFY(noSamples(rejected));
    QCOMPARE(fixture.api.rejectedCount(), quint64{1});
    fixture.state->holdReader = false;
    fixture.state->releaseReader.release(16);
    for (auto &future : admitted) QCOMPARE(await(future).status, 200);
    QTRY_COMPARE(fixture.api.inFlight(), qsizetype{0});
    fixture.api.stop();
    QCOMPARE(read(fixture).status, 503);
    QCOMPARE(fixture.api.rejectedCount(), quint64{2});
    fixture.api.resume();
    QCOMPARE(read(fixture).status, 200);
    fixture.api.stop();
    QVERIFY(fixture.auth.stop());
    QCOMPARE(fixture.state->backendsCreated.load(), fixture.state->backendsDestroyed.load());
    QCOMPARE(fixture.state->readerScopesCreated.load(), fixture.state->readerScopesDestroyed.load());
    QVERIFY(!fixture.state->wrongThread);
    QVERIFY(!fixture.state->holdTimedOut);
}

void HistoryQueryHttpTest::stopDuringReadFinishesWithoutSamples()
{
    Fixture fixture;
    QVERIFY(fixture.auth.start());
    fixture.state->holdReader = true;
    auto future = fixture.api.queryEvents(request(*fixture.state, Endpoint::Events));
    QTRY_VERIFY(fixture.state->readerEntered.available() > 0);
    std::thread release([state = fixture.state] {
        QThread::msleep(20);
        state->holdReader = false;
        state->releaseReader.release();
    });
    fixture.api.stop();
    release.join();
    QVERIFY(future.isFinished());
    QCOMPARE(future.result().status, 503);
    QVERIFY(noSamples(future.result()));
    QCOMPARE(fixture.api.inFlight(), qsizetype{0});
    fixture.api.resume();
    QCOMPARE(read(fixture, Endpoint::Events).status, 200);
    QVERIFY(!fixture.state->wrongThread);
    QVERIFY(!fixture.state->holdTimedOut);
}

void HistoryQueryHttpTest::stopBeforeAuthenticationCompletesDoesNotNeedMainEventLoop()
{
    Fixture fixture;
    QVERIFY(fixture.auth.start());
    fixture.state->holdAuthentication = true;
    auto future = fixture.api.query(request(*fixture.state));
    // Intentionally do not pump QObject's event loop. Authentication and task
    // cancellation must be independent of a continuation queued to the UI thread.
    QVERIFY(fixture.state->authenticationEntered.tryAcquire(1, 2000));
    std::thread release([state = fixture.state] {
        QThread::msleep(20);
        state->holdAuthentication = false;
        state->releaseAuthentication.release();
    });
    fixture.api.stop();
    release.join();
    QVERIFY(future.isFinished());
    QCOMPARE(future.result().status, 503);
    QVERIFY(noSamples(future.result()));
    QCOMPARE(fixture.state->reads.load(), 0);
    QCOMPARE(fixture.api.inFlight(), qsizetype{0});
    fixture.api.resume();
    QCOMPARE(read(fixture).status, 200);
    QVERIFY(!fixture.state->wrongThread);
    QVERIFY(!fixture.state->holdTimedOut);
}

QTEST_GUILESS_MAIN(HistoryQueryHttpTest)
#include "test_history_query_http_api.moc"
