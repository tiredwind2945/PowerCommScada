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
    std::atomic<bool> calculatedRows{false};
    std::atomic<bool> wrongThread{false};
    std::atomic<int> reads{0};
    std::atomic<int> snapshotFactories{0}, exportAudits{0};
    std::atomic<int> retentionFactories{0}, retentionExecutes{0}, retentionCommits{0};
    bool retentionWrongPoint=false, retentionRevokeBeforeCommit=false;
    std::atomic<int> retentionTaskFactories{0}, retentionTaskCancels{0};
    std::atomic<int> retentionStepCommits{0};
    std::atomic<bool> retentionDrive{false},holdRetentionCommit{false},retentionRateLimited{false};
    QSemaphore retentionCommitEntered,releaseRetentionCommit;
    std::atomic<bool> retentionUnknownFirst{false},retentionDeniedFirst{false},holdUnknownOutput{false};
    QSemaphore unknownOutputEntered,releaseUnknownOutput;
    QThread *retentionUnknownThread=nullptr;
    QMap<QString,QJsonObject> retentionCommands;
    std::atomic<bool> retentionUnknownTransition{false};
    QString retentionUnknownAction;
    QVector<qint64> retentionCommitStarted,retentionCommitFinished;
    QString retentionTaskOwner="original-owner", retentionCancelActor;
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

history::HistorySample calculatedSample(const app::HistoryQuery &query,quint64 sequence) {
    history::HistorySample result;
    const QJsonObject value{{"kind","int64"},{"value","9223372036854775807"}};
    const QJsonObject quality{{"validity","good"},{"freshness","fresh"},{"test",false},{"substituted",false},{"raw",QJsonValue::Null}};
    const QJsonObject body{{"schemaVersion",1},{"sourceKind","calculated"},{"projectId",query.projectId},{"configRevision","revision-old"},{"pointId",query.pointId},{"definitionSha256",QString(64,'a')},{"executionId","execution-1"},{"sequence",QString::number(sequence)},
        {"availability","current"},{"value",value},{"quality",quality},{"sourceTime",QJsonValue::Null},{"calculatedAt",QJsonObject{{"seconds","11"},{"nanos",140000000}}},{"dependencies",QJsonArray{"point-2"}},{"evidence",QJsonArray{}},{"errorCode",""}};
    if(!history::HistorySampleCodec::fromCalculated(body,&result))qFatal("invalid calculated history fixture");return result;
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
            auto sample = s->calculatedRows?calculatedSample(query,sequence):pointSample(query, sequence);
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
        state->releaseRetentionCommit.release(32);
        state->releaseUnknownOutput.release(32);
        api.stop();
        auth.stop();
    }
    std::shared_ptr<State> state;
    identity::BoundedAuthenticationWorker auth;
    app::HistoryQueryHttpApi api;
};

void snapshots(Fixture &fixture)
{
    QVERIFY(fixture.auth.start());
    const auto state=fixture.state;
    fixture.api.setSnapshotReaders([state] {
        ++state->snapshotFactories;
        return persistence::DbResult<app::HistoryQueryHttpApi::Reader>::success([state](const app::HistoryQuery &query) {
            beginRead(*state,query); QVector<history::HistorySample> rows;
            const quint64 first=query.after?query.after->sequence+1:1;
            for(quint64 i=first;i<=quint64(state->sampleCount)&&rows.size()<query.limit;++i)rows.append(state->calculatedRows?calculatedSample(query,i):pointSample(query,i));
            return persistence::DbResult<QVector<history::HistorySample>>::success(rows);
        });
    },[state] {
        ++state->snapshotFactories;
        return persistence::DbResult<app::HistoryQueryHttpApi::EventReader>::success([state](const app::HistoryQuery &query) {
            beginRead(*state,query);QVector<history::EventHistorySample> rows;
            const quint64 first=query.eventAfter?query.eventAfter->sequence+1:1;
            for(quint64 i=first;i<=quint64(state->sampleCount)&&rows.size()<query.limit;++i)rows.append(eventSample(query,i));
            return persistence::DbResult<QVector<history::EventHistorySample>>::success(rows);
        });
    });
    fixture.api.setExportAuditor([state](const identity::audit::AuditEvent &event) {
        ++state->exportAudits; return identity::audit::validateAuditEvent(event);
    });
}

