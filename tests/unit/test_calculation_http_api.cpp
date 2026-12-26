#include "powercommscada/app/CalculationHttpApi.h"
#include "ScopeReadTestSupport.h"
#include "powercommscada/app/CalculatedPointWebSocketApi.h"
#include "powercommscada/identity/Session.h"
#include "powercommscada/transport/BeastHttpTransport.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMutexLocker>
#include <QSemaphore>
#include <QDeadlineTimer>
#include <QTest>
#include <QThread>
#include <QUrl>
#include <QNetworkRequest>
#include <QSignalSpy>
#include <QWebSocket>

#include <atomic>
#include <algorithm>
#include <memory>
#include <vector>

using namespace powercommscada;
namespace {
template<typename T> persistence::DbResult<T> okay(T value)
{ return persistence::DbResult<T>::success(std::move(value)); }
template<typename T> persistence::DbResult<T> error(persistence::DbErrorCode code)
{ return persistence::DbResult<T>::failure({code, QStringLiteral("private SQL /secret/internal"), {}, false}); }

struct State
{
    QMutex mutex;
    identity::UserAccount user;
    identity::AuthorizationSnapshot authorization;
    identity::IssuedSession session;
    std::atomic<bool> revoked{false};
    bool revokeBeforeCommit = false;
    bool revokeAfterCommit = false;
    bool revokeOnRead = false;
    bool changeRevisionOnRead = false;
    bool unknownCommit = false;
    bool failBeforeCommit = false;
    project::Project project;
    project::ProjectRevision draft;
    project::ProjectRevision published;
    QHash<QString, project::CalculationConfigurationRecord> configurations;
    QHash<QString, project::CalculationOperationRecord> operations;
    std::atomic<int> factories{0};
    std::atomic<int> saves{0};
    std::atomic<int> authentications{0};
    std::atomic<int> commitAuthorizationChecks{0};
    std::atomic<bool> wrongThread{false};
    QThread *mainThread = QThread::currentThread();
    QSemaphore *gate = nullptr;
    QVector<project::LogicalPoint> sourcePoints;
    QVector<project::Channel> sourceChannels;
};

identity::RoleBinding binding(const QStringList &permissions,
                             identity::ScopeType scope = identity::ScopeType::Project,
                             const QString &scopeId = QStringLiteral("project-1"))
{
    identity::RoleBinding result;
    result.subjectId = "user-1";
    result.roleId = "role-1";
    result.projectId = "project-1";
    result.scopeType = scope;
    result.scopeId = scopeId;
    for (const auto &permission : permissions) result.permissions.insert(permission);
    return result;
}

QStringList allPermissions()
{ return {"workspace.engineering.enter", "rule.edit", "project.edit", "point.edit", "point.read"}; }

project::CalculationConfiguration configuration(QString = {})
{
    rules::CalculationDefinition definition;definition.pointId="result";definition.unit="C";definition.maxSkewMillis=100;
    definition.inputs={{"input","node",rules::CalculationValueType::Float64,"C",1000}};
    definition.expression={{"op","ref"},{"pointId","input"}};
    return {"project-1","revision-draft",{definition}};
}

class IdentityBackend final : public identity::IIdentityBackend
{
public:
    explicit IdentityBackend(std::shared_ptr<State> state) : m_state(std::move(state)) {}
    identity::AuthenticationResult authenticate(identity::AuthenticationRequest) override { return {}; }
    identity::LogoutResult logout(identity::LogoutRequest) override { return {}; }
    identity::CurrentSessionResult currentSession(identity::CurrentSessionRequest request) override
    {
        ++m_state->authentications;
        QMutexLocker lock(&m_state->mutex);
        if (m_state->revoked || request.rawToken != m_state->session.rawToken)
            return {identity::CurrentSessionOutcome::InvalidSession,
                identity::CurrentSessionDiagnostic::SessionNotFound, std::nullopt};
        identity::CurrentSessionSuccess success;
        success.user = m_state->user;
        success.session = m_state->session.record;
        success.authorization = m_state->authorization;
        return {identity::CurrentSessionOutcome::Success, identity::CurrentSessionDiagnostic::None,
            std::move(success), request.nowUtc};
    }
private:
    std::shared_ptr<State> m_state;
};

class CalculationBackend final : public app::ICalculationHttpBackend
{
public:
    persistence::DbResult<project::DraftRuntimeModelSource> sources(QStringView revision) override
    {
        QMutexLocker lock(&m_state->mutex);
        if(revision!=m_state->draft.revisionId)return error<project::DraftRuntimeModelSource>(persistence::DbErrorCode::NotFound);
        project::DraftRuntimeModelSource result;result.revision=m_state->draft;
        result.channels=m_state->sourceChannels;result.points=m_state->sourcePoints;
        if(m_state->revokeOnRead)m_state->authorization.bindings.clear();
        return okay(result);
    }
    explicit CalculationBackend(std::shared_ptr<State> state)
        : m_state(std::move(state)), m_thread(QThread::currentThread())
    {
        ++m_state->factories;
        if (m_thread == m_state->mainThread) m_state->wrongThread = true;
        if (m_state->gate) m_state->gate->acquire();
    }
    ~CalculationBackend() override
    { if (m_thread != QThread::currentThread()) m_state->wrongThread = true; }
    persistence::DbResult<std::optional<project::Project>> project(QStringView id) override
    {
        QMutexLocker lock(&m_state->mutex);
        return okay(id == m_state->project.projectId ? std::optional{m_state->project} : std::nullopt);
    }
    persistence::DbResult<std::optional<project::ProjectRevision>> revision(QStringView id) override
    {
        QMutexLocker lock(&m_state->mutex);
        if (id == m_state->draft.revisionId) return okay(std::optional{m_state->draft});
        if (id == m_state->published.revisionId) return okay(std::optional{m_state->published});
        return okay(std::optional<project::ProjectRevision>{});
    }
    persistence::DbResult<std::optional<project::CalculationConfigurationRecord>> find(QStringView project, QStringView revision) override
    {
        QMutexLocker lock(&m_state->mutex);
        std::optional<project::CalculationConfigurationRecord> found;
        if (project == QStringLiteral("project-1") && m_state->configurations.contains(revision.toString()))
            found = m_state->configurations.value(revision.toString());
        if (m_state->revokeOnRead) m_state->authorization.bindings.clear();
        if (m_state->changeRevisionOnRead) ++m_state->draft.rowVersion;
        return okay(found);
    }
    persistence::DbResult<project::CalculationSaveResult> save(
        const project::CalculationConfigurationRecord &candidate, quint64 expectedConfiguration,
        quint64 expectedRevision, QStringView operation, QStringView actor,
        std::function<bool()> authorize) override
    {
        if (m_state->revokeBeforeCommit) {
            QMutexLocker lock(&m_state->mutex);
            m_state->authorization.bindings.clear();
        }
        ++m_state->commitAuthorizationChecks;
        if (!authorize || !authorize()) return error<project::CalculationSaveResult>(persistence::DbErrorCode::PermissionDenied);
        QMutexLocker lock(&m_state->mutex);
        const auto fingerprint = QCryptographicHash::hash(QJsonDocument(QJsonObject{
            {"project", candidate.projectId}, {"revision", candidate.revisionId}, {"actor", actor.toString()},
            {"configurationVersion", QString::number(expectedConfiguration)}, {"revisionVersion", QString::number(expectedRevision)},
            {"content", QString::fromLatin1(candidate.sha256.toHex())}}).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256);
        const auto receipt = [](const project::CalculationOperationRecord &record, bool replayed) {
            return project::CalculationSaveResult{record.projectId, record.revisionId, record.operationId,
                record.configurationRowVersion, record.revisionRowVersion, record.contentSha256, replayed};
        };
        if (m_state->operations.contains(operation.toString())) {
            const auto stored = m_state->operations.value(operation.toString());
            if (stored.actorUserId != actor || stored.requestSha256 != fingerprint)
                return error<project::CalculationSaveResult>(persistence::DbErrorCode::Conflict);
            return okay(receipt(stored, true));
        }
        if (m_state->failBeforeCommit) return error<project::CalculationSaveResult>(persistence::DbErrorCode::Unavailable);
        if (candidate.projectId != m_state->project.projectId || candidate.revisionId != m_state->draft.revisionId
            || expectedRevision != m_state->draft.rowVersion
            || expectedConfiguration != m_state->configurations.value(candidate.revisionId).rowVersion)
            return error<project::CalculationSaveResult>(persistence::DbErrorCode::Conflict);
        ++m_state->saves;
        auto saved = candidate;
        saved.rowVersion = expectedConfiguration + 1;
        m_state->configurations.insert(saved.revisionId, saved);
        ++m_state->draft.rowVersion;
        project::CalculationOperationRecord record{saved.projectId, saved.revisionId, operation.toString(), actor.toString(),
            fingerprint, saved.sha256, saved.rowVersion, m_state->draft.rowVersion, QDateTime::currentDateTimeUtc()};
        m_state->operations.insert(record.operationId, record);
        if (m_state->revokeAfterCommit) m_state->authorization.bindings.clear();
        if (m_state->unknownCommit) return error<project::CalculationSaveResult>(persistence::DbErrorCode::CommitResultUnknown);
        return okay(receipt(record, false));
    }
    persistence::DbResult<std::optional<project::CalculationOperationRecord>> operation(QStringView project, QStringView operation) override
    {
        QMutexLocker lock(&m_state->mutex);
        if (project == QStringLiteral("project-1") && m_state->operations.contains(operation.toString()))
            return okay(std::optional{m_state->operations.value(operation.toString())});
        return okay(std::optional<project::CalculationOperationRecord>{});
    }
private:
    std::shared_ptr<State> m_state;
    QThread *m_thread;
};

std::shared_ptr<State> initialState()
{
    auto state = std::make_shared<State>();
    const auto now = QDateTime::currentDateTimeUtc();
    state->user.userId = "user-1";
    state->user.username = "operator";
    state->user.normalizedUsername = "operator";
    state->user.displayName = "Operator";
    state->user.authzVersion = 2;
    state->user.rowVersion = 1;
    state->user.createdAtUtc = now.addDays(-1);
    state->user.updatedAtUtc = now;
    state->authorization.authzVersion = 2;
    state->authorization.bindings = {binding(allPermissions())};
    state->session = *identity::SessionTokenService{}.issue(state->user, now);
    state->project.projectId = "project-1";
    state->project.name = QStringLiteral("工程");
    state->project.status = project::ProjectStatus::Active;
    state->project.activeRevisionId = "revision-live";
    state->draft.projectId = "project-1";
    state->draft.revisionId = "revision-draft";
    state->draft.basedOnRevisionId = "revision-live";
    state->draft.rowVersion = 4;
    state->published = state->draft;
    state->published.revisionId = "revision-live";
    state->published.status = project::ProjectRevisionStatus::Published;
    return state;
}

struct Harness
{
    std::shared_ptr<State> state = initialState();
    identity::BoundedAuthenticationWorker auth{[state = state](QString *) { return std::make_unique<IdentityBackend>(state); }};
    app::AuthenticationHttpPolicy policy{{QStringLiteral("https://scada.example.com")}};
    app::CalculationHttpApi api{auth, policy, [state = state] { return std::make_unique<CalculationBackend>(state); }};
    Harness() { if (!auth.start()) qFatal("authentication worker failed to start"); }
    ~Harness() { api.stop(); auth.stop(); }
    transport::HttpRequest request(bool save = false, bool published = false)
    {
        transport::HttpRequest result;
        result.method = save ? "PUT" : "GET";
        result.path = published ? "/api/v1/calculation/published" : "/api/v1/calculation/draft";
        result.headers.insert("cookie", QString::fromLatin1(app::session_http::kSessionCookieName) + u'=' + state->session.rawToken);
        result.headers.insert("origin", "https://scada.example.com");
        result.headers.insert("x-csrf-token", QString::fromLatin1(app::session_http::csrfToken(state->session.rawToken.toLatin1())));
        result.headers.insert("content-type", "application/json");
        if (!save) result.query = published ? "projectId=project-1" : "projectId=project-1&revisionId=revision-draft";
        return result;
    }
    transport::HttpRequest saveRequest(project::CalculationConfiguration model = configuration(),
        QString operation = QStringLiteral("operation-1"), QString revision = QStringLiteral("4"), QString current = QStringLiteral("0"))
    {
        auto result = request(true);
        result.body = QJsonDocument(QJsonObject{{"schemaVersion", 1}, {"projectId", "project-1"}, {"revisionId", "revision-draft"},
            {"expectedRevisionRowVersion", revision}, {"expectedConfigurationRowVersion", current}, {"operationId", operation},
            {"configuration", project::calculationConfigurationToJson(model)}}).toJson(QJsonDocument::Compact);
        return result;
    }
    transport::HttpRequest operationRequest(QString id = QStringLiteral("operation-1"))
    {
        auto result = request();
        result.path = "/api/v1/calculation/operations";
        result.query = "projectId=project-1&operationId=" + id;
        return result;
    }
    void addConfiguration(QString revision, project::CalculationConfiguration model)
    {
        project::CalculationConfigurationRecord record;
        record.projectId = model.projectId;
        record.revisionId = revision;
        record.rowVersion = 1;
        record.configurationJson = project::encodeCalculationConfiguration(model);
        record.sha256 = QCryptographicHash::hash(record.configurationJson, QCryptographicHash::Sha256);
        state->configurations.insert(revision, record);
    }
};

transport::HttpResponse wait(QFuture<transport::HttpResponse> future)
{ QDeadlineTimer deadline(5000);while(!future.isFinished()&&!deadline.hasExpired())QTest::qWait(1);if(!future.isFinished())qFatal("HTTP future timeout");return future.result(); }
QJsonObject json(const transport::HttpResponse &response)
{ return QJsonDocument::fromJson(response.body).object(); }
class Peer final:public transport::IWebSocketPeer {
public:
 QVector<QByteArray> sent;bool closed=false,aborted=false;qint64 backlog=0;
 bool sendText(const QByteArray &data)override{sent.append(data);return true;}
 void closeWithText(const QByteArray &data,qint64 limit)override{if(backlog+data.size()<=limit)sendText(data);close();}
 qint64 queuedBytes()const override{return backlog;}
 void close()override{if(!closed){closed=true;emit disconnected();}}
 void abort()override{aborted=true;close();}
};
}  // namespace

