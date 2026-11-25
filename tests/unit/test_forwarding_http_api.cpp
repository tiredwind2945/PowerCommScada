#include "powercommscada/app/ForwardingHttpApi.h"
#include "powercommscada/identity/Session.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMutexLocker>
#include <QSemaphore>
#include <QTest>
#include <QThread>

#include <algorithm>
#include <atomic>
#include <memory>

namespace powercommscada::app { int rcdInspectorMain(); }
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
    int delayBeforeCommitMillis = 0;
    bool revokeAfterCommit = false;
    bool revokeOnRead = false;
    bool changeRevisionOnRead = false;
    bool revokeOnRevisionRecheck = false;
    int revisionReads = 0;
    bool unknownCommit = false;
    bool failBeforeCommit = false;
    project::Project project;
    project::ProjectRevision draft;
    project::ProjectRevision published;
    QHash<QString, project::ForwardingConfigurationRecord> configurations;
    QHash<QString, project::ForwardingOperationRecord> operations;
    std::atomic<int> factories{0};
    std::atomic<int> saves{0};
    std::atomic<int> authentications{0};
    std::atomic<int> commitAuthorizationChecks{0};
    std::atomic<bool> wrongThread{false};
    QThread *mainThread = QThread::currentThread();
    QSemaphore *gate = nullptr;
    QVector<project::LogicalPoint> sourcePoints;
    QVector<project::Channel> sourceChannels;
    int sourceLimit = 0;
    QJsonArray originalOrder;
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
{ return {"workspace.engineering.enter", "forwarding.read", "forwarding.edit", "project.edit", "point.read"}; }