class RetentionBackend final:public history::IHistoryRetentionRepository {
public:
    explicit RetentionBackend(std::shared_ptr<State> state):m_state(std::move(state)){}
    persistence::DbResult<QJsonObject> inspect(const history::HistoryRetentionKey &)override{return success({{"enabled",false},{"retentionDays",1095},{"rowVersion","0"},{"retainedFrom",QJsonValue::Null},{"blockers",QJsonArray{"retentionDisabled"}},{"cleanupEligible",false}});}
    persistence::DbResult<QJsonObject> configure(const history::HistoryRetentionKey &,quint64,bool,quint32,const history::HistoryRetentionAuthorizer &auth)override{return auth().allowed?success({}):denied();}
    persistence::DbResult<QJsonObject> prepare(const history::HistoryRetentionKey &,QString,quint64,const history::HistoryRetentionAuthorizer &auth)override{return auth().allowed?success(original()):denied();}
    persistence::DbResult<QJsonObject> operation(QStringView,QStringView)override{return success(original());}
    persistence::DbResult<QJsonObject> execute(QStringView,QStringView,const history::HistoryRetentionAuthorizer &auth)override {
        ++m_state->retentionExecutes;if(!auth().allowed)return denied();
        if(m_state->retentionRevokeBeforeCommit){QMutexLocker lock(&m_state->mutex);m_state->authorization.bindings.clear();}
        if(!auth().allowed)return denied();++m_state->retentionCommits;return success(original());
    }
private:
    static persistence::DbResult<QJsonObject> success(QJsonObject value){return persistence::DbResult<QJsonObject>::success(std::move(value));}
    static persistence::DbResult<QJsonObject> denied(){return persistence::DbResult<QJsonObject>::failure({persistence::DbErrorCode::PermissionDenied,QStringLiteral("授权已变化"),QStringLiteral("HISTORY_RETENTION_FORBIDDEN"),false});}
    QJsonObject original()const{return {{"pointId",m_state->retentionWrongPoint?"point-2":"point-1"},{"kind","history"},{"recordId","operation-1"},{"payload",QJsonObject{{"state","completed"}}}};}
    std::shared_ptr<State> m_state;
};
void retentionBackend(Fixture &fixture) {
    fixture.api.setRetentionBackend([state=fixture.state]{++state->retentionFactories;
        return persistence::DbResult<std::unique_ptr<history::IHistoryRetentionRepository>>::success(std::make_unique<RetentionBackend>(state));},
        {QStringLiteral("https://scada.example")});
}
class RetentionTaskBackend final:public history::IRetentionTaskRepository {
public:
    explicit RetentionTaskBackend(std::shared_ptr<State> state):m_state(std::move(state)){}
    using Result=persistence::DbResult<QJsonObject>;
    Result inspect(const history::RetentionTarget &) override{return Result::success({});}
    Result configure(const history::RetentionTarget &,quint64,bool,quint32,quint32,const history::HistoryRetentionAuthorizer &,QString)override{return Result::success({});}
    Result create(QString,const history::RetentionTarget &,quint64,const history::HistoryRetentionAuthorizer &)override{return Result::success({});}
    Result task(QStringView project,QStringView id)override{return result(project,id,{},false);}
    Result prepareChunk(QStringView project,QStringView id,quint64,const history::HistoryRetentionAuthorizer &)override{
        if(m_state->retentionRateLimited)return Result::failure({persistence::DbErrorCode::Conflict,{},"RETENTION_RATE_LIMIT",false});
        return m_state->retentionDrive?result(project,id,"chunk-1",false):Result::success({});
    }
    Result commitChunk(QStringView project,QStringView id,QStringView,const history::HistoryRetentionAuthorizer &)override{
        if(!m_state->retentionDrive)return Result::success({});
        const auto count=++m_state->retentionStepCommits;QElapsedTimer elapsed;elapsed.start();
        {QMutexLocker lock(&m_state->mutex);m_state->retentionCommitStarted.append(elapsed.msecsSinceReference());}
        if(m_state->holdRetentionCommit.exchange(false)){
            m_state->retentionCommitEntered.release();
            if(!m_state->releaseRetentionCommit.tryAcquire(1,5000))m_state->holdTimedOut=true;
        }
        {QMutexLocker lock(&m_state->mutex);m_state->retentionCommitFinished.append(elapsed.msecsSinceReference()+elapsed.elapsed());}
        const bool unknown=m_state->retentionUnknownFirst.exchange(false),denied=m_state->retentionDeniedFirst.exchange(false);
        if(unknown||denied){
            {QMutexLocker lock(&m_state->mutex);m_state->retentionUnknownThread=QThread::currentThread();}
            m_state->holdUnknownOutput=true;
            return Result::failure({unknown?persistence::DbErrorCode::CommitResultUnknown:persistence::DbErrorCode::PermissionDenied,{},unknown?"RETENTION_COMMIT_UNKNOWN":"RETENTION_FORBIDDEN",false});
        }
        return result(project,id,{},count>=2);
    }
    Result transition(QStringView project,QStringView id,QStringView action,quint64,const history::HistoryRetentionAuthorizer &authorize,QString)override{
        const auto actor=authorize();if(!actor.allowed)return Result::failure({persistence::DbErrorCode::PermissionDenied,{},"RETENTION_FORBIDDEN",false});
        if(action==m_state->retentionUnknownAction&&m_state->retentionUnknownTransition.exchange(false)){
            {QMutexLocker lock(&m_state->mutex);m_state->retentionUnknownThread=QThread::currentThread();}
            m_state->holdUnknownOutput=true;
            return Result::failure({persistence::DbErrorCode::CommitResultUnknown,{},"RETENTION_COMMIT_UNKNOWN",false});
        }
        if(action==u"cancel"){++m_state->retentionTaskCancels;QMutexLocker lock(&m_state->mutex);m_state->retentionCancelActor=actor.actorId;}
        return task(project,id);
    }
    persistence::DbResult<history::RetentionCommandResult> transitionCommand(QStringView project,QStringView id,QStringView action,quint64 expected,const history::HistoryRetentionAuthorizer &authorize,QString operation)override{
        using Outcome=persistence::DbResult<history::RetentionCommandResult>;
        {QMutexLocker lock(&m_state->mutex);auto old=m_state->retentionCommands.constFind(operation);if(old!=m_state->retentionCommands.cend())return Outcome::success({*old,true});}
        auto changed=transition(project,id,action,expected,authorize,operation);if(!changed)return Outcome::failure(changed.error());
        {QMutexLocker lock(&m_state->mutex);m_state->retentionCommands.insert(operation,changed.value());}
        return Outcome::success({changed.takeValue(),false});
    }
    Result command(QStringView,QStringView operation)override{
        QMutexLocker lock(&m_state->mutex);auto old=m_state->retentionCommands.constFind(operation.toString());
        return old==m_state->retentionCommands.cend()?Result::failure({persistence::DbErrorCode::NotFound,{},"RETENTION_COMMAND_MISSING",false}):Result::success(*old);
    }
private:
    Result result(QStringView project,QStringView id,QString active,bool completed){
        return Result::success({{"projectId",project.toString()},{"taskId",id.toString()},
            {"record",QJsonObject{{"rowVersion","1"},{"payload",QJsonObject{{"actorId",m_state->retentionTaskOwner},
                {"state",completed?"completed":"running"},{"activeChunkId",active},
                {"committedRows",m_state->retentionStepCommits.load()>1?"1001":"1"}}}}}});
    }
    std::shared_ptr<State> m_state;
};
void retentionTaskBackend(Fixture &fixture){fixture.api.setRetentionTaskBackend([state=fixture.state]{++state->retentionTaskFactories;return persistence::DbResult<std::unique_ptr<history::IRetentionTaskRepository>>::success(std::make_unique<RetentionTaskBackend>(state));});retentionBackend(fixture);}
identity::RoleBinding retentionGrant(QSet<QString> actions) {
    auto result=grant(QStringLiteral("project-1"),std::move(actions));result.scopeType=identity::ScopeType::Project;return result;
}
transport::HttpRequest retentionRequest(const State &state) {
    transport::HttpRequest result;result.method="POST";result.path="/api/v1/history/retention";
    result.headers.insert("cookie",QString::fromLatin1(app::AuthenticationHttpApi::sessionCookieName())+u'='+state.issued.rawToken);
    result.headers.insert("origin","https://scada.example");result.headers.insert("content-type","application/json");
    result.headers.insert("x-csrf-token",QString::fromLatin1(app::session_http::csrfToken(state.issued.rawToken.toLatin1())));
    result.body=QJsonDocument(QJsonObject{{"schemaVersion",1},{"projectId","project-1"},{"pointId","point-1"},{"kind","history"},{"action","execute"},{"operationId","operation-1"}}).toJson(QJsonDocument::Compact);return result;
}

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
    void calculatedHistoryKeepsSourceAndRequiresOneDependencyGrant();
    void retentionRequiresSameProjectGrantAndSeparateExecute();
    void retentionRejectsForgedOriginCsrfAndOperationScope();
    void retentionRechecksExecuteBeforeCommit();
    void retentionTaskCancelRequiresOneCurrentProjectManagementGrant();
    void retentionTaskDriverWaitsAfterCompletionAndOriginalCommandReplay();
    void retentionTaskDriverCapacityFailureLeavesOriginalTaskQueryable();
    void retentionTaskOldUnknownCompletionCannotEraseResumedDriver();
    void retentionTaskOldUnknownCompletionCannotEraseResumedDriver_data();
    void snapshotExportUsesOneSnapshotAndExactGrant();
    void snapshotExportRejectsSplitGrantsAndMissingAudit();
    void snapshotExportRevocationNeverReturnsPartialAttachment();
    void snapshotExportRejectsOverBudgetAndInvalidWindow();
    void aggregateReadsOneSnapshotAndPreservesTypedSamples();
    void aggregateAllowsTenYearWindowsWithinExistingBudgets();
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
    void eventHistoryShowsIngressAndRejectsExpiredCursor();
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