class CalculationHttpApiTest final:public QObject {
 Q_OBJECT
private slots:
 void saveUsesCasAuditAndOriginalOperation() {
  Harness h;auto first=wait(h.api.saveDraft(h.saveRequest()));QCOMPARE(first.status,200);QCOMPARE(h.state->saves.load(),1);
  QCOMPARE(wait(h.api.saveDraft(h.saveRequest())).status,200);QCOMPARE(h.state->saves.load(),1);
  QCOMPARE(wait(h.api.saveDraft(h.saveRequest(configuration(),"different"))).status,409);
  QCOMPARE(wait(h.api.operation(h.operationRequest())).status,200);QVERIFY(!h.state->wrongThread);
 }
 void originAndCsrfAndSameGrant() {
  Harness h;auto request=h.saveRequest();request.headers.remove("origin");QCOMPARE(wait(h.api.saveDraft(request)).status,403);
  request=h.saveRequest();request.headers.remove("x-csrf-token");QCOMPARE(wait(h.api.saveDraft(request)).status,403);
  h.state->authorization.bindings.clear();for(const auto &permission:allPermissions())h.state->authorization.bindings.append(binding({permission}));
  QCOMPARE(wait(h.api.saveDraft(h.saveRequest())).status,403);QCOMPARE(h.state->saves.load(),0);
 }
 void savedDefinitionMetadataDoesNotRequireOrReadRuntimeGraph(){
  Harness h;h.state->project.status=project::ProjectStatus::PendingActivation;h.state->project.activeRevisionId.clear();h.state->draft.basedOnRevisionId.clear();h.addConfiguration("revision-draft",configuration());
  int reads=0;h.api.setPreviewReader([&](const auto &){++reads;return QVector<app::CalculatedPointView>{};});
  auto response=wait(h.api.draft(h.request()));QCOMPARE(response.status,200);const auto body=json(response);QCOMPARE(body["metadataBasis"],QJsonValue("savedDraftDefinition"));
  const auto metadata=body["definitionMetadata"].toArray();QCOMPARE(metadata.size(),1);const auto definition=metadata.first().toObject();
  QCOMPARE(definition["pointId"],QJsonValue("result"));QCOMPARE(definition["dependencies"].toArray(),QJsonArray{"input"});QCOMPARE(definition["definitionSha256"].toString().size(),64);QVERIFY(!definition.contains("value"));QVERIFY(!definition.contains("executionId"));QCOMPARE(reads,0);
  h.state->authorization.bindings={binding({"project.edit","workspace.engineering.enter"}),binding({"point.read"})};QCOMPARE(wait(h.api.draft(h.request())).status,403);QCOMPARE(reads,0);
 }
 void unknownCommitOnlyOriginalReceipt() {
  Harness h;h.state->unknownCommit=true;auto result=wait(h.api.saveDraft(h.saveRequest()));QCOMPARE(result.status,503);
  QCOMPARE(h.state->saves.load(),1);result=wait(h.api.operation(h.operationRequest()));QCOMPARE(result.status,200);QCOMPARE(json(result)["operationId"].toString(),QString("operation-1"));
 }
 void revokeBeforeCommitRollsBack() {
  Harness h;h.state->revokeBeforeCommit=true;QCOMPARE(wait(h.api.saveDraft(h.saveRequest())).status,403);QCOMPARE(h.state->saves.load(),0);
 }
 void resultNeedsOneBindingForAllTransitiveDependencies() {
  Harness h;app::CalculatedPointView view;view.projectId="project-1";view.revisionId="revision-live";view.result.pointId="result";view.result.dependencies={"input","result"};
  view.result.definitionSha256=QString(64,'a');view.result.value=1.0;view.result.quality.validity=realtime::Validity::Good;view.result.quality.freshness=realtime::Freshness::Fresh;
  view.executionId="execution";view.sequence=1;int reads=0;
  h.api.setRuntimeReader([&](QStringView,QStringView){++reads;return std::optional{view};},{});
  auto request=h.request();request.path="/api/v1/calculations/point";request.query="projectId=project-1&pointId=result";
  auto output=binding({"workspace.ops.enter","point.read"},identity::ScopeType::Point,"result");
  auto input=binding({"workspace.ops.enter","point.read"},identity::ScopeType::Point,"input");
  auto workspace=binding({"workspace.ops.enter"});h.state->authorization.bindings={output,input,workspace};
  QCOMPARE(wait(h.api.latest(request)).status,403);QCOMPARE(reads,1);
  h.state->authorization.bindings={binding({"workspace.ops.enter","point.read"})};auto result=wait(h.api.latest(request));QCOMPARE(result.status,200);
  QVERIFY(!json(result).contains("nodeId"));QCOMPARE(json(result)["sourceKind"].toString(),QString("calculated"));
  h.state->authorization.bindings={input,workspace};QCOMPARE(wait(h.api.latest(request)).status,403);QCOMPARE(reads,2);
 }
 void pointSetChecksOneSessionAndAllOutputsAndDependencies() {
  Harness h;QStringList points;for(int i=0;i<100;++i)points.append(QString("p%1").arg(i));
  app::CalculatedPointView view;view.projectId="project-1";view.revisionId="revision-live";view.result.dependencies={"input"};
  view.result.definitionSha256=QString(64,'a');view.result.value=1.0;view.result.quality.validity=realtime::Validity::Good;view.result.quality.freshness=realtime::Freshness::Fresh;view.executionId="execution";view.sequence=1;
  int reads=0;h.api.setRuntimeReader([&](QStringView,QStringView point)->std::optional<app::CalculatedPointView>{++reads;if(point==u"p99")return {};auto copy=view;copy.result.pointId=point.toString();return copy;},{});
  const auto before=h.state->authentications.load();auto result=wait(h.api.latestSet(h.request(),"project-1",points));QCOMPARE(result.status,200);QCOMPARE(h.state->authentications.load()-before,1);QCOMPARE(reads,100);
  const auto values=json(result)["points"].toArray();QCOMPARE(values.size(),100);QVERIFY(values.last().toObject()["point"].isNull());QVERIFY(!values.first().toObject()["point"].toObject().contains("evidence"));
  auto tooMany=points;tooMany.append("p100");QCOMPARE(wait(h.api.latestSet(h.request(),"project-1",tooMany)).status,400);QCOMPARE(wait(h.api.latestSet(h.request(),"project-1",{"p0","p0"})).status,400);
  h.state->authorization.bindings={binding({"workspace.ops.enter","point.read"},identity::ScopeType::Point,"p0"),binding({"workspace.ops.enter"})};
  const auto prior=reads;QCOMPARE(wait(h.api.latestSet(h.request(),"project-1",{"p0","p1"})).status,403);QCOMPARE(reads,prior);
  QCOMPARE(wait(h.api.latestSet(h.request(),"project-1",{"p0"})).status,403);
 }
 void pointSetOutboundGuardFencesRevocation() {
  Harness h;h.state->authorization.bindings={binding({"workspace.ops.enter","point.read"})};
  auto resolver=std::make_shared<scope_read_test::Resolver>();
  app::CalculatedPointView view;view.projectId="project-1";view.revisionId="revision-live";view.result.pointId="point-1";view.result.dependencies={"point-2"};view.result.definitionSha256=QString(64,'a');view.result.value=1.0;view.result.quality.validity=realtime::Validity::Good;view.result.quality.freshness=realtime::Freshness::Fresh;view.executionId="execution";view.sequence=1;
  h.api.setRuntimeReader([&](QStringView,QStringView){return std::optional{view};},resolver->access());
  auto response=wait(h.api.latestSet(h.request(),"project-1",{"point-1"}));QCOMPARE(response.status,200);QVERIFY(response.outboundGuard);
  resolver->revoke();bool sent=false;QVERIFY(!response.outboundGuard([&]{sent=true;}));QVERIFY(!sent);
 }
 void pointSetWebSocketSupportsSixPagesAndRejectsInvalidRanges() {
  Harness h;h.state->authorization.bindings={binding({"workspace.ops.enter","point.read"})};
  app::CalculatedPointView view;view.projectId="project-1";view.revisionId="revision-live";view.result.dependencies={"input"};view.result.definitionSha256=QString(64,'a');view.result.value=1.0;view.result.quality.validity=realtime::Validity::Good;view.result.quality.freshness=realtime::Freshness::Fresh;view.executionId="execution";view.sequence=1;
  h.api.setRuntimeReader([&](QStringView,QStringView point)->std::optional<app::CalculatedPointView>{auto copy=view;copy.result.pointId=point.toString();return copy;},{});
  app::CalculationRuntime runtime({}, {}, []{return okay(QVector<rules::CalculationConfiguration>{});});
  app::CalculatedPointWebSocketApi ws(h.api,runtime,{"https://scada.example.com"});
  QJsonArray ids;for(int i=0;i<100;++i)ids.append(QString("p%1").arg(i));
  auto request=h.request();request.query="projectId=project-1&pointIds="+QString::fromLatin1(QUrl::toPercentEncoding(QString::fromUtf8(QJsonDocument(ids).toJson(QJsonDocument::Compact))));
  QVERIFY(ws.canAcceptSet(request));auto bad=request;bad.headers["origin"]="https://evil.example.com";QVERIFY(!ws.canAcceptSet(bad));
  bad=request;bad.query="projectId=project-1&pointIds=%5B%22p0%22%2C%22p0%22%5D";QVERIFY(!ws.canAcceptSet(bad));
  QJsonArray longest;for(int i=0;i<100;++i)longest.append(QString::number(i).rightJustified(3,u'0')+QString(61,u'p'));
  bad=request;bad.query="projectId="+QString(64,u'p')+"&pointIds="+QString::fromLatin1(QUrl::toPercentEncoding(QString::fromUtf8(QJsonDocument(longest).toJson(QJsonDocument::Compact))));
  QVERIFY(bad.query.size()<8192);QVERIFY(ws.canAcceptSet(bad));
  longest.append("p100");bad.query="projectId=project-1&pointIds="+QString::fromLatin1(QUrl::toPercentEncoding(QString::fromUtf8(QJsonDocument(longest).toJson(QJsonDocument::Compact))));QVERIFY(!ws.canAcceptSet(bad));
  std::vector<std::unique_ptr<Peer>> peers;for(int i=0;i<6;++i){peers.emplace_back(std::make_unique<Peer>());ws.acceptSet(request,peers.back().get());}
  QTRY_VERIFY_WITH_TIMEOUT(std::all_of(peers.cbegin(),peers.cend(),[](const auto &peer){return !peer->sent.isEmpty();}),5000);
  for(const auto &peer:peers){const auto frame=QJsonDocument::fromJson(peer->sent.first()).object();QCOMPARE(frame["messageType"],QJsonValue("CalculatedPoints"));QCOMPARE(frame["states"].toObject()["points"].toArray().size(),100);}
  view.result.value=2.0;emit runtime.changed("project-1","p99");
  QTRY_VERIFY_WITH_TIMEOUT(std::all_of(peers.cbegin(),peers.cend(),[](const auto &peer){return peer->sent.size()>=2;}),5000);
  Peer slow;
  slow.backlog = app::CalculatedPointWebSocketApi::MaximumQueuedBytes - 128;
  QSignalSpy resync(&slow, &transport::IWebSocketPeer::resyncRequired);
  ws.acceptSet(request, &slow);
  QTRY_VERIFY(slow.closed);
  QVERIFY(!slow.aborted);
  QCOMPARE(resync.size(), 1);
  QCOMPARE(slow.sent.size(), 1);
  const auto notice = QJsonDocument::fromJson(slow.sent.front()).object();
  QCOMPARE(notice["messageType"], QJsonValue("ResyncRequired"));
  QCOMPARE(notice["reason"], QJsonValue("slowClient"));
  ws.invalidateScopes(u"project-1");for(const auto &peer:peers)QVERIFY(peer->aborted);
 }
 void realWebSocketTransportsSixLongIdPages() {
  Harness h;h.state->authorization.bindings={binding({"workspace.ops.enter","point.read"})};
  app::CalculatedPointView view;view.projectId="project-1";view.revisionId="revision-live";view.result.dependencies={"input"};view.result.definitionSha256=QString(64,'a');view.result.value=1.0;view.result.quality.validity=realtime::Validity::Good;view.result.quality.freshness=realtime::Freshness::Fresh;view.executionId="execution";view.sequence=1;
  h.api.setRuntimeReader([&](QStringView,QStringView point)->std::optional<app::CalculatedPointView>{auto copy=view;copy.result.pointId=point.toString();return copy;},{});
  app::CalculationRuntime runtime({}, {}, []{return okay(QVector<rules::CalculationConfiguration>{});});
  app::CalculatedPointWebSocketApi ws(h.api,runtime,{"https://scada.example.com"});transport::BeastHttpTransport transport;
  transport.addWebSocketRoute("/api/v1/calculations/points/subscribe",[&](const auto &r){return ws.canAcceptSet(r);},[&](const auto &r,auto *peer){ws.acceptSet(r,peer);});
  QString error;if(!transport.listen("127.0.0.1",0,&error))QSKIP(qPrintable(QString("本机回环不可用: ")+error));
  QJsonArray ids;for(int i=0;i<100;++i)ids.append(QString::number(i).rightJustified(3,u'0')+QString(61,u'p'));
  const auto query=QByteArray("projectId=project-1&pointIds=")+QUrl::toPercentEncoding(QString::fromUtf8(QJsonDocument(ids).toJson(QJsonDocument::Compact)));
  const auto url=QUrl::fromEncoded(QByteArray("ws://127.0.0.1:")+QByteArray::number(transport.boundPort())+"/api/v1/calculations/points/subscribe?"+query);
  QNetworkRequest request(url);request.setRawHeader("Cookie",app::session_http::kSessionCookieName+'='+h.state->session.rawToken.toLatin1());
  std::vector<std::unique_ptr<QWebSocket>> sockets;std::vector<std::unique_ptr<QSignalSpy>> frames;
  for(int i=0;i<6;++i){sockets.emplace_back(std::make_unique<QWebSocket>(QStringLiteral("https://scada.example.com")));frames.emplace_back(std::make_unique<QSignalSpy>(sockets.back().get(),&QWebSocket::textMessageReceived));sockets.back()->open(request);}
  QTRY_VERIFY_WITH_TIMEOUT(std::all_of(frames.cbegin(),frames.cend(),[](const auto &spy){return !spy->isEmpty();}),10000);
  for(const auto &spy:frames){const auto frame=QJsonDocument::fromJson(spy->first().first().toString().toUtf8()).object();QCOMPARE(frame["messageType"],QJsonValue("CalculatedPoints"));QCOMPARE(frame["states"].toObject()["points"].toArray().size(),100);}
  for(int change=1;change<=10;++change){
      view.result.value=double(change+1);emit runtime.changed("project-1",ids.last().toString());
      QTRY_VERIFY_WITH_TIMEOUT(std::all_of(frames.cbegin(),frames.cend(),[change](const auto &spy){return spy->size()>=change+1;}),5000);
      for(const auto &spy:frames){const auto frame=QJsonDocument::fromJson(spy->at(change).first().toString().toUtf8()).object();QCOMPARE(frame["states"].toObject()["points"].toArray().last().toObject()["point"].toObject()["value"].toObject()["value"],QJsonValue(double(change+1)));}
  }
  ws.invalidateScopes(u"project-1");QTRY_VERIFY_WITH_TIMEOUT(std::all_of(sockets.cbegin(),sockets.cend(),[](const auto &socket){return socket->state()==QAbstractSocket::UnconnectedState;}),5000);transport.stop();
 }
};
QTEST_GUILESS_MAIN(CalculationHttpApiTest)
#include "test_calculation_http_api.moc"
