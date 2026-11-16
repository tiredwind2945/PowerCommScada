#include "ScopeReadTestSupport.h"
#include "powercommscada/app/RuntimeCatalogHttpApi.h"
#include "powercommscada/identity/Session.h"
#include "powercommscada/integration/forward/RuntimeModelBuilder.h"
#include "powercommscada/integration/forward/RuntimeModelValidator.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QMutexLocker>
#include <QTest>
#include <QThread>
#include <atomic>

using namespace powercommscada;
namespace {
template<typename T> persistence::DbResult<T> okay(T value) { return persistence::DbResult<T>::success(std::move(value)); }
struct State {
    QMutex mutex;
    identity::UserAccount user;
    identity::AuthorizationSnapshot auth;
    identity::IssuedSession session;
    project::RuntimeCatalogSnapshot snapshot;
    bool revokeDuringRead = false;
    bool partitioned = false;
    QStringList sourceOrder;
    bool changePartitionPage = false;
    int pageReads = 0;
    bool changed = false;
    bool budget = false;
    bool revokeDependencyDuringVerify = false;
    int authenticationAgeMillis = 0;
    std::atomic<bool> wrongThread{false};
    std::atomic<int> snapshotReads{0};
    QThread *mainThread = QThread::currentThread();
};
identity::RoleBinding grant(QString action, identity::ScopeType scope, QString scopeId)
{
    identity::RoleBinding result;
    result.subjectId = QStringLiteral("user-1"); result.roleId = QStringLiteral("role-1");
    result.projectId = QStringLiteral("project-1"); result.scopeType = scope; result.scopeId = std::move(scopeId);
    result.permissions.insert(std::move(action)); return result;
}
class AuthBackend final : public identity::IIdentityBackend {
public:
    explicit AuthBackend(std::shared_ptr<State> state) : m_state(std::move(state)) {}
    identity::AuthenticationResult authenticate(identity::AuthenticationRequest) override { return {}; }
    identity::LogoutResult logout(identity::LogoutRequest) override { return {}; }
    identity::CurrentSessionResult currentSession(identity::CurrentSessionRequest request) override {
        QMutexLocker lock(&m_state->mutex);
        if (request.rawToken != m_state->session.rawToken) return {};
        identity::CurrentSessionSuccess result;
        result.user = m_state->user; result.session = m_state->session.record; result.authorization = m_state->auth;
        return {identity::CurrentSessionOutcome::Success, identity::CurrentSessionDiagnostic::None, std::move(result), request.nowUtc.addMSecs(-m_state->authenticationAgeMillis)};
    }
private: std::shared_ptr<State> m_state;
};
class CatalogBackend final : public project::IRuntimeCatalogRepository {
public:
    explicit CatalogBackend(std::shared_ptr<State> state) : m_state(std::move(state)), m_thread(QThread::currentThread()) {
        if (m_thread == m_state->mainThread) m_state->wrongThread = true;
    }
    ~CatalogBackend() override { if (m_thread != QThread::currentThread()) m_state->wrongThread = true; }
    persistence::DbResult<QList<project::Project>> projects(QStringView after, int) override {
        return okay(after.isEmpty() ? QList<project::Project>{m_state->snapshot.project} : QList<project::Project>{});
    }
    persistence::DbResult<project::RuntimeCatalogSnapshot> snapshot(QStringView, project::RuntimeCatalogPurpose) override {
        ++m_state->snapshotReads;
        QMutexLocker lock(&m_state->mutex);
        if (m_state->budget) return persistence::DbResult<project::RuntimeCatalogSnapshot>::failure(
            {persistence::DbErrorCode::CapacityExceeded, {}, {}, false});
        if (m_state->revokeDuringRead) m_state->auth.bindings.clear();
        return okay(m_state->snapshot);
    }
    persistence::DbResult<std::optional<project::RuntimeCatalogSnapshot>> partitionPage(QStringView, QStringView after, QStringView = {}, QStringView = {}) override {
        using R=persistence::DbResult<std::optional<project::RuntimeCatalogSnapshot>>;
        QMutexLocker lock(&m_state->mutex);
        if(!m_state->partitioned)return R::success(std::nullopt);
        ++m_state->pageReads;
        auto result=m_state->snapshot;result.points.clear();
        for(const auto &point:m_state->snapshot.points)if(point.pointId>after){result.points.append(point);break;}
        if(!result.points.isEmpty()&&result.points.last().pointId!=m_state->snapshot.points.last().pointId)
            result.nextAfterPointId=result.points.last().pointId;
        if(m_state->changePartitionPage&&!after.isEmpty())++result.project.rowVersion;
        if(m_state->revokeDuringRead)m_state->auth.bindings.clear();
        return R::success(result);
    }
    persistence::DbResult<project::RuntimeCatalogSnapshot> sourcePage(QStringView,QStringView after,QStringView,QStringView,QStringView,QStringView) override {
        QMutexLocker lock(&m_state->mutex);auto result=m_state->snapshot;result.points.clear();
        const auto &ids=m_state->sourceOrder;int start=0;
        if(!after.isEmpty()){start=ids.indexOf(after.toString())+1;if(!start)return persistence::DbResult<project::RuntimeCatalogSnapshot>::failure({persistence::DbErrorCode::Conflict,{},"SOURCE_ORDER_CURSOR_INVALID",false});}
        for(int i=start;i<ids.size()&&i<start+2;++i)for(const auto &point:m_state->snapshot.points)if(point.pointId==ids[i])result.points.append(point);
        if(start+result.points.size()<ids.size())result.nextAfterPointId=result.points.last().pointId;
        if(m_state->changePartitionPage&&!after.isEmpty())++result.project.rowVersion;
        if(m_state->revokeDuringRead)m_state->auth.bindings.clear();
        return okay(result);
    }
    persistence::DbResult<void> verifyBaseline(const project::Project &) override {
        if(m_state->revokeDependencyDuringVerify){QMutexLocker lock(&m_state->mutex);m_state->auth.bindings={grant("history.read",identity::ScopeType::Point,"point-2")};}
        return m_state->changed ? persistence::DbResult<void>::failure({persistence::DbErrorCode::Conflict, {}, {}, false})
            : persistence::DbResult<void>::success();
    }
private: std::shared_ptr<State> m_state; QThread *m_thread;
};
std::shared_ptr<State> initial()
{
    auto state = std::make_shared<State>(); const auto now = QDateTime::currentDateTimeUtc();
    state->user.userId = QStringLiteral("user-1"); state->user.username = QStringLiteral("operator");
    state->user.normalizedUsername = QStringLiteral("operator"); state->user.displayName = QStringLiteral("Operator");
    state->user.authzVersion = 2; state->user.rowVersion = 1;
    state->user.createdAtUtc = now.addDays(-1); state->user.updatedAtUtc = now;
    state->auth.authzVersion = 2;
    state->auth.bindings = {grant(QStringLiteral("point.read"), identity::ScopeType::Point, QStringLiteral("point-2"))};
    state->session = *identity::SessionTokenService{}.issue(state->user, now);
    state->snapshot.project.projectId = QStringLiteral("project-1"); state->snapshot.project.name = QStringLiteral("电站");
    state->snapshot.project.status = project::ProjectStatus::Active;
    state->snapshot.project.activeRevisionId = QStringLiteral("revision-1"); state->snapshot.project.rowVersion = 3;
    const auto key = project::runtimeCatalogChannelKey(u"node:1", u"channel:1");
    state->snapshot.channels = {{key, QStringLiteral("node:1"), QStringLiteral("channel:1"), QStringLiteral("通道"), false}};
    for (int index = 1; index <= 3; ++index) {
        project::RuntimeCatalogPoint point;
        point.pointId = QStringLiteral("point-%1").arg(index); point.name = QStringLiteral("电压%1").arg(index);
        point.unit = QStringLiteral("V"); point.valueKind = QStringLiteral("analog");
        point.metadataRevisionId = QStringLiteral("revision-1"); point.metadataUnavailable = false;
        point.sourceStatus = QStringLiteral("active");
        point.sources = {{QStringLiteral("node:1"), QStringLiteral("channel:1"), QStringLiteral("binding-%1").arg(index), true}};
        point.channelKeys.insert(key); point.historySources.insert(QStringLiteral("realtime"));
        state->snapshot.points.append(point);
    }
    return state;
}
transport::HttpRequest request(const State &state, QString query)
{
    transport::HttpRequest result; result.method = QStringLiteral("GET"); result.path = QStringLiteral("/api/v1/runtime/catalog/points");
    result.query = std::move(query); result.headers.insert(QStringLiteral("cookie"),
        QString::fromLatin1(app::session_http::kSessionCookieName) + u'=' + state.session.rawToken); return result;
}
QJsonObject json(const transport::HttpResponse &response) { return QJsonDocument::fromJson(response.body).object(); }
}
class RuntimeCatalogHttpTest final : public QObject {
    Q_OBJECT
private slots:
    void calculatedDirectoryRequiresOneDependencyGrantAndFinalRecheck();
    void channelWitnessMustRemainAuthorized();
    void channelWitnessScanSkipsOnlyAlreadyCoveredChannels();
    void ancestorReadFiltersBeforePaginationAndFencesOldResponse();
    void equipmentOnlyProjectDiscoveryRequiresOneBindingAndActiveDirectory();
    void pointScopeProjectDiscoveryAndNoScopeUnion();
    void historyOnlyArchivedUnknownPoint();
    void partitionPagesFilterBeforePaginationAndRejectChangedBaseline();
    void completePaginationAndExactLookup();
    void pointKindFiltersAuthorizedRowsBeforePagination();
    void changedBaselineAndRevocation();
    void malformedQueriesAndExplicitBudget();
    void canonicalFrameworkMetadataPreservesDoublePointAndDisabledSource();
    void sourceOrderPaginatesAfterAuthorizationAndFilters();
    void indexOnlyReturnsAuthorizedIdsAndRequiresRevision();
    void indexFingerprintChangesWithAuthorityAndFilters();
    void indexFingerprintChangesWithTrustedGraph();
    void destinationFilterRequiresCurrentProjectForwardingPermission();
};
void RuntimeCatalogHttpTest::channelWitnessScanSkipsOnlyAlreadyCoveredChannels()
{
    auto state=initial();state->partitioned=true;
    const auto secondKey=project::runtimeCatalogChannelKey(u"node:1",u"channel:2");
    state->snapshot.channels.append({secondKey,"node:1","channel:2","第二通道",false});
    state->snapshot.points[1].channelKeys.insert(secondKey);
    state->snapshot.points[2].channelKeys={secondKey};
    state->auth.bindings={grant("point.read",identity::ScopeType::Point,"point-1"),grant("point.read",identity::ScopeType::Point,"point-3")};
    identity::BoundedAuthenticationWorker auth([state](QString *){return std::make_unique<AuthBackend>(state);});QVERIFY(auth.start());
    app::RuntimeCatalogHttpApi api(auth,[state]{return std::make_unique<CatalogBackend>(state);});
    const auto input=request(*state,"purpose=realtime&projectId=project-1&limit=1");
    auto first=api.channels(input);first.waitForFinished();QCOMPARE(first.result().status,200);
    const auto firstBody=json(first.result());QCOMPARE(firstBody["channels"].toArray().size(),1);
    const auto cursor=firstBody["nextAfterChannelKey"].toString();QVERIFY(!cursor.isEmpty());
    auto second=api.channels(request(*state,"purpose=realtime&projectId=project-1&limit=1&afterChannelKey="+cursor));second.waitForFinished();
    QCOMPARE(second.result().status,200);QCOMPARE(json(second.result())["channels"].toArray().size(),1);
    {QMutexLocker lock(&state->mutex);state->auth.bindings={grant("point.read",identity::ScopeType::Point,"point-1")};}
    auto restricted=api.channels(input);restricted.waitForFinished();QCOMPARE(restricted.result().status,200);
    QCOMPARE(json(restricted.result())["channels"].toArray().size(),1);QVERIFY(json(restricted.result())["nextAfterChannelKey"].isNull());
    api.stop();auth.stop();
}
void RuntimeCatalogHttpTest::channelWitnessMustRemainAuthorized()
{
    auto state=initial();state->auth.bindings={grant("history.read",identity::ScopeType::Project,"project-1")};
    identity::BoundedAuthenticationWorker auth([state](QString *){return std::make_unique<AuthBackend>(state);});QVERIFY(auth.start());
    app::RuntimeCatalogHttpApi api(auth,[state]{return std::make_unique<CatalogBackend>(state);});
    const auto input=request(*state,"purpose=history&projectId=project-1");
    auto answer=api.channels(input);answer.waitForFinished();QCOMPARE(answer.result().status,200);QCOMPARE(json(answer.result())["channels"].toArray().size(),1);
    state->revokeDependencyDuringVerify=true;answer=api.channels(input);answer.waitForFinished();QCOMPARE(answer.result().status,403);QVERIFY(!answer.result().body.contains("channel:1"));
    api.stop();auth.stop();
}
void RuntimeCatalogHttpTest::destinationFilterRequiresCurrentProjectForwardingPermission()
{
    auto state=initial();state->sourceOrder={"point-1","point-2","point-3"};
    state->auth.bindings={grant("point.read",identity::ScopeType::Project,"project-1")};
    identity::BoundedAuthenticationWorker auth([state](QString*){return std::make_unique<AuthBackend>(state);});QVERIFY(auth.start());
    app::RuntimeCatalogHttpApi api(auth,[state]{return std::make_unique<CatalogBackend>(state);});
    const QString query="purpose=realtime&projectId=project-1&order=source&destinationId=out-1&limit=1";
    auto denied=api.points(request(*state,query));denied.waitForFinished();QCOMPARE(denied.result().status,403);
    auto invalid=api.points(request(*state,"purpose=realtime&projectId=project-1&destinationId=out-1"));invalid.waitForFinished();QCOMPARE(invalid.result().status,400);
    {QMutexLocker lock(&state->mutex);state->auth.bindings[0].permissions.insert("forwarding.read");state->auth.bindings[0].permissions.insert("workspace.ops.enter");}
    auto allowed=api.points(request(*state,query));allowed.waitForFinished();QCOMPARE(allowed.result().status,200);
    {QMutexLocker lock(&state->mutex);state->revokeDuringRead=true;}
    auto revoked=api.points(request(*state,query));revoked.waitForFinished();QCOMPARE(revoked.result().status,403);
    api.stop();auth.stop();
}
void RuntimeCatalogHttpTest::sourceOrderPaginatesAfterAuthorizationAndFilters()
{
    auto state=initial();state->sourceOrder={"point-3","point-1","point-2"};
    state->snapshot.points[0].valueKind="single_point";state->snapshot.points[1].valueKind="analog";state->snapshot.points[2].valueKind="single_point";
    state->auth.bindings={grant("point.read",identity::ScopeType::Project,"project-1")};
    identity::BoundedAuthenticationWorker auth([state](QString*){return std::make_unique<AuthBackend>(state);});QVERIFY(auth.start());
    app::RuntimeCatalogHttpApi api(auth,[state]{return std::make_unique<CatalogBackend>(state);});
    auto first=api.points(request(*state,"purpose=realtime&projectId=project-1&order=source&pointKind=signal&limit=1"));first.waitForFinished();
    QCOMPARE(first.result().status,200);QCOMPARE(json(first.result())["points"].toArray()[0].toObject()["pointId"].toString(),QString("point-3"));
    QCOMPARE(json(first.result())["nextAfterPointId"].toString(),QString("point-3"));
    auto next=api.points(request(*state,"purpose=realtime&projectId=project-1&order=source&pointKind=signal&limit=1&afterPointId=point-3&expectedActiveRevisionId=revision-1"));next.waitForFinished();
    QCOMPARE(next.result().status,200);QCOMPARE(json(next.result())["points"].toArray()[0].toObject()["pointId"].toString(),QString("point-1"));
    QVERIFY(json(next.result())["nextAfterPointId"].isNull());
    auto bad=api.points(request(*state,"purpose=realtime&projectId=project-1&order=source&afterPointId=point-3"));bad.waitForFinished();QCOMPARE(bad.result().status,400);
    {QMutexLocker lock(&state->mutex);state->auth.bindings={grant("point.read",identity::ScopeType::Point,"point-2")};}
    auto restricted=api.points(request(*state,"purpose=realtime&projectId=project-1&order=source&limit=1"));restricted.waitForFinished();
    QCOMPARE(restricted.result().status,200);QCOMPARE(json(restricted.result())["points"].toArray()[0].toObject()["pointId"].toString(),QString("point-2"));
    api.stop();auth.stop();
}
void RuntimeCatalogHttpTest::indexOnlyReturnsAuthorizedIdsAndRequiresRevision()
{
    auto state=initial();state->sourceOrder={"point-3","point-1","point-2"};
    state->auth.bindings={grant("point.read",identity::ScopeType::Point,"point-2")};
    identity::BoundedAuthenticationWorker auth([state](QString*){return std::make_unique<AuthBackend>(state);});QVERIFY(auth.start());
    app::RuntimeCatalogHttpApi api(auth,[state]{return std::make_unique<CatalogBackend>(state);});
    const QString query="purpose=realtime&projectId=project-1&order=source&indexOnly=1&limit=400&expectedActiveRevisionId=revision-1";
    auto result=api.points(request(*state,query));result.waitForFinished();QCOMPARE(result.result().status,200);
    const auto rows=json(result.result())["points"].toArray();QCOMPARE(rows.size(),1);QCOMPARE(rows[0].toObject().size(),1);QCOMPARE(rows[0].toObject()["pointId"].toString(),QString("point-2"));
    for (const QString &invalid : {QString("purpose=realtime&projectId=project-1&order=source&indexOnly=1&limit=400"),QString("purpose=realtime&projectId=project-1&order=source&limit=400"),QString("purpose=realtime&projectId=project-1&indexOnly=1&limit=400&expectedActiveRevisionId=revision-1"),QString("purpose=realtime&projectId=project-1&order=source&indexOnly=1&limit=401&expectedActiveRevisionId=revision-1")}) {
        auto bad=api.points(request(*state,invalid));bad.waitForFinished();QCOMPARE(bad.result().status,400);
    }
    auto old=api.points(request(*state,"purpose=realtime&projectId=project-1&order=source&indexOnly=1&limit=400&expectedActiveRevisionId=old"));old.waitForFinished();QCOMPARE(old.result().status,409);
    {QMutexLocker lock(&state->mutex);state->revokeDuringRead=true;}
    auto revoked=api.points(request(*state,query));revoked.waitForFinished();QVERIFY(revoked.result().status!=200);QVERIFY(!revoked.result().body.contains("point-2"));
    api.stop();auth.stop();
}
void RuntimeCatalogHttpTest::indexFingerprintChangesWithAuthorityAndFilters()
{
    auto state=initial();state->sourceOrder={"point-1","point-2","point-3"};
    state->auth.bindings={grant("point.read",identity::ScopeType::Project,"project-1")};
    identity::BoundedAuthenticationWorker auth([state](QString*){return std::make_unique<AuthBackend>(state);});QVERIFY(auth.start());
    app::RuntimeCatalogHttpApi api(auth,[state]{return std::make_unique<CatalogBackend>(state);});
    const QString base="purpose=realtime&projectId=project-1&order=source&expectedActiveRevisionId=revision-1";
    auto first=api.points(request(*state,base+"&limit=1"));first.waitForFinished();QCOMPARE(first.result().status,200);
    const auto fingerprint=json(first.result())["indexFingerprint"].toString();QCOMPARE(fingerprint.size(),64);
    auto next=api.points(request(*state,base+"&indexOnly=1&limit=400&afterPointId=point-1"));next.waitForFinished();QCOMPARE(next.result().status,200);QCOMPARE(json(next.result())["indexFingerprint"].toString(),fingerprint);
    auto filtered=api.points(request(*state,base+"&pointKind=measurement"));filtered.waitForFinished();QVERIFY(json(filtered.result())["indexFingerprint"].toString()!=fingerprint);
    {QMutexLocker lock(&state->mutex);state->auth.bindings={grant("point.read",identity::ScopeType::Point,"point-2")};}
    auto restricted=api.points(request(*state,base));restricted.waitForFinished();QCOMPARE(restricted.result().status,200);QVERIFY(json(restricted.result())["indexFingerprint"].toString()!=fingerprint);
    {QMutexLocker lock(&state->mutex);state->auth.bindings[0].validUntil=QDateTime::currentDateTimeUtc().addSecs(-1);}
    auto expired=api.points(request(*state,base));expired.waitForFinished();QCOMPARE(expired.result().status,403);
    api.stop();auth.stop();
}
void RuntimeCatalogHttpTest::indexFingerprintChangesWithTrustedGraph()
{
    auto state=initial();state->sourceOrder={"point-1","point-2","point-3"};
    state->auth.bindings={scope_read_test::descendant(grant("point.read",identity::ScopeType::Area,"area-parent"))};
    auto resolver=std::make_shared<scope_read_test::Resolver>();
    identity::BoundedAuthenticationWorker auth([state](QString*){return std::make_unique<AuthBackend>(state);});QVERIFY(auth.start());
    app::RuntimeCatalogHttpApi api(auth,[state]{return std::make_unique<CatalogBackend>(state);});api.setScopeReadAccess(resolver->access());
    const QString query="purpose=realtime&projectId=project-1&order=source&expectedActiveRevisionId=revision-1";
    auto first=api.points(request(*state,query));first.waitForFinished();QCOMPARE(first.result().status,200);
    const auto fingerprint=json(first.result())["indexFingerprint"].toString();QCOMPARE(fingerprint.size(),64);
    resolver->movePoint(u"point-2",QStringLiteral("equipment-2"));
    auto changed=api.points(request(*state,query));changed.waitForFinished();QCOMPARE(changed.result().status,200);
    QVERIFY(json(changed.result())["indexFingerprint"].toString()!=fingerprint);
    QCOMPARE(json(changed.result())["points"].toArray().size(),2);
    api.stop();auth.stop();
}
void RuntimeCatalogHttpTest::pointKindFiltersAuthorizedRowsBeforePagination()
{
    auto state = initial();
    state->snapshot.points[0].valueKind = "single_point";
    state->snapshot.points[1].valueKind = "analog";
    state->snapshot.points[2].valueKind = "double_point";
    state->auth.bindings = {grant("point.read", identity::ScopeType::Project, "project-1")};
    identity::BoundedAuthenticationWorker auth([state](QString *) { return std::make_unique<AuthBackend>(state); }); QVERIFY(auth.start());
    app::RuntimeCatalogHttpApi api(auth, [state] { return std::make_unique<CatalogBackend>(state); });
    auto first = api.points(request(*state, "purpose=realtime&projectId=project-1&pointKind=signal&limit=1")); first.waitForFinished();
    QCOMPARE(first.result().status, 200);
    QCOMPARE(json(first.result())["points"].toArray()[0].toObject()["pointId"].toString(), QString("point-1"));
    QCOMPARE(json(first.result())["nextAfterPointId"].toString(), QString("point-1"));
    auto second = api.points(request(*state, "purpose=realtime&projectId=project-1&pointKind=signal&limit=1&afterPointId=point-1")); second.waitForFinished();
    QCOMPARE(json(second.result())["points"].toArray()[0].toObject()["pointId"].toString(), QString("point-3"));
    QVERIFY(json(second.result())["nextAfterPointId"].isNull());
    { QMutexLocker lock(&state->mutex); state->auth.bindings = {grant("point.read", identity::ScopeType::Point, "point-2")}; }
    auto denied = api.points(request(*state, "purpose=realtime&projectId=project-1&pointKind=signal")); denied.waitForFinished();
    QVERIFY(json(denied.result())["points"].toArray().isEmpty());
    auto bad = api.points(request(*state, "purpose=realtime&projectId=project-1&pointKind=unknown")); bad.waitForFinished(); QCOMPARE(bad.result().status, 400);
    api.stop(); auth.stop();
}
void RuntimeCatalogHttpTest::calculatedDirectoryRequiresOneDependencyGrantAndFinalRecheck()
{
    auto state=initial();auto &point=state->snapshot.points[1];point.calculated=true;point.sourceStatus="calculated";point.sources.clear();point.calculationDependencies={"point-1"};
    state->auth.bindings={grant("history.read",identity::ScopeType::Point,"point-1"),grant("history.read",identity::ScopeType::Point,"point-2")};
    identity::BoundedAuthenticationWorker auth([state](QString *){return std::make_unique<AuthBackend>(state);});QVERIFY(auth.start());
    app::RuntimeCatalogHttpApi api(auth,[state]{return std::make_unique<CatalogBackend>(state);});
    const auto input=request(*state,"purpose=history&projectId=project-1&exactPointId=point-2");
    auto answer=api.points(input);answer.waitForFinished();QCOMPARE(answer.result().status,200);QVERIFY(json(answer.result())["points"].toArray().isEmpty());
    state->auth.bindings={grant("history.read",identity::ScopeType::Project,"project-1")};
    answer=api.points(input);answer.waitForFinished();QCOMPARE(answer.result().status,200);const auto row=json(answer.result())["points"].toArray()[0].toObject();QCOMPARE(row["sourceStatus"].toString(),QStringLiteral("calculated"));QVERIFY(row["sources"].toArray().isEmpty());QVERIFY(row["canReadHistory"].toBool());
    state->revokeDependencyDuringVerify=true;answer=api.points(input);answer.waitForFinished();QCOMPARE(answer.result().status,403);
    api.stop();auth.stop();
}
void RuntimeCatalogHttpTest::equipmentOnlyProjectDiscoveryRequiresOneBindingAndActiveDirectory()
{
    auto state = initial(); state->snapshot.points.clear(); state->snapshot.channels.clear();
    state->snapshot.project.activeRevisionId = "security-current";
    auto binding = scope_read_test::descendant(grant("equipment.read", identity::ScopeType::Area, "area-parent"));
    binding.permissions.insert("workspace.ops.enter"); state->auth.bindings = {binding};
    auto resolver = std::make_shared<scope_read_test::Resolver>();
    identity::BoundedAuthenticationWorker auth([state](QString *) { return std::make_unique<AuthBackend>(state); });
    QVERIFY(auth.start());
    app::RuntimeCatalogHttpApi api(auth, [state] { return std::make_unique<CatalogBackend>(state); });
    api.setScopeReadAccess(resolver->access());
    auto selected = api.projects(request(*state, "purpose=equipment&limit=1")); selected.waitForFinished();
    QCOMPARE(selected.result().status, 200);
    QCOMPARE(json(selected.result())["projects"].toArray().size(), 1);
    QCOMPARE(json(selected.result())["purpose"].toString(), QString("equipment"));
    QCOMPARE(state->snapshotReads.load(), 0); // an equipment-only user needs no point privilege
    auto badPoints = api.points(request(*state, "purpose=equipment&projectId=project-1")); badPoints.waitForFinished();
    QCOMPARE(badPoints.result().status, 400);
    auto badChannels = api.channels(request(*state, "purpose=equipment&projectId=project-1")); badChannels.waitForFinished();
    QCOMPARE(badChannels.result().status, 400);
    auto split = binding; split.permissions = {"workspace.ops.enter"}; binding.permissions = {"equipment.read"};
    { QMutexLocker lock(&state->mutex); state->auth.bindings = {binding, split}; }
    auto denied = api.projects(request(*state, "purpose=equipment")); denied.waitForFinished();
    QCOMPARE(denied.result().status, 200); QVERIFY(json(denied.result())["projects"].toArray().isEmpty());
    binding.permissions.insert("workspace.ops.enter");
    { QMutexLocker lock(&state->mutex); state->auth.bindings = {binding}; }
    auto access = resolver->access(); access.equipmentIds = [](QStringView) { return QStringList{}; };
    api.setScopeReadAccess(access);
    auto retired = api.projects(request(*state, "purpose=equipment")); retired.waitForFinished();
    QCOMPARE(retired.result().status, 200); QVERIFY(json(retired.result())["projects"].toArray().isEmpty());
    api.setScopeReadAccess(resolver->access());
    resolver->movePoint(u"point-1", "equipment-2");
    bool sent = false; QVERIFY(selected.result().outboundGuard);
    QVERIFY(!selected.result().outboundGuard([&] { sent = true; })); QVERIFY(!sent);
    resolver->close();
    auto closed = api.projects(request(*state, "purpose=equipment")); closed.waitForFinished();
    QCOMPARE(closed.result().status, 403);
    QVERIFY(auth.stop());
}
void RuntimeCatalogHttpTest::ancestorReadFiltersBeforePaginationAndFencesOldResponse()
{
    auto state = initial();
    state->auth.bindings = {scope_read_test::descendant(grant("point.read", identity::ScopeType::Area, "area-parent"))};
    auto resolver = std::make_shared<scope_read_test::Resolver>();
    resolver->movePoint(u"point-1", "equipment-2");
    identity::BoundedAuthenticationWorker auth([state](QString *) { return std::make_unique<AuthBackend>(state); });
    QVERIFY(auth.start());
    app::RuntimeCatalogHttpApi api(auth, [state] { return std::make_unique<CatalogBackend>(state); });
    api.setScopeReadAccess(resolver->access());
    auto first = api.points(request(*state, "purpose=realtime&projectId=project-1&limit=1")); first.waitForFinished();
    QCOMPARE(first.result().status, 200);
    QCOMPARE(json(first.result())["points"].toArray()[0].toObject()["pointId"].toString(), QString("point-2"));
    QCOMPARE(json(first.result())["nextAfterPointId"].toString(), QString("point-2"));
    auto second = api.points(request(*state, "purpose=realtime&projectId=project-1&limit=1&afterPointId=point-2")); second.waitForFinished();
    QCOMPARE(second.result().status, 200);
    QCOMPARE(json(second.result())["points"].toArray()[0].toObject()["pointId"].toString(), QString("point-3"));
    QVERIFY(json(second.result())["nextAfterPointId"].isNull());
    bool sent = false;
    QVERIFY(first.result().outboundGuard);
    resolver->movePoint(u"point-2", "equipment-2", true);
    QVERIFY(!first.result().outboundGuard([&]{sent = true;}));
    QVERIFY(!sent);
    auto moved = api.points(request(*state, "purpose=realtime&projectId=project-1&exactPointId=point-2")); moved.waitForFinished();
    QVERIFY(json(moved.result())["points"].toArray().isEmpty());
    resolver->close();
    { QMutexLocker lock(&state->mutex); state->auth.bindings = {grant("point.read", identity::ScopeType::Project, "project-1")}; }
    auto closed = api.points(request(*state, "purpose=realtime&projectId=project-1")); closed.waitForFinished();
    QCOMPARE(closed.result().status, 403);
    api.stop(); auth.stop();
}
void RuntimeCatalogHttpTest::pointScopeProjectDiscoveryAndNoScopeUnion()
{
    auto state = initial();
    identity::BoundedAuthenticationWorker auth([state](QString *) { return std::make_unique<AuthBackend>(state); }); QVERIFY(auth.start());
    app::RuntimeCatalogHttpApi api(auth, [state] { return std::make_unique<CatalogBackend>(state); });
    auto projects = api.projects(request(*state, QStringLiteral("purpose=realtime"))); projects.waitForFinished();
    QCOMPARE(projects.result().status, 200); QCOMPARE(json(projects.result())["projects"].toArray().size(), 1);
    auto points = api.points(request(*state, QStringLiteral("purpose=realtime&projectId=project-1"))); points.waitForFinished();
    QCOMPARE(points.result().status, 200); const auto rows = json(points.result())["points"].toArray(); QCOMPARE(rows.size(), 1);
    QCOMPARE(rows[0].toObject()["pointId"].toString(), QStringLiteral("point-2"));
    QVERIFY(!rows[0].toObject()["canReadHistory"].toBool()); QVERIFY(!state->wrongThread);
    { QMutexLocker lock(&state->mutex); state->auth.bindings = {
        grant(QStringLiteral("point.read"), identity::ScopeType::Point, QStringLiteral("point-1")),
        grant(QStringLiteral("history.read"), identity::ScopeType::Point, QStringLiteral("point-2"))}; }
    points = api.points(request(*state, QStringLiteral("purpose=realtime&projectId=project-1&exactPointId=point-2"))); points.waitForFinished();
    QCOMPARE(points.result().status, 200); QVERIFY(json(points.result())["points"].toArray().isEmpty());
    api.stop(); auth.stop();
}
void RuntimeCatalogHttpTest::historyOnlyArchivedUnknownPoint()
{
    auto state = initial(); state->auth.bindings = {grant(QStringLiteral("history.read"), identity::ScopeType::Point, QStringLiteral("point-2"))};
    auto &point = state->snapshot.points[1]; point.metadataUnavailable = true; point.metadataRevisionId.clear();
    point.name = point.pointId; point.valueKind = QStringLiteral("unknown"); point.sourceStatus = QStringLiteral("archived"); point.sources.clear();
    point.historySources = {QStringLiteral("events")};
    identity::BoundedAuthenticationWorker auth([state](QString *) { return std::make_unique<AuthBackend>(state); }); QVERIFY(auth.start());
    app::RuntimeCatalogHttpApi api(auth, [state] { return std::make_unique<CatalogBackend>(state); });
    auto result = api.points(request(*state, QStringLiteral("purpose=history&projectId=project-1"))); result.waitForFinished();
    QCOMPARE(result.result().status, 200); const auto row = json(result.result())["points"].toArray()[0].toObject();
    QVERIFY(row["canReadHistory"].toBool()); QVERIFY(!row["canReadRealtime"].toBool()); QVERIFY(row["metadataRevisionId"].isNull());
    QCOMPARE(row["sourceStatus"].toString(), QStringLiteral("archived")); QCOMPARE(row["historySources"].toArray(), QJsonArray{QStringLiteral("events")});
    result = api.projects(request(*state, QStringLiteral("purpose=history"))); result.waitForFinished(); QCOMPARE(result.result().status, 200);
    QCOMPARE(json(result.result())["projects"].toArray().size(), 1); api.stop(); auth.stop();
}
void RuntimeCatalogHttpTest::partitionPagesFilterBeforePaginationAndRejectChangedBaseline()
{
    auto state=initial();state->partitioned=true;
    identity::BoundedAuthenticationWorker auth([state](QString*){return std::make_unique<AuthBackend>(state);});QVERIFY(auth.start());
    app::RuntimeCatalogHttpApi api(auth,[state]{return std::make_unique<CatalogBackend>(state);});
    auto result=api.points(request(*state,"purpose=realtime&projectId=project-1&limit=1"));result.waitForFinished();
    QCOMPARE(result.result().status,200);QCOMPARE(json(result.result())["points"].toArray().size(),1);
    QCOMPARE(json(result.result())["points"].toArray()[0].toObject()["pointId"].toString(),QString("point-2"));
    QCOMPARE(state->snapshotReads.load(),0);QVERIFY(state->pageReads>=2);
    state->changePartitionPage=true;
    result=api.points(request(*state,"purpose=realtime&projectId=project-1"));result.waitForFinished();QCOMPARE(result.result().status,409);
    state->changePartitionPage=false;state->revokeDuringRead=true;
    result=api.points(request(*state,"purpose=realtime&projectId=project-1"));result.waitForFinished();QCOMPARE(result.result().status,403);
    QVERIFY(!result.result().body.contains("point-2"));api.stop();auth.stop();
}
void RuntimeCatalogHttpTest::completePaginationAndExactLookup()
{
    auto state = initial(); state->auth.bindings = {grant(QStringLiteral("point.read"), identity::ScopeType::Project, QStringLiteral("project-1"))};
    identity::BoundedAuthenticationWorker auth([state](QString *) { return std::make_unique<AuthBackend>(state); }); QVERIFY(auth.start());
    app::RuntimeCatalogHttpApi api(auth, [state] { return std::make_unique<CatalogBackend>(state); });
    QString after; QSet<QString> seen;
    do {
        auto result = api.points(request(*state, QStringLiteral("purpose=realtime&projectId=project-1&limit=1")
            + (after.isEmpty() ? QString{} : QStringLiteral("&afterPointId=") + after))); result.waitForFinished(); QCOMPARE(result.result().status, 200);
        const auto body = json(result.result()); const auto rows = body["points"].toArray(); QCOMPARE(rows.size(), 1);
        const auto id = rows[0].toObject()["pointId"].toString(); QVERIFY(!seen.contains(id)); seen.insert(id);
        after = body["nextAfterPointId"].toString();
    } while (!after.isEmpty());
    QCOMPARE(seen.size(), 3);
    auto exact = api.points(request(*state, QStringLiteral("purpose=realtime&projectId=project-1&exactPointId=point-3"))); exact.waitForFinished();
    QCOMPARE(json(exact.result())["points"].toArray()[0].toObject()["pointId"].toString(), QStringLiteral("point-3"));
    auto channels = api.channels(request(*state, QStringLiteral("purpose=realtime&projectId=project-1"))); channels.waitForFinished();
    QCOMPARE(json(channels.result())["channels"].toArray()[0].toObject()["channelKey"].toString(), project::runtimeCatalogChannelKey(u"node:1", u"channel:1"));
    api.stop(); auth.stop();
}
void RuntimeCatalogHttpTest::changedBaselineAndRevocation()
{
    auto state = initial();
    identity::BoundedAuthenticationWorker auth([state](QString *) { return std::make_unique<AuthBackend>(state); }); QVERIFY(auth.start());
    app::RuntimeCatalogHttpApi api(auth, [state] { return std::make_unique<CatalogBackend>(state); });
    state->changed = true;
    auto result = api.points(request(*state, QStringLiteral("purpose=realtime&projectId=project-1"))); result.waitForFinished();
    QCOMPARE(result.result().status, 409); QVERIFY(!result.result().body.contains("point-2"));
    state->changed = false; state->revokeDuringRead = true;
    result = api.points(request(*state, QStringLiteral("purpose=realtime&projectId=project-1"))); result.waitForFinished();
    QCOMPARE(result.result().status, 403); QVERIFY(!result.result().body.contains("point-2")); api.stop(); auth.stop();
}
void RuntimeCatalogHttpTest::malformedQueriesAndExplicitBudget()
{
    auto state = initial();
    identity::BoundedAuthenticationWorker auth([state](QString *) { return std::make_unique<AuthBackend>(state); }); QVERIFY(auth.start());
    app::RuntimeCatalogHttpApi api(auth, [state] { return std::make_unique<CatalogBackend>(state); });
    for (const auto &suffix : {"&limit=101", "&purpose=history", "&unknown=1", "&exactPointId=point-1&q=point"}) {
        auto result = api.points(request(*state, QStringLiteral("purpose=realtime&projectId=project-1") + QString::fromLatin1(suffix))); result.waitForFinished();
        QCOMPARE(result.result().status, 400);
    }
    state->budget = true;
    auto result = api.points(request(*state, QStringLiteral("purpose=realtime&projectId=project-1"))); result.waitForFinished();
    QCOMPARE(result.result().status, 503); QVERIFY(!json(result.result()).contains("points"));
    state->budget = false; state->authenticationAgeMillis = 3000;
    result = api.points(request(*state, QStringLiteral("purpose=realtime&projectId=project-1"))); result.waitForFinished();
    QCOMPARE(result.result().status, 503); QVERIFY(!json(result.result()).contains("points"));
    api.stop(); auth.stop();
}
void RuntimeCatalogHttpTest::canonicalFrameworkMetadataPreservesDoublePointAndDisabledSource()
{
    using namespace integration::forward_;
    const FrameworkAppRuntimeModelValidator validator;
    if (!validator.available()) QSKIP("Framework/app validation is not linked");
    RuntimeModelSource source;
    RuntimeIec104ChannelSource channel;
    channel.channelId = QStringLiteral("channel-1"); channel.nodeId = QStringLiteral("node-1");
    channel.name = QStringLiteral("双点通道"); channel.protocolId = QStringLiteral("iec104");
    channel.acquisitionRole = true; channel.enabled = true; channel.configured = true;
    channel.remoteAddress = QStringLiteral("127.0.0.1"); source.channels.append(channel);
    RuntimePointSource point;
    point.pointId = QStringLiteral("point-double"); point.name = QStringLiteral("断路器双点"); point.type = RuntimePointType::DoublePoint;
    point.inputs.append({QStringLiteral("binding-1"), channel.channelId, 100, 3, true}); source.points.append(point);
    const auto built = FrameworkAppRuntimeModelBuilder{}.build(source); QVERIFY2(built.valid(), qPrintable(built.diagnosticCode));
    RuntimeCatalogModelMetadata metadata; QVERIFY(validator.catalogMetadata(built.modelJson, &metadata));
    QCOMPARE(metadata.points.size(), 1); QCOMPARE(metadata.points[0].valueKind, QStringLiteral("double_point"));
    QCOMPARE(metadata.channels[0].name, QStringLiteral("双点通道")); QVERIFY(metadata.points[0].inputs[0].enabled);
    auto object = QJsonDocument::fromJson(built.modelJson).object(); auto bindings = object["bindings"].toArray();
    auto disabled = bindings[0].toObject(); disabled["enabled"] = false; bindings[0] = disabled; object["bindings"] = bindings;
    // Framework rejects any binding referencing a disabled channel, including disabled bindings.
    // A disabled input on an enabled channel is a valid configured source that produces no current values.
    QByteArray canonical; QString diagnostic;
    QVERIFY2(validator.canonicalize(QJsonDocument(object).toJson(QJsonDocument::Compact), &canonical, &diagnostic), qPrintable(diagnostic));
    QVERIFY(validator.catalogMetadata(canonical, &metadata)); QVERIFY(!metadata.points[0].inputs[0].enabled);
    QVERIFY(!validator.catalogMetadata(QByteArrayLiteral("{}"), &metadata));
}
QTEST_GUILESS_MAIN(RuntimeCatalogHttpTest)
#include "test_runtime_catalog_http_api.moc"