void HistoryQueryHttpTest::calculatedHistoryKeepsSourceAndRequiresOneDependencyGrant()
{
    Fixture fixture;snapshots(fixture);fixture.state->calculatedRows=true;
    // Separate point grants do not authorize disclosure of a derived result.
    QCOMPARE(read(fixture).status,403);
    auto binding=grant("project-1",{"history.read","history.export"});binding.scopeType=identity::ScopeType::Project;
    fixture.state->authorization.bindings={binding};
    auto answer=read(fixture);QCOMPARE(answer.status,200);auto body=json(answer);const auto sample=body["samples"].toArray()[0].toObject();
    QCOMPARE(sample["sourceKind"].toString(),QStringLiteral("calculated"));QVERIFY(!sample.contains("nodeId"));QVERIFY(!sample.contains("point"));
    QCOMPARE(sample["value"].toObject()["value"].toString(),QStringLiteral("9223372036854775807"));
    const auto cursor=body["nextAfter"].toObject();QCOMPARE(cursor["executionId"].toString(),QStringLiteral("execution-1"));QVERIFY(!cursor.contains("nodeId"));
    auto next=request(*fixture.state);next.query+="&afterSeconds=11&afterNanos=140000000&afterSourceKind=calculated&afterExecutionId=execution-1&afterSequence=1";
    answer=await(fixture.api.query(next));QCOMPARE(answer.status,200);QCOMPARE(json(answer)["samples"].toArray()[0].toObject()["sequence"].toString(),QStringLiteral("2"));
    auto exported=request(*fixture.state);exported.query.replace("limit=1","limit=500");answer=await(fixture.api.exportPoints(exported));QCOMPARE(answer.status,200);QCOMPARE(json(answer)["timeBasis"].toString(),QStringLiteral("receivedOrCalculated"));
    auto aggregate=exported;aggregate.query+="&bucketSeconds=1&gapSeconds=10";answer=await(fixture.api.aggregate(aggregate));QCOMPARE(answer.status,200);QVERIFY(!answer.body.contains("bindingId"));
}