project::ForwardingConfiguration configuration(QString name = QStringLiteral("草稿去向"))
{
    project::ForwardingConfiguration result;
    result.projectId = "project-1";
    project::ForwardingDestination destination; destination.destinationId = "destination-1"; destination.name = std::move(name); destination.iec104Server = project::ForwardingIec104ServerSettings{}; result.destinations.append(destination);
    return result;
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

class ForwardingBackend final : public app::IForwardingHttpBackend
{
public:
    persistence::DbResult<QList<project::Channel>> channels(QStringView revision) override
    {
        QMutexLocker lock(&m_state->mutex);
        if(revision!=m_state->published.revisionId)return error<QList<project::Channel>>(persistence::DbErrorCode::NotFound);
        return okay(QList<project::Channel>(m_state->sourceChannels.cbegin(),m_state->sourceChannels.cend()));
    }
    persistence::DbResult<project::DraftRuntimeModelSource> sources(QStringView revision, const project::DraftSourcePageRequest &page) override
    {
        QMutexLocker lock(&m_state->mutex);
        m_state->sourceLimit = page.limit;
        if(revision!=m_state->draft.revisionId)return error<project::DraftRuntimeModelSource>(persistence::DbErrorCode::NotFound);
        project::DraftRuntimeModelSource result;result.revision=m_state->draft;
        result.channels=m_state->sourceChannels;result.points=m_state->sourcePoints;
        if(page.pageNumber>0){
            QSet<QString> ids(page.selectedPointIds.begin(),page.selectedPointIds.end());
            result.points.erase(std::remove_if(result.points.begin(),result.points.end(),[&](const auto &point){bool node=page.nodeId.isEmpty(),channel=page.channelId.isEmpty();for(const auto &input:point.iec104Inputs){channel|=input.channelId==page.channelId;for(const auto &c:result.channels)if(c.channelId==input.channelId)node|=c.nodeId==page.nodeId;}return !node||!channel||(!page.pointType.isEmpty()&&project::logicalPointTypeName(point.type)!=page.pointType)||(page.selectedOnly&&!ids.contains(point.pointId))||(!page.selectedOnly&&!page.search.isEmpty()&&!point.name.toCaseFolded().contains(page.search)&&!point.pointId.toCaseFolded().contains(page.search));}),result.points.end());
            QVector<QPair<project::LogicalPoint,int>> entries;
            for(const auto &point:result.points){if(page.selectedOnly){for(int i=0;i<page.selectedPointIds.size();++i)if(page.selectedPointIds[i]==point.pointId&&(page.search.isEmpty()||point.name.toCaseFolded().contains(page.search)||point.pointId.toCaseFolded().contains(page.search)||page.searchSelectionIndexes.contains(i)))entries.append({point,i});}else entries.append({point,-1});}
            std::sort(entries.begin(),entries.end(),[](const auto &a,const auto &b){return a.first.pointId==b.first.pointId?a.second<b.second:a.first.pointId<b.first.pointId;});
            result.sourceTotalCount=entries.size();result.sourceTotalPages=qMax(1,int((entries.size()+page.pageSize-1)/page.pageSize));result.sourcePageNumber=page.lastPage?result.sourceTotalPages:qMin(page.pageNumber,result.sourceTotalPages);result.points.clear();
            for(const auto &entry:entries.mid((result.sourcePageNumber-1)*page.pageSize,page.pageSize)){result.points.append(entry.first);if(page.selectedOnly)result.sourceSelectionIndexes.append(entry.second);}
            result.sourceChannelNames.insert("channel-1","测试采集通道");
            if(page.includeOriginalOrder)result.originalOrder=m_state->originalOrder;
        }
        if(m_state->changeRevisionOnRead)++m_state->draft.rowVersion;
        if(m_state->revokeOnRead)m_state->authorization.bindings.clear();
        return okay(result);
    }
    explicit ForwardingBackend(std::shared_ptr<State> state)
        : m_state(std::move(state)), m_thread(QThread::currentThread())
    {
        ++m_state->factories;
        if (m_thread == m_state->mainThread) m_state->wrongThread = true;
        if (m_state->gate) m_state->gate->acquire();
    }
    ~ForwardingBackend() override
    { if (m_thread != QThread::currentThread()) m_state->wrongThread = true; }
    persistence::DbResult<std::optional<project::Project>> project(QStringView id) override
    {
        QMutexLocker lock(&m_state->mutex);
        return okay(id == m_state->project.projectId ? std::optional{m_state->project} : std::nullopt);
    }
    persistence::DbResult<std::optional<project::ProjectRevision>> revision(QStringView id) override
    {
        QMutexLocker lock(&m_state->mutex);
        if (id == m_state->draft.revisionId) {
            ++m_state->revisionReads;
            if(m_state->revokeOnRevisionRecheck&&m_state->revisionReads>=2)m_state->authorization.bindings.clear();
            return okay(std::optional{m_state->draft});
        }
        if (id == m_state->published.revisionId) return okay(std::optional{m_state->published});
        return okay(std::optional<project::ProjectRevision>{});
    }
    persistence::DbResult<std::optional<project::ForwardingConfigurationRecord>> find(QStringView project, QStringView revision) override
    {
        QMutexLocker lock(&m_state->mutex);
        std::optional<project::ForwardingConfigurationRecord> found;
        if (project == QStringLiteral("project-1") && m_state->configurations.contains(revision.toString()))
            found = m_state->configurations.value(revision.toString());
        if (m_state->revokeOnRead) m_state->authorization.bindings.clear();
        if (m_state->changeRevisionOnRead) ++m_state->draft.rowVersion;
        return okay(found);
    }
    persistence::DbResult<project::ForwardingSaveResult> save(
        const project::ForwardingConfigurationRecord &candidate, quint64 expectedConfiguration,
        quint64 expectedRevision, QStringView operation, QStringView actor,
        std::function<bool()> authorize) override
    {
        if (m_state->delayBeforeCommitMillis) QThread::msleep(m_state->delayBeforeCommitMillis);
        if (m_state->revokeBeforeCommit) {
            QMutexLocker lock(&m_state->mutex);
            m_state->authorization.bindings.clear();
        }
        ++m_state->commitAuthorizationChecks;
        if (!authorize || !authorize()) return error<project::ForwardingSaveResult>(persistence::DbErrorCode::PermissionDenied);
        QMutexLocker lock(&m_state->mutex);
        const auto fingerprint = QCryptographicHash::hash(QJsonDocument(QJsonObject{
            {"project", candidate.projectId}, {"revision", candidate.revisionId}, {"actor", actor.toString()},
            {"configurationVersion", QString::number(expectedConfiguration)}, {"revisionVersion", QString::number(expectedRevision)},
            {"content", QString::fromLatin1(candidate.sha256.toHex())}}).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256);
        const auto receipt = [](const project::ForwardingOperationRecord &record, bool replayed) {
            return project::ForwardingSaveResult{record.projectId, record.revisionId, record.operationId,
                record.configurationRowVersion, record.revisionRowVersion, record.contentSha256, replayed};
        };
        if (m_state->operations.contains(operation.toString())) {
            const auto stored = m_state->operations.value(operation.toString());
            if (stored.actorUserId != actor || stored.requestSha256 != fingerprint)
                return error<project::ForwardingSaveResult>(persistence::DbErrorCode::Conflict);
            return okay(receipt(stored, true));
        }
        if (m_state->failBeforeCommit) return error<project::ForwardingSaveResult>(persistence::DbErrorCode::Unavailable);
        if (candidate.projectId != m_state->project.projectId || candidate.revisionId != m_state->draft.revisionId
            || expectedRevision != m_state->draft.rowVersion
            || expectedConfiguration != m_state->configurations.value(candidate.revisionId).rowVersion)
            return error<project::ForwardingSaveResult>(persistence::DbErrorCode::Conflict);
        ++m_state->saves;
        auto saved = candidate;
        saved.rowVersion = expectedConfiguration + 1;
        m_state->configurations.insert(saved.revisionId, saved);
        ++m_state->draft.rowVersion;
        project::ForwardingOperationRecord record{saved.projectId, saved.revisionId, operation.toString(), actor.toString(),
            fingerprint, saved.sha256, saved.rowVersion, m_state->draft.rowVersion, QDateTime::currentDateTimeUtc()};
        m_state->operations.insert(record.operationId, record);
        if (m_state->revokeAfterCommit) m_state->authorization.bindings.clear();
        if (m_state->unknownCommit) return error<project::ForwardingSaveResult>(persistence::DbErrorCode::CommitResultUnknown);
        return okay(receipt(record, false));
    }
    persistence::DbResult<std::optional<project::ForwardingOperationRecord>> operation(QStringView project, QStringView operation) override
    {
        QMutexLocker lock(&m_state->mutex);
        if (project == QStringLiteral("project-1") && m_state->operations.contains(operation.toString()))
            return okay(std::optional{m_state->operations.value(operation.toString())});
        return okay(std::optional<project::ForwardingOperationRecord>{});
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
    app::ForwardingHttpApi api{auth, policy, [state = state] { return std::make_unique<ForwardingBackend>(state); }};
    Harness() { if (!auth.start()) qFatal("authentication worker failed to start"); }
    ~Harness() { api.stop(); auth.stop(); }
    transport::HttpRequest request(bool save = false, bool published = false)
    {
        transport::HttpRequest result;
        result.method = save ? "PUT" : "GET";
        result.path = published ? "/api/v1/forwarding/published" : "/api/v1/forwarding/draft";
        result.headers.insert("cookie", QString::fromLatin1(app::session_http::kSessionCookieName) + u'=' + state->session.rawToken);
        result.headers.insert("origin", "https://scada.example.com");
        result.headers.insert("x-csrf-token", QString::fromLatin1(app::session_http::csrfToken(state->session.rawToken.toLatin1())));
        result.headers.insert("content-type", "application/json");
        if (!save) result.query = published ? "projectId=project-1" : "projectId=project-1&revisionId=revision-draft";
        return result;
    }
    transport::HttpRequest saveRequest(project::ForwardingConfiguration model = configuration(),
        QString operation = QStringLiteral("operation-1"), QString revision = QStringLiteral("4"), QString current = QStringLiteral("0"))
    {
        auto result = request(true);
        result.body = QJsonDocument(QJsonObject{{"schemaVersion", 1}, {"projectId", "project-1"}, {"revisionId", "revision-draft"},
            {"expectedRevisionRowVersion", revision}, {"expectedConfigurationRowVersion", current}, {"operationId", operation},
            {"configuration", project::forwardingConfigurationToJson(model)}}).toJson(QJsonDocument::Compact);
        return result;
    }
    transport::HttpRequest operationRequest(QString id = QStringLiteral("operation-1"))
    {
        auto result = request();
        result.path = "/api/v1/forwarding/operations";
        result.query = "projectId=project-1&operationId=" + id;
        return result;
    }
    void addConfiguration(QString revision, project::ForwardingConfiguration model)
    {
        project::ForwardingConfigurationRecord record;
        record.projectId = model.projectId;
        record.revisionId = revision;
        record.rowVersion = 1;
        record.configurationJson = project::encodeForwardingConfiguration(model);
        record.sha256 = QCryptographicHash::hash(record.configurationJson, QCryptographicHash::Sha256);
        state->configurations.insert(revision, record);
    }
};

transport::HttpResponse wait(QFuture<transport::HttpResponse> future)
{ future.waitForFinished(); return future.result(); }
QJsonObject json(const transport::HttpResponse &response)
{ return QJsonDocument::fromJson(response.body).object(); }
}  // namespace

class ForwardingHttpApiTest final : public QObject
{
    Q_OBJECT
private slots:
    void runtimeIsPublishedScopedAndReauthorized() {
        Harness h;
        auto config=configuration();config.destinations[0].nodeId="node-1";
        h.addConfiguration("revision-live",config);
        auto request=h.request(false,true);request.path="/api/v1/forwarding/runtime";
        const auto response=wait(h.api.runtime(request));QCOMPARE(response.status,200);
        QCOMPARE(json(response)["revisionId"],QJsonValue("revision-live"));
        const auto nodes=json(response)["nodes"].toArray();QCOMPARE(nodes.size(),1);
        QCOMPARE(nodes[0].toObject()["observation"].toObject()["status"],QJsonValue("unknown"));
        h.state->authorization.bindings={binding({"workspace.ops.enter","point.read"}),binding({"forwarding.read"})};
        QCOMPARE(wait(h.api.runtime(request)).status,403);
        h.state->authorization.bindings={binding({"workspace.ops.enter","point.read","forwarding.read"})};
        QCOMPARE(wait(h.api.runtime(request)).status,200);
        h.state->revokeOnRead=true;
        QCOMPARE(wait(h.api.runtime(request)).status,403);
    }
    void runtimeIncludesPublishedAcquisitionNodesWithoutForwardingDestinations() {
        Harness h;
        project::Channel source;source.projectId="project-1";source.revisionId="revision-live";
        source.channelId="input-1";source.nodeId="node-input";source.role=project::ChannelRole::Acquisition;
        h.state->sourceChannels.append(source);
        auto request=h.request(false,true);request.path="/api/v1/forwarding/runtime";
        app::ForwardingHttpApi observed{h.auth,h.policy,[state=h.state]{return std::make_unique<ForwardingBackend>(state);},
            [](QStringView node,QStringView project,QStringView revision){
                if(node!=u"node-input"||project!=u"project-1"||revision!=u"revision-live")return QJsonObject{{"status","unknown"},{"validForMillis",0},{"runtimeStatistics",QJsonArray{}}};
                return QJsonObject{{"status","current"},{"validForMillis",5000},
                    {"runtimeStatistics",QJsonArray{QJsonObject{{"channelId","input-1"},{"state","running"}}}}};
            }};
        auto response=wait(observed.runtime(request));QCOMPARE(response.status,200);
        auto nodes=json(response)["nodes"].toArray();QCOMPARE(nodes.size(),1);
        QCOMPARE(nodes[0].toObject()["nodeId"],QJsonValue("node-input"));
        QVERIFY(nodes[0].toObject()["outputs"].toArray().isEmpty());
        const auto observation=nodes[0].toObject()["observation"].toObject();
        QCOMPARE(observation["status"],QJsonValue("current"));
        QCOMPARE(observation["runtimeStatistics"].toArray()[0].toObject()["state"],QJsonValue("running"));
        auto config=configuration();config.destinations[0].nodeId="node-output";
        h.addConfiguration("revision-live",config);
        response=wait(h.api.runtime(request));QCOMPARE(response.status,200);
        nodes=json(response)["nodes"].toArray();QCOMPARE(nodes.size(),2);
        QCOMPARE(nodes[0].toObject()["nodeId"],QJsonValue("node-input"));
        QCOMPARE(nodes[1].toObject()["nodeId"],QJsonValue("node-output"));
        QCOMPARE(nodes[1].toObject()["outputs"].toArray().size(),1);
        source.projectId="other-project";source.nodeId="other-node";h.state->sourceChannels.append(source);
        response=wait(h.api.runtime(request));QCOMPARE(json(response)["nodes"].toArray().size(),2);
    }
    void requiresSessionOriginAndCsrfBeforeStorage()
    {
        Harness h;
        auto request = h.request();
        request.headers.remove("cookie");
        QCOMPARE(wait(h.api.draft(request)).status, 401);
        request = h.saveRequest();
        request.headers.insert("origin", "https://attacker.example");
        QCOMPARE(wait(h.api.saveDraft(request)).status, 403);
        request = h.saveRequest();
        request.headers.remove("x-csrf-token");
        QCOMPARE(wait(h.api.saveDraft(request)).status, 403);
        h.state->revoked = true;
        QCOMPARE(wait(h.api.published(h.request(false, true))).status, 401);
        QCOMPARE(h.state->factories.load(), 0);
    }
    void oneBindingMustContainTheWholeOperationAndProjectScope()
    {
        Harness h;
        h.state->authorization.bindings.clear();
        for (const auto &permission : allPermissions()) h.state->authorization.bindings.append(binding({permission}));
        QCOMPARE(wait(h.api.draft(h.request())).status, 403);
        QCOMPARE(wait(h.api.saveDraft(h.saveRequest())).status, 403);
        QCOMPARE(wait(h.api.published(h.request(false, true))).status, 403);
        for (const auto scope : {identity::ScopeType::Station, identity::ScopeType::Area,
             identity::ScopeType::Equipment, identity::ScopeType::Point}) {
            h.state->authorization.bindings = {binding(allPermissions(), scope, "station-1")};
            QCOMPARE(wait(h.api.draft(h.request())).status, 403);
            QCOMPARE(wait(h.api.saveDraft(h.saveRequest())).status, 403);
        }
        h.state->authorization.bindings = {binding(allPermissions(), identity::ScopeType::Project, "other-project")};
        QCOMPARE(wait(h.api.draft(h.request())).status, 403);
        QCOMPARE(h.state->factories.load(), 0);
        QCOMPARE(h.state->saves.load(), 0);
    }
    void workspaceEntryMustCoverTheSameProjectAndBinding()
    {
        Harness h;
        h.state->authorization.bindings = {binding({"forwarding.read", "forwarding.edit", "project.edit", "point.read"})};
        QCOMPARE(wait(h.api.draft(h.request())).status, 403);
        QCOMPARE(wait(h.api.saveDraft(h.saveRequest())).status, 403);
        h.state->authorization.bindings.append(binding({"workspace.engineering.enter"}));
        QCOMPARE(wait(h.api.draft(h.request())).status, 403);
        h.state->authorization.bindings = {binding({"workspace.ops.enter", "forwarding.read", "point.read"})};
        QCOMPARE(wait(h.api.published(h.request(false, true))).status, 200);
        QCOMPARE(wait(h.api.draft(h.request())).status, 403);
        QCOMPARE(h.state->factories.load(), 1);
    }
    void sourcePickerIsReadOnlyScopedPagedAndReauthorized()
    {
        Harness h;
        h.state->authorization.bindings={binding({"workspace.engineering.enter","forwarding.read","project.edit","point.read"})};
        project::Channel channel;channel.channelId="channel-1";channel.nodeId="node-1";channel.protocolId="iec104";channel.enabled=true;
        channel.iec104Client=project::Iec104ClientSettings{};h.state->sourceChannels={channel};
        for(int i=0;i<3;++i){project::LogicalPoint point;point.pointId=QStringLiteral("point-%1").arg(i);point.name=QStringLiteral("位置%1").arg(i);
            point.iec104Inputs={{QStringLiteral("input-%1").arg(i),channel.channelId,quint32(100+i),30,true}};h.state->sourcePoints.append(point);}
        auto request=h.request();request.path="/api/v1/forwarding/sources";request.query+="&limit=1&nodeId=node-1";
        auto response=wait(h.api.sources(request));QCOMPARE(response.status,200);
        QCOMPARE(h.state->sourceLimit,2);
        auto body=json(response);QCOMPARE(body.value("points").toArray().size(),1);QCOMPARE(body.value("nextAfterPointId").toString(),QStringLiteral("point-0"));
        QCOMPARE(body.value("nodes").toArray().first().toObject().value("nodeId").toString(),QStringLiteral("node-1"));
        QVERIFY(!response.body.contains("remoteAddress"));QCOMPARE(h.state->saves.load(),0);
        request.query+="&afterPointId=point-0&q=位置2";response=wait(h.api.sources(request));QCOMPARE(response.status,200);
        QCOMPARE(json(response).value("points").toArray().first().toObject().value("pointId").toString(),QStringLiteral("point-2"));
        QCOMPARE(json(response).value("nextAfterPointId").toString(),QString{});
        h.state->revokeOnRead=true;QCOMPARE(wait(h.api.sources(request)).status,403);
        h.state->authorization.bindings={binding(allPermissions())};h.state->revokeOnRead=false;
        // A full forwarding page (128) is widened by one lookahead row and must
        // stay within the repository request bound.
        request=h.request();request.path="/api/v1/forwarding/sources";request.query+="&limit=128&nodeId=node-1";
        QCOMPARE(wait(h.api.sources(request)).status,200);QCOMPARE(h.state->sourceLimit,129);
        request.query+="&approved=true";QCOMPARE(wait(h.api.sources(request)).status,400);
    }
    void numberedSourcesDirectLastFilterSelectedAndReauthorization()
    {
        Harness h;h.state->authorization.bindings={binding(allPermissions())};
        project::Channel channel;channel.channelId="channel-1";channel.nodeId="node-1";channel.protocolId="iec104";channel.enabled=true;channel.iec104Client=project::Iec104ClientSettings{};h.state->sourceChannels={channel};
        for(int i=1;i<=123;++i){project::LogicalPoint point;point.pointId=QStringLiteral("point-%1").arg(i,3,10,QChar('0'));point.name=QStringLiteral("位置%1").arg(i);point.iec104Inputs={{QStringLiteral("input-%1").arg(i),channel.channelId,quint32(i),30,true}};h.state->sourcePoints.append(point);}
        auto request=h.request(true);request.method="POST";request.path="/api/v1/forwarding/sources/page";
        QJsonObject input{{"schemaVersion",1},{"projectId","project-1"},{"revisionId","revision-draft"},{"expectedRevisionRowVersion","4"},{"pageNumber","last"},{"pageSize",10},{"nodeId","node-1"},{"channelId",""},{"pointType",""},{"q",""},{"acquiredOnly",true}};
        auto run=[&](){request.body=QJsonDocument(input).toJson(QJsonDocument::Compact);return wait(h.api.sourcePage(request));};
        auto response=run();QCOMPARE(response.status,200);auto body=json(response);QCOMPARE(body.value("totalCount").toInt(),123);QCOMPARE(body.value("pageNumber").toInt(),13);QCOMPARE(body.value("points").toArray().size(),3);QCOMPARE(body.value("channels").toArray().first().toObject().value("name").toString(),QStringLiteral("测试采集通道"));QCOMPARE(h.state->sourceLimit,10);QCOMPARE(h.state->saves.load(),0);
        input["includeOriginalOrder"]=true;QCOMPARE(run().status,400);
        input["pageNumber"]=1;input["channelId"]="channel-1";
        h.state->originalOrder=QJsonArray{QJsonObject{{"pointId","point-001"},{"fileId","file-1"},{"fileName","points.csv"},{"sourceSheet",""},{"sourceSheetOrder",1},{"sourceOrder",1},{"sourceRow",2}}};
        response=run();QCOMPARE(response.status,200);QCOMPARE(json(response)["originalOrder"].toArray(),h.state->originalOrder);
        input["pointType"]="single_point";QCOMPARE(run().status,400);input["pointType"]="";
        input.remove("includeOriginalOrder");input["pageNumber"]="last";input["channelId"]="";
        input["q"]="位置12";response=run();QCOMPARE(response.status,200);QCOMPARE(json(response).value("totalCount").toInt(),5);
        input["selectedPointIds"]=QJsonArray{"point-001","point-123"};input["searchSelectionIndexes"]=QJsonArray{0};response=run();QCOMPARE(response.status,200);QCOMPARE(json(response).value("totalCount").toInt(),2);
        input["selectedPointIds"]=QJsonArray{"point-001","point-001","point-123"};response=run();QCOMPARE(response.status,200);QCOMPARE(json(response).value("totalCount").toInt(),2);QCOMPARE(json(response).value("points").toArray()[1].toObject().value("selectionIndex").toInt(),2);
        input["selectedPointIds"]=QJsonArray{};input["searchSelectionIndexes"]=QJsonArray{};response=run();QCOMPARE(response.status,200);QCOMPARE(json(response).value("totalCount").toInt(),0);QCOMPARE(json(response).value("pageNumber").toInt(),1);
        input["pageSize"]=128;QCOMPARE(run().status,400);input["pageSize"]=10;
        input["searchSelectionIndexes"]=QJsonArray{99};QCOMPARE(run().status,400);input["searchSelectionIndexes"]=QJsonArray{};
        input["expectedRevisionRowVersion"]="3";QCOMPARE(run().status,409);input["expectedRevisionRowVersion"]="4";
        h.state->revokeOnRead=true;QCOMPARE(run().status,403);h.state->revokeOnRead=false;h.state->authorization.bindings={binding(allPermissions())};h.state->changeRevisionOnRead=true;QCOMPARE(run().status,409);h.state->changeRevisionOnRead=false;input["expectedRevisionRowVersion"]="5";
        request.headers.remove("x-csrf-token");QCOMPARE(run().status,403);QCOMPARE(h.state->saves.load(),0);
    }
    void oldEmptyConfigurationAndPublishedReadStaySeparate()
    {
        Harness h;
        auto response = wait(h.api.draft(h.request()));
        QCOMPARE(response.status, 200);
        QCOMPARE(json(response).value("configurationRowVersion").toString(), QStringLiteral("0"));
        QVERIFY(json(response).value("configuration").toObject().value("destinations").toArray().isEmpty());
        h.addConfiguration("revision-live", configuration(QStringLiteral("运行去向")));
        h.addConfiguration("revision-draft", configuration(QStringLiteral("草稿去向")));
        response = wait(h.api.published(h.request(false, true)));
        QCOMPARE(response.status, 200);
        QCOMPARE(json(response).value("revisionId").toString(), QStringLiteral("revision-live"));
        QVERIFY(response.body.contains(QStringLiteral("运行去向").toUtf8()));
        QVERIFY(!response.body.contains(QStringLiteral("草稿去向").toUtf8()));
        auto request = h.request(false, true);
        request.query += "&revisionId=revision-draft";
        QCOMPARE(wait(h.api.published(request)).status, 400);
        request = h.request();
        request.query = "projectId=project-1&revisionId=revision-live";
        QCOMPARE(wait(h.api.draft(request)).status, 409);
        h.state->draft.basedOnRevisionId = "old-live";
        QCOMPARE(wait(h.api.draft(h.request())).status, 409);
    }
    void largeSaveCanFinishPastNormalBudgetAndStillRechecksAuthorization()
    {
        auto model=configuration();model.mappings.reserve(40001);
        for(int i=0;i<40001;++i) { project::ForwardingMapping m;m.mappingId=QStringLiteral("map-%1").arg(i);m.sourcePointId=QStringLiteral("point-%1").arg(i);m.destinationId=model.destinations[0].destinationId;m.iec104Address=project::ForwardingIec104Address{quint32(i+1),30};model.mappings.append(m); }
        QVERIFY(project::forwardingLargeCapacityConfiguration(model));
        auto smaller=model;smaller.mappings.removeLast();QCOMPARE(project::forwardingBudgetMillis(smaller),project::NormalForwardingBudgetMillis);
        QCOMPARE(project::forwardingBudgetMillis(model),project::LargeForwardingBudgetMillis);
        Harness h;h.state->delayBeforeCommitMillis=21000;
        const auto response=wait(h.api.saveDraft(h.saveRequest(model)));
        QCOMPARE(response.status,200);QCOMPARE(h.state->saves.load(),1);QCOMPARE(h.state->commitAuthorizationChecks.load(),1);
        Harness revoked;revoked.state->revokeBeforeCommit=true;
        QCOMPARE(wait(revoked.api.saveDraft(revoked.saveRequest(model))).status,403);
        QCOMPARE(revoked.state->saves.load(),0);QCOMPARE(revoked.state->commitAuthorizationChecks.load(),1);
        Harness after;after.state->revokeAfterCommit=true;
        const auto unknown=wait(after.api.saveDraft(after.saveRequest(model)));
        QCOMPARE(unknown.status,503);QVERIFY(unknown.body.contains("FORWARDING_SAVE_RESULT_UNKNOWN"));QCOMPARE(after.state->saves.load(),1);
    }
    void saveReturnsDurableReceiptAndReplaysOldResultAfterNewerSaves()
    {
        Harness h;
        const auto request = h.saveRequest();
        auto response = wait(h.api.saveDraft(request));
        QCOMPARE(response.status, 200);
        QCOMPARE(json(response).value("configurationRowVersion").toString(), QStringLiteral("1"));
        QCOMPARE(json(response).value("revisionRowVersion").toString(), QStringLiteral("5"));
        QVERIFY(!json(response).value("replayed").toBool());
        QVERIFY(!json(response).contains("configuration"));
        response = wait(h.api.saveDraft(h.saveRequest(configuration(QStringLiteral("新草稿")), "operation-2", "5", "1")));
        QCOMPARE(response.status, 200);
        response = wait(h.api.saveDraft(request));
        QCOMPARE(response.status, 200);
        QVERIFY(json(response).value("replayed").toBool());
        QCOMPARE(json(response).value("configurationRowVersion").toString(), QStringLiteral("1"));
        QCOMPARE(json(response).value("revisionRowVersion").toString(), QStringLiteral("5"));
        QCOMPARE(h.state->saves.load(), 2);
        QCOMPARE(h.state->project.activeRevisionId, QStringLiteral("revision-live"));
        QCOMPARE(wait(h.api.saveDraft(h.saveRequest(configuration(QStringLiteral("偷换内容"))))).status, 409);
        QCOMPARE(wait(h.api.saveDraft(h.saveRequest(configuration(), "operation-3"))).status, 409);
        QVERIFY(!h.state->wrongThread.load());
    }
    void commitRechecksCurrentAuthorizationAndReadRechecksBeforeResponse()
    {
        Harness h;
        h.state->revokeBeforeCommit = true;
        QCOMPARE(wait(h.api.saveDraft(h.saveRequest())).status, 403);
        QCOMPARE(h.state->saves.load(), 0);
        QCOMPARE(h.state->commitAuthorizationChecks.load(), 1);
        QVERIFY(h.state->configurations.isEmpty());
        QVERIFY(h.state->operations.isEmpty());
        h.state->authorization.bindings = {binding(allPermissions())};
        h.state->revokeBeforeCommit = false;
        h.state->revokeOnRead = true;
        QCOMPARE(wait(h.api.draft(h.request())).status, 403);
        h.state->authorization.bindings = {binding(allPermissions())};
        h.state->revokeOnRead = false;
        h.state->changeRevisionOnRead = true;
        QCOMPARE(wait(h.api.draft(h.request())).status, 409);
    }
    void operationRequiresCurrentWritePermissionAndOriginalActor()
    {
        Harness h;
        QCOMPARE(wait(h.api.operation(h.operationRequest())).status, 404);
        QCOMPARE(wait(h.api.saveDraft(h.saveRequest())).status, 200);
        auto response = wait(h.api.operation(h.operationRequest()));
        QCOMPARE(response.status, 200);
        QCOMPARE(json(response).value("operationId").toString(), QStringLiteral("operation-1"));
        QVERIFY(!response.body.contains("user-1"));
        h.state->operations["operation-1"].actorUserId = "other-user";
        QCOMPARE(wait(h.api.operation(h.operationRequest())).status, 403);
        h.state->operations["operation-1"].actorUserId = "user-1";
        h.state->authorization.bindings = {binding({"forwarding.read", "point.read"})};
        QCOMPARE(wait(h.api.operation(h.operationRequest())).status, 403);
    }
    void authorizationLostAfterCommitPreservesUnknownReceiptForLaterVerification()
    {
        Harness h;
        h.state->revokeAfterCommit = true;
        const auto response = wait(h.api.saveDraft(h.saveRequest()));
        QCOMPARE(response.status, 503);
        QVERIFY(response.body.contains("FORWARDING_SAVE_RESULT_UNKNOWN"));
        QVERIFY(!response.body.contains("contentSha256"));
        QVERIFY(!response.body.contains("configurationRowVersion"));
        QCOMPARE(h.state->commitAuthorizationChecks.load(), 1);
        QCOMPARE(h.state->saves.load(), 1);
        QCOMPARE(h.state->operations.size(), 1);
        QCOMPARE(h.state->draft.rowVersion, quint64(5));
        QCOMPARE(wait(h.api.operation(h.operationRequest())).status, 403);
        h.state->authorization.bindings = {binding(allPermissions())};
        const auto verified = wait(h.api.operation(h.operationRequest()));
        QCOMPARE(verified.status, 200);
        QCOMPARE(json(verified).value("operationId").toString(), QStringLiteral("operation-1"));
        QCOMPARE(json(verified).value("configurationRowVersion").toString(), QStringLiteral("1"));
        QCOMPARE(h.state->saves.load(), 1);
    }
    void unknownCommitIsQueryableAndNeverLeaksInternalError()
    {
        Harness h;
        h.state->unknownCommit = true;
        const auto response = wait(h.api.saveDraft(h.saveRequest()));
        QCOMPARE(response.status, 503);
        QVERIFY(response.body.contains("FORWARDING_SAVE_RESULT_UNKNOWN"));
        QVERIFY(!response.body.contains("private SQL"));
        QVERIFY(!response.body.contains("/secret"));
        QCOMPARE(wait(h.api.operation(h.operationRequest())).status, 200);
        QCOMPARE(h.state->saves.load(), 1);
        h.state->unknownCommit = false;
        auto replay = wait(h.api.saveDraft(h.saveRequest()));
        QCOMPARE(replay.status, 200);
        QVERIFY(json(replay).value("replayed").toBool());
        QCOMPARE(h.state->saves.load(), 1);
    }
    void strictRequestsRejectUnknownFieldsDuplicateQueriesAndBudgetOverflow()
    {
        Harness h;
        auto request = h.saveRequest();
        auto body = QJsonDocument::fromJson(request.body).object();
        body["approved"] = true;
        request.body = QJsonDocument(body).toJson(QJsonDocument::Compact);
        QCOMPARE(wait(h.api.saveDraft(request)).status, 400);
        request = h.saveRequest();
        body = QJsonDocument::fromJson(request.body).object();
        body["expectedRevisionRowVersion"] = 4;
        request.body = QJsonDocument(body).toJson(QJsonDocument::Compact);
        QCOMPARE(wait(h.api.saveDraft(request)).status, 400);
        for (const auto &field : {"expectedRevisionRowVersion", "expectedConfigurationRowVersion"}) {
            request = h.saveRequest();
            body = QJsonDocument::fromJson(request.body).object();
            body[field] = body[field].toString() + QLatin1Char('\n');
            request.body = QJsonDocument(body).toJson(QJsonDocument::Compact);
            QCOMPARE(wait(h.api.saveDraft(request)).status, 400);
        }
        request = h.saveRequest();
        request.body.append(QByteArray(app::ForwardingHttpApi::MaximumBodyBytes, ' '));
        QCOMPARE(wait(h.api.saveDraft(request)).status, 400);
        request = h.request();
        request.query += "&projectId=project-1";
        QCOMPARE(wait(h.api.draft(request)).status, 400);
        request = h.request();
        request.query += "&trustedStation=station-1";
        QCOMPARE(wait(h.api.draft(request)).status, 400);
        QCOMPARE(h.state->factories.load(), 0);
    }
    void rcdInspectRequiresProjectEditAndRechecksAuthorization() {
        Harness h;
        QByteArray rcd="<!Entity=RCD>\n<遥信转发信息>\n@\tsn\tyx_no\treference\tdes\talias\ttype\tnegative\ttimeTag\tprivate\n#\t1\t1\tref\tstatus\tNULL\tSinglePoint\tPositive\tfalse\tNULL\n</遥信转发信息>\n";
        auto request=h.request(true);request.method="POST";request.path="/api/v1/forwarding/inspect-rcd";
        request.body=QJsonDocument(QJsonObject{{"schemaVersion",1},{"projectId","project-1"},{"revisionId","revision-draft"},{"contentBase64",QString::fromLatin1(rcd.toBase64())}}).toJson(QJsonDocument::Compact);
        auto noCsrf=request;noCsrf.headers.remove("x-csrf-token");QCOMPARE(wait(h.api.inspectRcd(noCsrf)).status,403);
        auto malformed=request;auto body=QJsonDocument::fromJson(malformed.body).object();body.insert("contentBase64","###");malformed.body=QJsonDocument(body).toJson(QJsonDocument::Compact);QCOMPARE(wait(h.api.inspectRcd(malformed)).status,400);
        malformed=request;body=QJsonDocument::fromJson(malformed.body).object();body.insert("approved",true);malformed.body=QJsonDocument(body).toJson(QJsonDocument::Compact);QCOMPARE(wait(h.api.inspectRcd(malformed)).status,400);
        h.state->authorization.bindings = {binding({"workspace.engineering.enter","forwarding.read","project.edit","point.read"})};
        QCOMPARE(wait(h.api.inspectRcd(request)).status,403);
        h.state->authorization.bindings = {binding(allPermissions())};
#if defined(Q_OS_LINUX)
        auto response=wait(h.api.inspectRcd(request));QCOMPARE(response.status,200);QCOMPARE(json(response).value("revisionRowVersion").toString(),QString("4"));QCOMPARE(json(response).value("rows").toArray().size(),1);QCOMPARE(h.state->saves.load(),0);
        h.state->revisionReads=0;h.state->revokeOnRevisionRecheck=true;
        QCOMPARE(wait(h.api.inspectRcd(request)).status,403);
#else
        QCOMPARE(wait(h.api.inspectRcd(request)).status,503);
#endif
    }
    void boundedQueueRejectsOverflowAndCanResume()
    {
        Harness h;
        QSemaphore gate;
        h.state->gate = &gate;
        QList<QFuture<transport::HttpResponse>> futures;
        for (int i = 0; i < app::ForwardingHttpApi::MaximumInFlight; ++i) futures.append(h.api.draft(h.request()));
        QCOMPARE(wait(h.api.draft(h.request())).status, 503);
        QCOMPARE(h.api.rejectedCount(), quint64(1));
        gate.release(app::ForwardingHttpApi::MaximumInFlight);
        for (const auto &future : futures) QCOMPARE(wait(future).status, 200);
        h.api.stop();
        QCOMPARE(wait(h.api.draft(h.request())).status, 503);
        h.state->gate = nullptr;
        h.api.resume();
        QCOMPARE(wait(h.api.draft(h.request())).status, 200);
        QVERIFY(!h.state->wrongThread.load());
    }
};

int main(int argc,char **argv) {
    QCoreApplication app(argc,argv);
    if(app.arguments()==QStringList{app.arguments().value(0),QStringLiteral("--internal-rcd-inspector")})return powercommscada::app::rcdInspectorMain();
    ForwardingHttpApiTest test;return QTest::qExec(&test,argc,argv);
}
#include "test_forwarding_http_api.moc"