void HistoryQueryHttpTest::retentionRequiresSameProjectGrantAndSeparateExecute()
{
    const QSet<QString> management{"history.read","history.retention.manage"};
    for(int variant=0;variant<4;++variant) {
        Fixture fixture;retentionBackend(fixture);QVERIFY(fixture.auth.start());
        auto complete=management;complete.insert("history.retention.execute");
        if(variant==0)fixture.state->authorization.bindings={retentionGrant(management)};
        if(variant==1)fixture.state->authorization.bindings={retentionGrant(management),retentionGrant({"history.retention.execute"})};
        if(variant==2)fixture.state->authorization.bindings={grant("point-1",complete)};
        if(variant==3)fixture.state->authorization.bindings={retentionGrant(complete)};
        const auto answer=await(fixture.api.retention(retentionRequest(*fixture.state)));
        QCOMPARE(answer.status,variant==3?200:403);
        QCOMPARE(fixture.state->retentionFactories.load(),variant==3?1:0);
        QCOMPARE(fixture.state->retentionCommits.load(),variant==3?1:0);
    }
}
void HistoryQueryHttpTest::aggregateAllowsTenYearWindowsWithinExistingBudgets()
{
    Fixture fixture;snapshots(fixture);fixture.state->sampleCount=2;
    auto input=request(*fixture.state);input.query.replace("limit=1","limit=500");input.query.replace("throughSeconds=12","throughSeconds=315360010");input.query+="&bucketSeconds=2678400&gapSeconds=315360000";
    auto answer=await(fixture.api.aggregate(input));QCOMPARE(answer.status,200);QCOMPARE(json(answer)["buckets"].toArray().size(),118);QCOMPARE(json(answer)["scannedCount"].toString(),QStringLiteral("2"));
    input.query.replace("throughNanos=0","throughNanos=1");QCOMPARE(await(fixture.api.aggregate(input)).status,400);
    input.query.replace("throughNanos=1","throughNanos=0");input.query.replace("bucketSeconds=2678400","bucketSeconds=86400");answer=await(fixture.api.aggregate(input));QCOMPARE(answer.status,422);QVERIFY(!json(answer).contains("buckets"));
    // Retention inspection contains project stream watermarks and requires a project binding.
    retentionBackend(fixture);auto inspect=retentionRequest(*fixture.state);inspect.method="GET";inspect.body.clear();inspect.query="projectId=project-1&pointId=point-1&kind=history";
    fixture.state->authorization.bindings={grant("point-1",{"history.read","history.retention.manage"})};QCOMPARE(await(fixture.api.retention(inspect)).status,403);QCOMPARE(fixture.state->retentionFactories.load(),0);
    fixture.state->authorization.bindings={retentionGrant({"history.read","history.retention.manage"})};QCOMPARE(await(fixture.api.retention(inspect)).status,200);QCOMPARE(fixture.state->retentionFactories.load(),1);
}
void HistoryQueryHttpTest::retentionRejectsForgedOriginCsrfAndOperationScope()
{
    Fixture fixture;retentionBackend(fixture);QVERIFY(fixture.auth.start());
    fixture.state->authorization.bindings={retentionGrant({"history.read","history.retention.manage","history.retention.execute"})};
    auto input=retentionRequest(*fixture.state);input.headers["origin"]="https://other.example";
    QCOMPARE(await(fixture.api.retention(input)).status,403);
    input=retentionRequest(*fixture.state);input.headers["x-csrf-token"]="forged";
    QCOMPARE(await(fixture.api.retention(input)).status,403);
    input=retentionRequest(*fixture.state);auto body=QJsonDocument::fromJson(input.body).object();body["approved"]=true;input.body=QJsonDocument(body).toJson();
    QCOMPARE(await(fixture.api.retention(input)).status,400);
    QCOMPARE(fixture.state->retentionFactories.load(),0);
    fixture.state->retentionWrongPoint=true;
    QCOMPARE(await(fixture.api.retention(retentionRequest(*fixture.state))).status,403);
    QCOMPARE(fixture.state->retentionExecutes.load(),0);
}
void HistoryQueryHttpTest::retentionRechecksExecuteBeforeCommit()
{
    Fixture fixture;retentionBackend(fixture);QVERIFY(fixture.auth.start());
    fixture.state->authorization.bindings={retentionGrant({"history.read","history.retention.manage","history.retention.execute"})};
    fixture.state->retentionRevokeBeforeCommit=true;
    QCOMPARE(await(fixture.api.retention(retentionRequest(*fixture.state))).status,403);
    QCOMPARE(fixture.state->retentionExecutes.load(),1);QCOMPARE(fixture.state->retentionCommits.load(),0);
}

void HistoryQueryHttpTest::retentionTaskCancelRequiresOneCurrentProjectManagementGrant()
{
    const QSet<QString> management{"history.read","history.retention.manage"};
    for(int variant=0;variant<6;++variant){
        Fixture fixture;retentionTaskBackend(fixture);QVERIFY(fixture.auth.start());
        auto binding=retentionGrant(management);
        if(variant==0)fixture.state->authorization.bindings={grant("point-1",management)};
        if(variant==1){binding.projectId="project-2";binding.scopeId="project-2";fixture.state->authorization.bindings={binding};}
        if(variant==2)fixture.state->authorization.bindings={retentionGrant({"history.read"}),retentionGrant({"history.retention.manage"})};
        if(variant>=3)fixture.state->authorization.bindings={binding};
        if(variant==4)fixture.state->retentionTaskOwner=fixture.state->user.userId; // execute was withdrawn; manage still stops the task.
        auto input=retentionRequest(*fixture.state);input.path="/api/v1/history/retention/tasks";
        auto body=QJsonObject{{"schemaVersion",1},{"action",variant==5?"resume":"cancel"},{"projectId","project-1"},{"taskId","task-1"},{"operationId","cancel-1"},{"expectedRowVersion","7"}};
        input.body=QJsonDocument(body).toJson(QJsonDocument::Compact);
        const auto answer=await(fixture.api.retentionTasks(input));const bool allowed=variant==3||variant==4;
        QCOMPARE(answer.status,allowed?200:403);QCOMPARE(fixture.state->retentionTaskFactories.load(),allowed?1:0);
        QCOMPARE(fixture.state->retentionTaskCancels.load(),allowed?1:0);
        if(allowed){QCOMPARE(fixture.state->retentionCancelActor,QString("user-1"));QCOMPARE(json(answer)["record"].toObject()["payload"].toObject()["actorId"].toString(),fixture.state->retentionTaskOwner);}
    }
}

void HistoryQueryHttpTest::retentionTaskDriverWaitsAfterCompletionAndOriginalCommandReplay()
{
    Fixture fixture;retentionTaskBackend(fixture);QVERIFY(fixture.auth.start());
    fixture.state->authorization.bindings={retentionGrant({"history.read","history.retention.manage","history.retention.execute"})};
    fixture.state->retentionDrive=true;fixture.state->holdRetentionCommit=true;
    auto input=retentionRequest(*fixture.state);input.path="/api/v1/history/retention/tasks";
    input.body=QJsonDocument(QJsonObject{{"schemaVersion",1},{"action","start"},{"projectId","project-1"},
        {"taskId","paced-task"},{"operationId","original-paced-start"},{"expectedRowVersion","1"}}).toJson(QJsonDocument::Compact);
    QCOMPARE(await(fixture.api.retentionTasks(input)).status,200);
    QTRY_VERIFY_WITH_TIMEOUT(fixture.state->retentionCommitEntered.available()>0,2000);
    fixture.state->retentionCommitEntered.acquire();
    // The first chunk is still awaiting its COMMIT acknowledgement across an
    // ordinary timer tick. Re-reading the original command must not unmark it
    // busy or start another chunk in parallel.
    QTest::qWait(1100);
    QCOMPARE(await(fixture.api.retentionTasks(input)).status,200);
    QTest::qWait(50);QCOMPARE(fixture.state->retentionStepCommits.load(),1);
    fixture.state->releaseRetentionCommit.release();
    QTRY_VERIFY_WITH_TIMEOUT(([&]{QMutexLocker lock(&fixture.state->mutex);return fixture.state->retentionCommitFinished.size()==1;})(),2000);
    // A small first chunk grants no burst credit to a larger next chunk.
    // Re-reading the same start after completion cannot reset the interval.
    QCOMPARE(await(fixture.api.retentionTasks(input)).status,200);
    QTest::qWait(200);QCOMPARE(fixture.state->retentionStepCommits.load(),1);
    QTRY_VERIFY_WITH_TIMEOUT(([&]{QMutexLocker lock(&fixture.state->mutex);return fixture.state->retentionCommitFinished.size()==2;})(),3500);
    {QMutexLocker lock(&fixture.state->mutex);
        QCOMPARE(fixture.state->retentionCommitStarted.size(),2);
        QVERIFY(fixture.state->retentionCommitStarted[1]-fixture.state->retentionCommitFinished[0]
            >=history::RetentionTaskBudget::MinimumChunkIntervalMilliseconds);
    }
    QVERIFY(!fixture.state->holdTimedOut.load());
}

void HistoryQueryHttpTest::retentionTaskDriverCapacityFailureLeavesOriginalTaskQueryable()
{
    Fixture fixture;retentionTaskBackend(fixture);QVERIFY(fixture.auth.start());
    fixture.state->authorization.bindings={retentionGrant({"history.read","history.retention.manage","history.retention.execute"})};
    fixture.state->retentionRateLimited=true;
    auto input=retentionRequest(*fixture.state);input.path="/api/v1/history/retention/tasks";
    const auto mutation=[&](QString action,QString task,QString operation){auto request=input;
        request.body=QJsonDocument(QJsonObject{{"schemaVersion",1},{"action",action},{"projectId","project-1"},
            {"taskId",task},{"operationId",operation},{"expectedRowVersion","1"}}).toJson(QJsonDocument::Compact);return request;};
    QCOMPARE(await(fixture.api.retentionTasks(mutation("start","task-a","start-a"))).status,200);
    QCOMPARE(await(fixture.api.retentionTasks(mutation("start","task-b","start-b"))).status,200);
    const auto refused=await(fixture.api.retentionTasks(mutation("start","task-c","start-c")));
    QCOMPARE(refused.status,503);QCOMPARE(json(refused)["code"],QJsonValue("RETENTION_DRIVER_CAPACITY"));
    auto query=input;query.method="GET";query.body.clear();query.query="projectId=project-1&taskId=task-c";
    QCOMPARE(await(fixture.api.retentionTasks(query)).status,200);
    query.query="projectId=project-1&operationId=start-c";QCOMPARE(await(fixture.api.retentionTasks(query)).status,200);
    // Querying either original identity reserves no extra driver and never
    // resets another task's interval. After a release, only explicit resume
    // admits the original third task.
    QCOMPARE(await(fixture.api.retentionTasks(mutation("start","task-c","start-c"))).status,200);
    QCOMPARE(await(fixture.api.retentionTasks(mutation("start","task-d","start-d"))).status,503);
    QCOMPARE(await(fixture.api.retentionTasks(mutation("cancel","task-a","cancel-a"))).status,200);
    QTest::qWait(10);
    QCOMPARE(await(fixture.api.retentionTasks(mutation("resume","task-c","resume-c"))).status,200);
    QCOMPARE(fixture.state->retentionStepCommits.load(),0);
}

void HistoryQueryHttpTest::retentionTaskOldUnknownCompletionCannotEraseResumedDriver_data()
{
    QTest::addColumn<int>("mode");
    QTest::newRow("internal-unknown-watcher")<<0;
    QTest::newRow("external-resume-unknown")<<1;
    QTest::newRow("external-cancel-unknown")<<2;
    QTest::newRow("external-start-unknown-no-original-slot")<<3;
    QTest::newRow("old-session-forbidden-new-session-resume")<<4;
}
void HistoryQueryHttpTest::retentionTaskOldUnknownCompletionCannotEraseResumedDriver()
{
    QFETCH(int,mode);
    Fixture fixture;retentionTaskBackend(fixture);QVERIFY(fixture.auth.start());
    fixture.state->authorization.bindings={retentionGrant({"history.read","history.retention.manage","history.retention.execute"})};
    fixture.state->retentionDrive=true;
    fixture.state->retentionUnknownFirst=mode==0;fixture.state->retentionDeniedFirst=mode==4;
    fixture.state->retentionRateLimited=mode==1||mode==2;
    app::ScopeReadAccess access;
    access.guardFactory=[state=fixture.state](const identity::CurrentSessionResult &,const QVector<identity::ScopeGraphStamp> &)->transport::OutboundGuard{
        bool original=false;{QMutexLocker lock(&state->mutex);original=QThread::currentThread()==state->retentionUnknownThread;}
        if(original&&state->holdUnknownOutput.exchange(false)){
            state->unknownOutputEntered.release();
            if(!state->releaseUnknownOutput.tryAcquire(1,5000))state->holdTimedOut=true;
        }
        return [](const std::function<void()> &enqueue){enqueue();return true;};
    };
    fixture.api.setScopeReadAccess(access);
    auto input=retentionRequest(*fixture.state);input.path="/api/v1/history/retention/tasks";
    const auto mutation=[&](QString action,QString operation){auto request=input;
        request.body=QJsonDocument(QJsonObject{{"schemaVersion",1},{"action",action},{"projectId","project-1"},
            {"taskId","same-task"},{"operationId",operation},{"expectedRowVersion","1"}}).toJson(QJsonDocument::Compact);return request;};
    QFuture<transport::HttpResponse> old;
    QString originalCommand="old-start";
    if(mode!=3)QCOMPARE(await(fixture.api.retentionTasks(mutation("start",originalCommand))).status,200);
    if(mode>=1&&mode<=3){
        const auto action=mode==1?QString("resume"):mode==2?QString("cancel"):QString("start");
        originalCommand="unknown-"+action;
        fixture.state->retentionUnknownAction=action;fixture.state->retentionUnknownTransition=true;
        old=fixture.api.retentionTasks(mutation(action,originalCommand));
        // Leave owner-thread queued cleanup unprocessed while the old request
        // waits at its final proof. New admissions must survive even when the
        // original request had no slot at all.
        QVERIFY(fixture.state->unknownOutputEntered.tryAcquire(1,2000));
    }else{QTRY_VERIFY_WITH_TIMEOUT(fixture.state->unknownOutputEntered.available()>0,2000);fixture.state->unknownOutputEntered.acquire();}
    const auto settle=[](QFuture<transport::HttpResponse> future){future.waitForFinished();return future.result();};
    if(mode==4){
        QMutexLocker lock(&fixture.state->mutex);
        fixture.state->issued=*identity::SessionTokenService{}.issue(fixture.state->user,QDateTime::currentDateTimeUtc());
        input=retentionRequest(*fixture.state);input.path="/api/v1/history/retention/tasks";
    }
    auto query=input;query.method="GET";query.body.clear();query.query="projectId=project-1&taskId=same-task";
    QCOMPARE(settle(fixture.api.retentionTasks(query)).status,200);
    query.query="projectId=project-1&operationId="+originalCommand;
    const auto original=settle(fixture.api.retentionTasks(query));QVERIFY(original.status==200||original.status==404);
    fixture.state->retentionRateLimited=true;
    QCOMPARE(settle(fixture.api.retentionTasks(mutation("resume","new-resume"))).status,200);
    fixture.state->releaseUnknownOutput.release();QTest::qWait(50);
    fixture.state->retentionRateLimited=false;
    const int expected=mode==0||mode==4?2:1;
    QTRY_VERIFY_WITH_TIMEOUT(fixture.state->retentionStepCommits.load()>=expected,3500);
    if(old.isValid()){QTRY_VERIFY_WITH_TIMEOUT(old.isFinished(),2000);QCOMPARE(old.result().status,503);}
    QVERIFY(!fixture.state->holdTimedOut.load());
}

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

void HistoryQueryHttpTest::eventHistoryShowsIngressAndRejectsExpiredCursor()
{
    Fixture fixture;
    QVERIFY(fixture.auth.start());
    fixture.api.setEventReader([](const app::HistoryQuery &query) {
        auto event=eventSample(query,19);
        event.centerIngestedAt=realtime::UtcInstant{14,125000};
        return persistence::DbResult<QVector<history::EventHistorySample>>::success({event});
    });
    const auto fresh=read(fixture,Endpoint::Events);
    QCOMPARE(fresh.status,200);
    QCOMPARE(json(fresh)["samples"].toArray().first().toObject()["centerIngestedAt"].toObject()["seconds"],QJsonValue("14"));
    QCOMPARE(json(fresh)["samples"].toArray().first().toObject()["centerIngestedAt"].toObject()["nanos"],QJsonValue(125000));

    class Retained final : public history::IHistoryRetentionRepository {
    public:
        using Result=persistence::DbResult<QJsonObject>;
        Result inspect(const history::HistoryRetentionKey &) override {
            return Result::success({{"retainedFrom",QJsonObject{{"seconds","12"},{"nanos",0}}}});
        }
        Result configure(const history::HistoryRetentionKey &,quint64,bool,quint32,const history::HistoryRetentionAuthorizer &) override { return Result::success({}); }
        Result prepare(const history::HistoryRetentionKey &,QString,quint64,const history::HistoryRetentionAuthorizer &) override { return Result::success({}); }
        Result operation(QStringView,QStringView) override { return Result::success({}); }
        Result execute(QStringView,QStringView,const history::HistoryRetentionAuthorizer &) override { return Result::success({}); }
    };
    fixture.api.setRetentionBackend([] {
        return persistence::DbResult<std::unique_ptr<history::IHistoryRetentionRepository>>::success(std::make_unique<Retained>());
    },{QStringLiteral("https://scada.example")});
    auto input=request(*fixture.state,Endpoint::Events);
    input.query+=QStringLiteral("&afterSeconds=11&afterNanos=140000000&afterNodeId=node-1&afterStreamId=events-1&afterSequence=18");
    const auto expired=await(fixture.api.queryEvents(input));
    QCOMPARE(expired.status,409);
    QVERIFY(noSamples(expired));
    QVERIFY(expired.body.contains("HISTORY_EVENT_CURSOR_EXPIRED"));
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

void HistoryQueryHttpTest::snapshotExportUsesOneSnapshotAndExactGrant()
{
    for(bool events:{false,true}) {
        Fixture fixture; snapshots(fixture); fixture.state->sampleCount=503;
        fixture.state->authorization.bindings={grant("point-1",events?QSet<QString>{"event.read","event.export"}:QSet<QString>{"history.read","history.export"})};
        auto input=request(*fixture.state,events?Endpoint::Events:Endpoint::Points);input.query.replace("limit=1","limit=500");
        auto result=await(events?fixture.api.exportEvents(input):fixture.api.exportPoints(input));
        QCOMPARE(result.status,200);auto body=json(result);
        QCOMPARE(body["complete"].toBool(),true);QCOMPARE(body["pageCount"].toInt(),2);
        QCOMPARE(body["sampleCount"].toInt(),503);QCOMPARE(fixture.state->snapshotFactories.load(),1);
        QCOMPARE(fixture.state->reads.load(),2);QCOMPARE(fixture.state->exportAudits.load(),1);
        QVERIFY(result.body.contains(events?"intermediate":"9007199254740993"));
        QVERIFY(std::any_of(result.headers.cbegin(),result.headers.cend(),[](const auto &header){return header.first=="Content-Disposition";}));
    }
}
void HistoryQueryHttpTest::snapshotExportRejectsSplitGrantsAndMissingAudit()
{
    Fixture fixture; snapshots(fixture);
    fixture.state->authorization.bindings={grant("point-1",{"history.read"}),grant("point-1",{"history.export"})};
    auto input=request(*fixture.state);input.query.replace("limit=1","limit=500");
    auto result=await(fixture.api.exportPoints(input));QCOMPARE(result.status,403);QVERIFY(noSamples(result));
    QCOMPARE(fixture.state->snapshotFactories.load(),0);
    fixture.state->authorization.bindings={grant("point-1",{"history.read","history.export"})};
    fixture.api.setExportAuditor({});result=await(fixture.api.exportPoints(input));
    QCOMPARE(result.status,503);QVERIFY(noSamples(result));
}
void HistoryQueryHttpTest::snapshotExportRevocationNeverReturnsPartialAttachment()
{
    Fixture fixture;snapshots(fixture);fixture.state->sampleCount=503;
    fixture.state->authorization.bindings={grant("point-1",{"history.read","history.export"})};
    fixture.state->changeDuringRead=Change::Revoke;
    auto input=request(*fixture.state);input.query.replace("limit=1","limit=500");
    const auto result=await(fixture.api.exportPoints(input));QCOMPARE(result.status,403);QVERIFY(noSamples(result));
    QCOMPARE(fixture.state->reads.load(),1);QCOMPARE(fixture.state->exportAudits.load(),0);
    QVERIFY(std::none_of(result.headers.cbegin(),result.headers.cend(),[](const auto &h){return h.first=="Content-Disposition";}));
}
void HistoryQueryHttpTest::snapshotExportRejectsOverBudgetAndInvalidWindow()
{
    Fixture fixture;snapshots(fixture);fixture.state->sampleCount=32001;
    fixture.state->authorization.bindings={grant("point-1",{"history.read","history.export"})};
    auto input=request(*fixture.state);input.query.replace("limit=1","limit=500");
    auto result=await(fixture.api.exportPoints(input),20000);QCOMPARE(result.status,413);QVERIFY(noSamples(result));
    QCOMPARE(fixture.state->exportAudits.load(),0);
    input.query.replace("throughSeconds=12","throughSeconds=2678411");
    result=await(fixture.api.exportPoints(input));QCOMPARE(result.status,400);
}
void HistoryQueryHttpTest::aggregateReadsOneSnapshotAndPreservesTypedSamples()
{
    Fixture fixture;snapshots(fixture);fixture.state->sampleCount=503;
    auto input=request(*fixture.state);input.query.replace("limit=1","limit=500");input.query+="&bucketSeconds=1&gapSeconds=10";
    auto result=await(fixture.api.aggregate(input));QCOMPARE(result.status,200);auto body=json(result);
    QCOMPARE(body["scannedCount"].toString(),QStringLiteral("503"));QCOMPARE(fixture.state->snapshotFactories.load(),1);
    QCOMPARE(body["buckets"].toArray().size(),2);QVERIFY(result.body.contains("9007199254740993"));
    QCOMPARE(body["buckets"].toArray()[0].toObject()["missing"].toBool(),true);
}

QTEST_GUILESS_MAIN(HistoryQueryHttpTest)
#include "test_history_query_http_api.moc"
