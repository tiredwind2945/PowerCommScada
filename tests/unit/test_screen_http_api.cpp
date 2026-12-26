#include "powercommscada/app/ScreenWebSocketApi.h"
#include "powercommscada/app/RealtimePointSetHttpApi.h"
#include "powercommscada/transport/IWebSocketPeer.h"
#include "powercommscada/app/ScreenHttpApi.h"
#include "powercommscada/identity/Session.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QMutexLocker>
#include <QSemaphore>
#include <QTest>
#include <QThread>
#include <QUrl>
#include <QUrlQuery>

#include <atomic>
#include <memory>

using namespace powercommscada;
namespace {
template<typename T> persistence::DbResult<T> okay(T value) { return persistence::DbResult<T>::success(std::move(value)); }
template<typename T> persistence::DbResult<T> conflict()
{ return persistence::DbResult<T>::failure({persistence::DbErrorCode::Conflict, {}, {}, false}); }

struct State
{
    QMutex mutex;
    identity::UserAccount user;
    identity::AuthorizationSnapshot authorization;
    identity::IssuedSession session;
    bool revoked = false;
    project::GraphVersionPage graphPage;
    project::ProjectRevision archive;
    std::optional<equipment::EquipmentDirectoryRecord> directory;
    std::optional<project::GraphRestoreRequest> restore;
    quint64 graphCursor = 0;
    int publicationChecks = 0;
    std::optional<persistence::DbError> publicationError;
    bool staleDuringCheck = false;
    bool revokeDuringCheck = false;
    bool revokeAfterList = false;
    bool revokeAfterDirectory = false;
    bool revokeDuringRestore = false;
    bool revokeAfterRestore = false;
    bool staleProjectDuringRead = false;
    bool staleDraftDuringRead = false;
    bool staleRestoreReceipt = false;
    std::optional<screens::ScreenBatchOperation> operation;
    identity::audit::AuditContext batchAudit;
    bool revokeAfterBatch = false;
    bool pointExists = true;
    bool revokeDuringBinding = false;
    bool revokeDuringNodes = false;
    bool conflictOnSave = false;
    bool unknownCommit = false;
    bool ignorePointSearch = false;
    QString lastPointSearch;
    project::Project project;
    project::ProjectRevision draft;
    project::ProjectRevision published;
    QHash<QString, screens::ScreenSceneRecord> records;
    QList<project::LogicalPoint> points;
    QMap<QString, project::SelectedHistoryPoint> historySelected;
    QMap<QString, QStringList> historyReferences;
    QMap<QString, project::LogicalPointType> historyReferenceTypes;
    QMap<QString, QString> historySelectedNames;
    std::atomic<int> historySaves{0};
    std::atomic<int> factories{0};
    std::atomic<int> saves{0};
    std::atomic<int> authentications{0};
    std::atomic<int> nodeReads{0};
    std::atomic<int> pointListReads{0};
    std::atomic<int> pointSearchReads{0};
    std::atomic<bool> wrongThread{false};
    QThread *mainThread = QThread::currentThread();
    QSemaphore *gate = nullptr;
};

identity::RoleBinding binding(QString permission, identity::ScopeType scope, QString scopeId)
{
    identity::RoleBinding result;
    result.subjectId = QStringLiteral("user-1");
    result.roleId = QStringLiteral("role-1");
    result.projectId = QStringLiteral("project-1");
    result.scopeType = scope;
    result.scopeId = std::move(scopeId);
    result.permissions.insert(std::move(permission));
    return result;
}

QJsonObject element(QString pointId = {})
{
    QJsonObject result{{"id", "element-1"}, {"kind", "value"}, {"x", 10}, {"y", 20},
        {"width", 80}, {"height", 40}, {"rotation", 0}, {"layer", 0}, {"templateVersion", 1},
        {"stroke", "#ffffff"}, {"fill", "none"}, {"strokeWidth", 1}, {"text", "电压"}};
    if (!pointId.isEmpty()) result.insert("binding", QJsonObject{{"pointId", pointId}, {"nodeId", "node-1"},
        {"property", "value"}, {"unit", "kV"}, {"decimals", 2}, {"states", QJsonArray{}}});
    return result;
}

QJsonObject scene(QString id = QStringLiteral("screen-1"), QString point = {})
{
    return {{"schemaVersion", 1}, {"projectId", "project-1"}, {"screenId", id}, {"name", "主接线图"},
        {"width", 1280}, {"height", 720}, {"background", "#17212b"}, {"gridSize", 10},
        {"elements", QJsonArray{element(point)}}, {"resources", QJsonArray{}}};
}
QJsonArray drawingLayers()
{
    return {QJsonObject{{"id", "base"}, {"name", "默认层"}, {"locked", false}, {"hidden", false}},
            QJsonObject{{"id", "status"}, {"name", "设备状态"}, {"locked", true}, {"hidden", true}}};
}

identity::RoleBinding wiringGrant()
{
    auto grant = binding("screen.edit",identity::ScopeType::Project,"project-1");
    grant.permissions.unite({"equipment.read","equipment.edit","project.edit","project.structure.edit","point.read","point.edit"});
    return grant;
}

QJsonObject graphRequestBody()
{
    return {{"schemaVersion",1},{"projectId","project-1"},{"revisionId","restored"},
        {"sourceRevisionId","revision-history"},{"expectedActiveRevisionId","revision-live"},
        {"expectedSourceRowVersion","3"},{"expectedProjectRowVersion","5"},{"changeNote"," 历史图模 "}};
}

QJsonObject jointBody()
{
    const QJsonObject wiring{{"schemaVersion",1},{"devices",QJsonArray{}},{"nodes",QJsonArray{}}};
    const QJsonObject directory{{"schemaVersion",1},{"projectId","project-1"},{"stations",QJsonArray{}},
        {"areas",QJsonArray{}},{"equipment",QJsonArray{}},{"primaryWiring",wiring}};
    const QJsonObject update{{"schemaVersion",1},{"expectedDirectoryRowVersion","2"},{"directory",directory}};
    return {{"schemaVersion",1},{"projectId","project-1"},{"revisionId","revision-draft"},
        {"operationId","joint-1"},{"expectedRevisionRowVersion","4"},{"wiringUpdate",update},
        {"screens",QJsonArray{QJsonObject{{"scene",scene("a","point-1")},{"expectedScreenRowVersion","1"}}}}};
}

screens::ScreenSceneRecord record(QString revisionId, const QJsonObject &payload)
{
    screens::ScreenSceneRecord result;
    result.projectId = QStringLiteral("project-1");
    result.revisionId = std::move(revisionId);
    result.screenId = payload.value("screenId").toString();
    result.rowVersion = 1;
    result.sceneJson = QJsonDocument(payload).toJson(QJsonDocument::Compact);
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

class ScreenBackend final : public app::IScreenHttpBackend
{
public:
    explicit ScreenBackend(std::shared_ptr<State> state) : m_state(std::move(state)), m_thread(QThread::currentThread())
    {
        ++m_state->factories;
        if (m_thread == m_state->mainThread) m_state->wrongThread = true;
        if (m_state->gate) m_state->gate->acquire();
    }
    ~ScreenBackend() override { if (m_thread != QThread::currentThread()) m_state->wrongThread = true; }
    persistence::DbResult<project::GraphVersionPage> graphVersions(QStringView, quint64 before) override
    {
        QMutexLocker lock(&m_state->mutex);
        m_state->graphCursor=before;
        if (m_state->revokeAfterList) m_state->authorization.bindings.clear();
        return okay(m_state->graphPage);
    }
    persistence::DbResult<std::optional<project::ProjectRevision>> graphVersion(QStringView, QStringView id) override
    {
        if (id == m_state->archive.revisionId) return okay(std::optional{m_state->archive});
        return revision(id);
    }
    persistence::DbResult<std::optional<equipment::EquipmentDirectoryRecord>> graphDirectory(QStringView, QStringView) override
    {
        QMutexLocker lock(&m_state->mutex);
        if (m_state->staleProjectDuringRead) ++m_state->project.rowVersion;
        if (m_state->staleDraftDuringRead) ++m_state->draft.rowVersion;
        if (m_state->revokeAfterDirectory) {
            ++m_state->authorization.authzVersion;
            ++m_state->user.authzVersion;
        }
        return okay(m_state->directory);
    }
    persistence::DbResult<void> checkGraphPublication(QStringView projectId, QStringView revisionId,
                                                     quint64 expectedRevisionRowVersion) override
    {
        QMutexLocker lock(&m_state->mutex);
        ++m_state->publicationChecks;
        if (projectId != m_state->project.projectId || revisionId != m_state->draft.revisionId
            || expectedRevisionRowVersion != m_state->draft.rowVersion) return conflict<void>();
        if (m_state->staleDuringCheck) ++m_state->draft.rowVersion;
        if (m_state->revokeDuringCheck) m_state->authorization.bindings.clear();
        if (m_state->publicationError) return persistence::DbResult<void>::failure(*m_state->publicationError);
        return persistence::DbResult<void>::success();
    }
    persistence::DbResult<project::ProjectRevision> restoreGraphVersion(
        const project::GraphRestoreRequest &request, std::function<bool()> authorize) override
    {
        using Result=persistence::DbResult<project::ProjectRevision>;
        if (m_state->revokeDuringRestore) {
            QMutexLocker lock(&m_state->mutex);
            m_state->authorization.bindings.clear();
        }
        if (!authorize || !authorize()) return Result::failure({persistence::DbErrorCode::PermissionDenied,{},{},false});
        QMutexLocker lock(&m_state->mutex);
        if (m_state->conflictOnSave) return conflict<project::ProjectRevision>();
        m_state->restore=request;
        if (m_state->unknownCommit) return Result::failure({persistence::DbErrorCode::CommitResultUnknown,{},{},false});
        auto draft=m_state->draft;
        draft.revisionId=request.revisionId;
        draft.changeNote=request.changeNote;
        draft.revisionNumber=4;
        draft.rowVersion=1;
        if (m_state->staleRestoreReceipt) draft.status=project::ProjectRevisionStatus::Published;
        if (m_state->revokeAfterRestore) m_state->authorization.bindings.clear();
        ++m_state->project.rowVersion;
        return okay(draft);
    }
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
    persistence::DbResult<QList<screens::ScreenSceneRecord>> list(QStringView projectId, QStringView revisionId) override
    {
        QMutexLocker lock(&m_state->mutex);
        QList<screens::ScreenSceneRecord> rows;
        for (const auto &record : m_state->records)
            if (record.projectId == projectId && record.revisionId == revisionId) rows.append(record);
        return okay(std::move(rows));
    }
    persistence::DbResult<std::optional<screens::ScreenSceneRecord>> find(QStringView projectId, QStringView revisionId, QStringView screenId) override
    {
        QMutexLocker lock(&m_state->mutex);
        for (const auto &record : m_state->records)
            if (record.projectId == projectId && record.revisionId == revisionId && record.screenId == screenId)
                return okay(std::optional{record});
        return okay(std::optional<screens::ScreenSceneRecord>{});
    }
    persistence::DbResult<screens::ScreenSaveResult> save(const screens::ScreenSceneRecord &candidate, quint64 expectedScreen, quint64 expectedRevision, std::function<bool()> authorize = {}) override
    {
        if(authorize&&!authorize())return persistence::DbResult<screens::ScreenSaveResult>::failure({persistence::DbErrorCode::PermissionDenied,{},{},false});
        QMutexLocker lock(&m_state->mutex);
        if (m_state->conflictOnSave || expectedRevision != m_state->draft.rowVersion) return conflict<screens::ScreenSaveResult>();
        if (m_state->unknownCommit) return persistence::DbResult<screens::ScreenSaveResult>::failure(
            {persistence::DbErrorCode::CommitResultUnknown, QStringLiteral("sensitive SQL path"), {}, false});
        const auto key = candidate.revisionId + u'/' + candidate.screenId;
        if (m_state->records.value(key).rowVersion != expectedScreen && m_state->records.contains(key))
            return conflict<screens::ScreenSaveResult>();
        if (!m_state->records.contains(key) && expectedScreen != 0) return conflict<screens::ScreenSaveResult>();
        ++m_state->saves;
        auto saved = candidate;
        saved.rowVersion = expectedScreen + 1;
        m_state->records.insert(key, saved);
        ++m_state->draft.rowVersion;
        return okay(screens::ScreenSaveResult{saved, m_state->draft.rowVersion});
    }
    persistence::DbResult<screens::ScreenBatchOperation> saveBatch(const screens::ScreenBatchRequest &r,std::function<bool()> authorize) override {
        if(authorize&&!authorize())return persistence::DbResult<screens::ScreenBatchOperation>::failure({persistence::DbErrorCode::PermissionDenied,{},{},false});
        QMutexLocker lock(&m_state->mutex);QJsonArray results;
        m_state->batchAudit = r.auditContext;
        if (m_state->operation && m_state->operation->result.value("operationId")==r.operationId
            && !r.wiringUpdate.isEmpty()) return okay(*m_state->operation);
        for(const auto &entry:r.screens)results.append(QJsonObject{{"screenId",entry.screen.screenId},{"rowVersion",QString::number(entry.expectedRowVersion+1)}});
        QJsonObject result{{"schemaVersion",1},{"projectId",r.projectId},{"revisionId",r.revisionId},
            {"operationId",r.operationId},{"revisionRowVersion","6"},{"screens",results}};
        if (r.wiringUpdate.contains("directory")) {
            result["directoryRowVersion"]="3";
            result["wiringBefore"]=QJsonObject{{"schemaVersion",1},{"directory",r.wiringUpdate.value("directory")},
                {"screens",QJsonArray{scene("a","private-point")}}};
            if (r.wiringUpdate.contains("createScreens")) {
                result["createdScreens"]=true;
                result["wiringBefore"]=QJsonObject{{"schemaVersion",1},{"directory",r.wiringUpdate.value("directory")},
                    {"screens",QJsonArray{QJsonValue::Null}}};
            }
        } else if (r.wiringUpdate.contains("rollbackOf")) {
            result["revisionRowVersion"]="8";
            result["directoryRowVersion"]="4";
            result["screens"]=QJsonArray{QJsonObject{{"screenId","a"},{"rowVersion","3"}}};
            result["rollbackOf"]=r.wiringUpdate.value("rollbackOf");
            if (m_state->operation && m_state->operation->result.contains("createdScreens")) {
                result["createdScreens"]=true;
                result["screens"]=QJsonArray{QJsonObject{{"screenId","a"},{"rowVersion","0"}}};
            }
        }
        ++m_state->saves;
        m_state->operation=screens::ScreenBatchOperation{r.actorUserId,QString(64,'a'),result};
        if (m_state->revokeAfterBatch) m_state->authorization.bindings.clear();
        return okay(*m_state->operation);
    }
    persistence::DbResult<std::optional<screens::ScreenBatchOperation>> batchOperation(QStringView,QStringView) override {QMutexLocker lock(&m_state->mutex);return okay(m_state->operation);}
    persistence::DbResult<project::HistorySelectionPreview> historySelection(QStringView projectId, QStringView revisionId) override {
        QMutexLocker lock(&m_state->mutex);
        return okay(project::HistorySelectionPreview{projectId.toString(),revisionId.toString(),m_state->draft.rowVersion,
            m_state->historySelected,m_state->historyReferences,m_state->historyReferenceTypes,m_state->historySelectedNames});
    }
    persistence::DbResult<project::EngineeringWriteResult> saveHistorySelection(QStringView projectId, QStringView revisionId, quint64 version,
        const QMap<QString,std::optional<history::HistoryRecordPolicy>> &changes, const project::EngineeringWriteContext &context) override {
        if (m_state->revokeDuringBinding) {QMutexLocker lock(&m_state->mutex);m_state->authorization.bindings.clear();}
        if (!context.authorize()) return persistence::DbResult<project::EngineeringWriteResult>::failure({persistence::DbErrorCode::PermissionDenied,{},{},false});
        QMutexLocker lock(&m_state->mutex);
        if (m_state->unknownCommit) return persistence::DbResult<project::EngineeringWriteResult>::failure({persistence::DbErrorCode::CommitResultUnknown,{},{},false});
        if (version != m_state->draft.rowVersion) return conflict<project::EngineeringWriteResult>();
        for (auto it=changes.cbegin();it!=changes.cend();++it) {
            if (it.value()) {m_state->historySelected.insert(it.key(),{*it.value(),m_state->historyReferences.value(it.key()),true});m_state->historySelectedNames.insert(it.key(),it.key());}
            else {m_state->historySelected.remove(it.key());m_state->historySelectedNames.remove(it.key());}
        }
        ++m_state->historySaves; ++m_state->draft.rowVersion;
        project::EngineeringOperationRecord op{projectId.toString(),revisionId.toString(),context.operationId,context.actorUserId,
            "historySelect",QByteArray(64,'a'),1,m_state->draft.rowVersion,QDateTime::currentDateTimeUtc()};
        return okay(project::EngineeringWriteResult{op,false});
    }
    persistence::DbResult<bool> containsPoint(QStringView, QStringView, const screens::ScreenPointReference &reference) override
    {
        QMutexLocker lock(&m_state->mutex);
        if (m_state->revokeDuringBinding) m_state->authorization.bindings.clear();
        return okay(m_state->pointExists && reference.nodeId == QStringLiteral("node-1"));
    }
    persistence::DbResult<std::optional<project::LogicalPoint>> findPoint(QStringView revision, QStringView id) override {
        QMutexLocker lock(&m_state->mutex);
        for(const auto &point:m_state->points) if(point.revisionId==revision&&point.pointId==id) return okay(std::optional{point});
        return okay(std::optional<project::LogicalPoint>{});
    }
    persistence::DbResult<QList<project::LogicalPoint>> listPoints(QStringView revisionId, QStringView after, int limit) override
    {
        ++m_state->pointListReads;
        QMutexLocker lock(&m_state->mutex);
        QList<project::LogicalPoint> rows;
        for (const auto &point : m_state->points) {
            if (point.revisionId == revisionId && point.pointId > after && rows.size() < limit) rows.append(point);
        }
        return okay(std::move(rows));
    }
    persistence::DbResult<QList<project::LogicalPoint>> searchPoints(
        QStringView revisionId, QStringView after, QStringView search, int limit) override
    {
        ++m_state->pointSearchReads;
        QMutexLocker lock(&m_state->mutex);
        m_state->lastPointSearch = search.toString();
        QList<project::LogicalPoint> rows;
        for (const auto &point : m_state->points) {
            if (point.revisionId == revisionId && point.pointId > after && rows.size() < limit
                && (m_state->ignorePointSearch || point.pointId.contains(search, Qt::CaseInsensitive)
                    || point.name.contains(search, Qt::CaseInsensitive))) rows.append(point);
        }
        return okay(std::move(rows));
    }
    persistence::DbResult<QStringList> pointNodes(const project::LogicalPoint &) override
    {
        ++m_state->nodeReads;
        QMutexLocker lock(&m_state->mutex);
        if (m_state->revokeDuringNodes) m_state->authorization.bindings.clear();
        return okay(QStringList{QStringLiteral("node-1")});
    }
private:
    std::shared_ptr<State> m_state;
    QThread *m_thread;
};

std::shared_ptr<State> initialState()
{
    auto state = std::make_shared<State>();
    const auto now = QDateTime::currentDateTimeUtc();
    state->user.userId = QStringLiteral("user-1");
    state->user.username = QStringLiteral("operator");
    state->user.normalizedUsername = QStringLiteral("operator");
    state->user.displayName = QStringLiteral("Operator");
    state->user.authzVersion = 2;
    state->user.rowVersion = 1;
    state->user.createdAtUtc = now.addDays(-1);
    state->user.updatedAtUtc = now;
    state->authorization.authzVersion = 2;
    state->authorization.bindings = {
        binding(QStringLiteral("screen.edit"), identity::ScopeType::Project, QStringLiteral("project-1")),
        binding(QStringLiteral("screen.view"), identity::ScopeType::Project, QStringLiteral("project-1")),
        binding(QStringLiteral("point.read"), identity::ScopeType::Project, QStringLiteral("project-1"))};
    state->session = *identity::SessionTokenService{}.issue(state->user, now);
    state->project.projectId = QStringLiteral("project-1");
    state->project.name = QStringLiteral("工程");
    state->project.status = project::ProjectStatus::Active;
    state->project.activeRevisionId = QStringLiteral("revision-live");
    state->draft.projectId = QStringLiteral("project-1");
    state->draft.revisionId = QStringLiteral("revision-draft");
    state->draft.basedOnRevisionId = QStringLiteral("revision-live");
    state->draft.rowVersion = 4;
    state->published = state->draft;
    state->published.revisionId = QStringLiteral("revision-live");
    state->published.status = project::ProjectRevisionStatus::Published;
    for (const QString pointId : {QStringLiteral("point-1"), QStringLiteral("point-2"), QStringLiteral("point-3")}) {
        project::LogicalPoint point;
        point.projectId = state->project.projectId;
        point.revisionId = state->draft.revisionId;
        point.pointId = pointId;
        point.name = pointId;
        point.unit = QStringLiteral("kV");
        state->points.append(point);
    }
    return state;
}

struct Harness
{
    std::shared_ptr<State> state = initialState();
    identity::BoundedAuthenticationWorker auth{[state = state](QString *) {
        return std::make_unique<IdentityBackend>(state);
    }};
    app::AuthenticationHttpPolicy policy{{QStringLiteral("https://scada.example.com")}};
    app::ScreenHttpApi api;
    Harness(bool graphicalScreens=true) : api(auth, policy, [state = state] { return std::make_unique<ScreenBackend>(state); },graphicalScreens) { if (!auth.start()) qFatal("authentication worker failed to start"); }
    ~Harness() { api.stop(); auth.stop(); }
    transport::HttpRequest request(bool save = false, bool published = false, QString screenId = {})
    {
        transport::HttpRequest request;
        request.method = save ? QStringLiteral("PUT") : QStringLiteral("GET");
        request.path = published ? QStringLiteral("/api/v1/screens/published") : QStringLiteral("/api/v1/screens/draft");
        request.headers.insert(QStringLiteral("cookie"), QString::fromLatin1(app::session_http::kSessionCookieName) + u'=' + state->session.rawToken);
        request.headers.insert(QStringLiteral("origin"), QStringLiteral("https://scada.example.com"));
        request.headers.insert(QStringLiteral("x-csrf-token"), QString::fromLatin1(app::session_http::csrfToken(state->session.rawToken.toLatin1())));
        request.headers.insert(QStringLiteral("content-type"), QStringLiteral("application/json"));
        if (!save) {
            request.query = QStringLiteral("projectId=project-1");
            if (!published) request.query += QStringLiteral("&revisionId=revision-draft");
            if (!screenId.isEmpty()) request.query += QStringLiteral("&screenId=") + screenId;
        }
        return request;
    }
    transport::HttpRequest saveRequest(QJsonObject payload = scene(), QString revisionVersion = QStringLiteral("4"), QString screenVersion = QStringLiteral("0"))
    {
        auto request = this->request(true);
        request.body = QJsonDocument(QJsonObject{{"schemaVersion", 1}, {"projectId", "project-1"},
            {"revisionId", "revision-draft"}, {"expectedRevisionRowVersion", revisionVersion},
            {"expectedScreenRowVersion", screenVersion}, {"scene", payload}}).toJson(QJsonDocument::Compact);
        return request;
    }
    transport::HttpRequest jointRequest(const QJsonObject &body = jointBody())
    {
        auto post = request(true);
        post.method="POST"; post.path="/api/v1/screens/batch";
        post.body=QJsonDocument(body).toJson(QJsonDocument::Compact);
        return post;
    }
    transport::HttpRequest versionsRequest(const QString &revision = {})
    {
        auto read = request();
        read.path="/api/v1/screens/versions";
        read.query="projectId=project-1";
        if (!revision.isEmpty()) read.query+="&revisionId="+revision;
        return read;
    }
    transport::HttpRequest restoreRequest(const QJsonObject &body = graphRequestBody())
    {
        auto post=jointRequest(body);
        post.path="/api/v1/screens/versions";
        return post;
    }
    transport::HttpRequest checkRequest(const QString &revision = QStringLiteral("revision-draft"))
    {
        auto get=versionsRequest(revision);
        get.query+="&checkPublication=true";
        return get;
    }
    void prepareVersions()
    {
        state->authorization.bindings={wiringGrant()};
        state->project.rowVersion=5;
        state->draft.revisionNumber=3;
        state->draft.updatedAtUtc=QDateTime::currentDateTimeUtc();
        state->published.revisionNumber=2;
        state->published.basedOnRevisionId="revision-history";
        state->published.updatedAtUtc=state->draft.updatedAtUtc.addDays(-1);
        state->archive=state->published;
        state->archive.basedOnRevisionId.clear();
        state->archive.revisionId="revision-history";
        state->archive.revisionNumber=1;
        state->archive.rowVersion=3;
        state->archive.updatedAtUtc=state->draft.updatedAtUtc.addDays(-2);
        state->archive.forwardRuntimeModelJson="privateArtifact";
        state->graphPage={5,"revision-live",{state->draft,state->published,state->archive},0};
    }
    void graphDirectory(const QString &revision, const QJsonObject &payload)
    {
        equipment::EquipmentDirectoryRecord record;
        record.projectId="project-1";
        record.revisionId=revision;
        record.rowVersion=2;
        record.directoryJson=QJsonDocument(payload).toJson(QJsonDocument::Compact);
        record.templateApplications={"privateApplications"};
        state->directory=record;
    }
    void addRecord(const QString &revision, const QJsonObject &payload)
    { state->records.insert(revision + u'/' + payload.value("screenId").toString(), record(revision, payload)); }
};

transport::HttpResponse wait(QFuture<transport::HttpResponse> future)
{ future.waitForFinished(); return future.result(); }
QJsonObject json(const transport::HttpResponse &response) { return QJsonDocument::fromJson(response.body).object(); }
class ScreenPeer final : public transport::IWebSocketPeer {
public:
    bool closed=false; qint64 backlog=0;QVector<QByteArray> messages;
    bool sendText(const QByteArray &m)override{messages.append(m);return true;}
    void closeWithText(const QByteArray &m, qint64)override{sendText(m);close();}
    qint64 queuedBytes()const override{return backlog;}
    void close()override{if(closed)return;closed=true;emit disconnected();}
};
} // namespace

class ScreenHttpApiTest final : public QObject
{
    Q_OBJECT
private slots:
    void auxiliaryDisablesEveryGenericGraphicsOperationBeforeOpeningStorage() {
        Harness h(false);
        const auto request=h.request();
        QCOMPARE(wait(h.api.draft(request)).status,404);
        QCOMPARE(wait(h.api.published(request)).status,404);
        QCOMPARE(wait(h.api.saveDraft(h.saveRequest())).status,404);
        QCOMPARE(wait(h.api.pointOptions(request)).status,404);
        QCOMPARE(wait(h.api.batch(request)).status,404);
        QCOMPARE(wait(h.api.versions(h.versionsRequest())).status,404);
        QCOMPARE(wait(h.api.versions(h.restoreRequest())).status,404);
        QCOMPARE(h.state->factories.load(),0);
        Harness central;
        QCOMPARE(wait(central.api.locationDraft(request)).status,404);
    }
    void auxiliaryLocationsUseEquipmentPermissionAndHideGenericScenes() {
        Harness h(false);
        h.state->authorization.bindings={binding("equipment.read",identity::ScopeType::Project,"project-1")};
        auto location=scene("location-1");auto marker=element();marker["equipmentId"]="device-1";
        location["elements"]=QJsonArray{marker};
        h.addRecord("revision-draft",location);h.addRecord("revision-draft",scene());
        h.addRecord("revision-live",location);
        auto list=wait(h.api.locationDraft(h.request()));QCOMPARE(list.status,200);
        QCOMPARE(json(list)["screens"].toArray().size(),1);
        QCOMPARE(wait(h.api.locationDraft(h.request(false,false,"screen-1"))).status,404);
        QCOMPARE(wait(h.api.locationPublished(h.request(false,true,"location-1"))).status,200);
        QCOMPARE(wait(h.api.locationPoints(h.request())).status,403);
        QJsonArray values;
        for (int index = 0; index < 33; ++index) {
            auto value = element(QString("point-%1").arg(index));
            value["id"] = QString("value-%1").arg(index);
            value["equipmentId"] = "device-1";
            values.append(value);
        }
        auto oversized = scene("location-2");
        oversized["elements"] = values;
        h.addRecord("revision-live", oversized);
        QCOMPARE(wait(h.api.locationPublished(h.request(false,true,"location-2"))).status,404);
        h.state->authorization.bindings.clear();
        QCOMPARE(wait(h.api.locationPublished(h.request(false,true,"location-1"))).status,403);
    }
    void auxiliaryLocationRoutesExcludeScenesWithEditorLayers() {
        Harness h(false);
        auto grant = binding("equipment.edit", identity::ScopeType::Project, "project-1");
        grant.permissions.insert("equipment.read");
        h.state->authorization.bindings = {grant};
        auto drawing = scene("layered-location");
        auto marker = element();
        marker["equipmentId"] = "device-1";
        drawing["elements"] = QJsonArray{marker};
        // Even unreferenced editor layers put this drawing outside the fixed location API.
        drawing["drawingLayers"] = drawingLayers();
        h.addRecord("revision-draft", drawing);
        h.addRecord("revision-live", drawing);
        const auto list = wait(h.api.locationDraft(h.request()));
        QCOMPARE(list.status, 200);
        QVERIFY(json(list)["screens"].toArray().isEmpty());
        QCOMPARE(wait(h.api.locationDraft(h.request(false, false, "layered-location"))).status, 404);
        QCOMPARE(wait(h.api.locationPublished(h.request(false, true, "layered-location"))).status, 404);
        QCOMPARE(wait(h.api.saveLocation(h.saveRequest(drawing, "4", "1"))).status, 422);
        QVERIFY(!h.state->saves.load());
    }
    void auxiliaryLocationRoutesExcludeDynamicDisplayPanelsAndElectricalTopology() {
        Harness h(false);
        auto grant = binding("equipment.edit", identity::ScopeType::Project, "project-1");
        grant.permissions.insert("equipment.read");
        h.state->authorization.bindings = {grant};
        auto marker = element();
        marker["equipmentId"] = "device-1";
        auto panel = element();
        panel["id"] = "history";
        panel["kind"] = "rectangle";
        panel["panel"] = QJsonObject{{"type", "history"}, {"minutes", 60}};
        auto dynamic = marker;
        const QJsonObject condition{{"source", "primary"}, {"op", "eq"}, {"value", "on"}};
        dynamic["displayRules"] = QJsonArray{QJsonObject{{"match", "any"}, {"conditions", QJsonArray{condition}},
            {"effect", "hide"}, {"color", "#334455"}, {"text", ""}}};
        auto electrical = marker;
        electrical["kind"] = "junction";
        electrical["electrical"] = QJsonObject{{"role","node"},{"terminal",1},{"voltageV",10000}};
        auto managed = marker;
        managed["modelRef"] = QJsonObject{{"schemaVersion",1},{"role","symbol"},{"baseline","0123456789abcdef"}};
        auto primary = marker;
        primary["kind"] = "breaker";
        primary["primaryRef"] = QJsonObject{{"schemaVersion",1},{"role","device"}};
        for (const auto &elements : {QJsonArray{marker, panel}, QJsonArray{dynamic}, QJsonArray{electrical},
                                     QJsonArray{managed}, QJsonArray{primary}}) {
            const QString id = elements.size() == 2 ? "location-history"
                : elements.first().toObject().contains("primaryRef") ? "location-primary"
                : elements.first().toObject().contains("modelRef") ? "location-model"
                : elements.first().toObject().contains("electrical") ? "location-electrical" : "location-rules";
            auto drawing = scene(id);
            drawing["elements"] = elements;
            h.addRecord("revision-live", drawing);
            h.addRecord("revision-draft", drawing);
            QCOMPARE(wait(h.api.locationPublished(h.request(false, true, id))).status, 404);
            QCOMPARE(wait(h.api.locationDraft(h.request(false, false, id))).status, 404);
            QCOMPARE(wait(h.api.saveLocation(h.saveRequest(drawing, "4", "1"))).status, 422);
        }
        QVERIFY(!h.state->saves.load());
    }
    void publishedPdfLocationListShortensGeneratedNamesWithoutChangingTheScene() {
        Harness h(false);
        h.state->authorization.bindings={binding("equipment.read",identity::ScopeType::Project,"project-1")};
        auto add=[&](const QString &id,const QString &source,const QString &name){
            auto drawing=scene(id);drawing["name"]=name;drawing["elements"]=QJsonArray{};
            drawing["cadBackground"]=QJsonObject{{"schemaVersion",1},{"sourceFileId",id},{"sourceSha256",QString(64,'a')},
                {"sourceName",source},{"stationId","station-1"},{"areaId",""},{"unitsConfirmed",true},
                {"transform",QJsonObject{{"scale",1},{"offsetX",0},{"offsetY",0}}},
                {"plan",QJsonObject{{"schemaVersion",1},{"units","relative"},{"bounds",QJsonArray{0,0,10,10}},
                    {"layers",QJsonArray{QJsonObject{{"name","pdf:wall"},{"count",1}}}},
                    {"segments",QJsonArray{QJsonObject{{"a",QJsonArray{0,0}},{"b",QJsonArray{10,10}},{"layer","pdf:wall"}}}},
                    {"polygons",QJsonArray{}},{"texts",QJsonArray{}},{"warnings",QJsonArray{}}}}};
            h.addRecord("revision-live",drawing);
        };
        const auto ground=QStringLiteral("PW-07_%%p0.000m层智能辅助控制系统平面布置图");
        const auto upper=QStringLiteral("PW-08_4.800m层智能辅助控制系统平面布置图");
        const auto custom=QStringLiteral("用户命名");
        add("location-ground",ground+".pdf",ground);
        add("location-upper",upper+".pdf",upper);
        add("location-custom",ground+".pdf",custom);
        const auto response=wait(h.api.locationPublished(h.request(false,true)));
        QCOMPARE(response.status,200);
        QMap<QString,QString> names;
        for(const auto &value:json(response)["screens"].toArray()) {
            const auto entry=value.toObject();
            names[entry.value("screenId").toString()]=entry.value("name").toString();
        }
        QCOMPARE(names.value("location-ground"),QString("1F"));
        QCOMPARE(names.value("location-upper"),QString("2F"));
        QCOMPARE(names.value("location-custom"),custom);
        const auto detail=wait(h.api.locationPublished(h.request(false,true,"location-upper")));
        QCOMPARE(detail.status,200);
        QCOMPARE(json(detail)["scene"].toObject().value("name").toString(),upper);
        QCOMPARE(h.state->saves.load(),0);
    }
    void auxiliaryLocationSavePreservesGraphicsAndRequiresBothVersions() {
        Harness h(false);
        auto grant=binding("equipment.edit",identity::ScopeType::Project,"project-1");grant.permissions.insert("equipment.read");
        h.state->authorization.bindings={grant};
        auto location=scene("location-1");auto marker=element();marker["equipmentId"]="device-1";
        location["elements"]=QJsonArray{marker};h.addRecord("revision-draft",location);
        auto moved=location;marker["x"]=35;marker["placementStatus"]="manual";moved["elements"]=QJsonArray{marker};
        h.state->authorization.bindings[0].permissions.remove("equipment.read");
        QCOMPARE(wait(h.api.saveLocation(h.saveRequest(moved,"4","1"))).status,403);
        h.state->authorization.bindings[0].permissions.insert("equipment.read");
        auto changed=moved;auto altered=marker;altered["kind"]="breaker";changed["elements"]=QJsonArray{altered};
        QCOMPARE(wait(h.api.saveLocation(h.saveRequest(changed,"4","1"))).status,422);
        changed=moved;changed["background"]="#ffffff";
        QCOMPARE(wait(h.api.saveLocation(h.saveRequest(changed,"4","1"))).status,422);
        QCOMPARE(wait(h.api.saveLocation(h.saveRequest(scene(),"4","0"))).status,422);
        auto noCsrf=h.saveRequest(moved,"4","1");noCsrf.headers.remove("x-csrf-token");
        QCOMPARE(wait(h.api.saveLocation(noCsrf)).status,403);
        QCOMPARE(wait(h.api.saveLocation(h.saveRequest(moved,"3","1"))).status,409);
        QCOMPARE(wait(h.api.saveLocation(h.saveRequest(moved,"4","0"))).status,409);
        QCOMPARE(wait(h.api.saveLocation(h.saveRequest(moved,"4","1"))).status,200);
        QCOMPARE(h.state->saves.load(),1);
    }
    void auxiliaryLocationSaveAcceptsOneCompactManualMarkerPerDevice() {
        Harness h(false);
        auto grant=binding("equipment.edit",identity::ScopeType::Project,"project-1");grant.permissions.insert("equipment.read");
        h.state->authorization.bindings={grant};
        auto location=scene("location-1");auto existing=element();existing["equipmentId"]="device-1";
        location["elements"]=QJsonArray{existing};h.addRecord("revision-draft",location);

        const QJsonObject marker{{"id","element-2"},{"equipmentId","device-2"},{"kind","ellipse"},{"x",45},{"y",60},
            {"width",22},{"height",22},{"rotation",0},{"layer",0},{"templateVersion",1},
            {"stroke","#1768e8"},{"fill","#eaf3ff"},{"strokeWidth",2},{"text",""},{"placementStatus","manual"}};
        auto candidate=location;
        auto invalid=marker;invalid["width"]=23;
        candidate["elements"]=QJsonArray{existing,invalid};
        QCOMPARE(wait(h.api.saveLocation(h.saveRequest(candidate,"4","1"))).status,422);
        invalid=marker;invalid["id"]="element-3";
        candidate["elements"]=QJsonArray{existing,marker,invalid};
        QCOMPARE(wait(h.api.saveLocation(h.saveRequest(candidate,"4","1"))).status,422);
        QCOMPARE(h.state->saves.load(),0);

        auto second=invalid;second["equipmentId"]="device-3";
        candidate["elements"]=QJsonArray{existing,marker,second};
        const auto saved=wait(h.api.saveLocation(h.saveRequest(candidate,"4","1")));
        QCOMPARE(saved.status,200);
        QCOMPARE(json(saved)["revisionRowVersion"].toString(),QString("5"));
        QCOMPARE(json(saved)["rowVersion"].toString(),QString("2"));
        const auto reloaded=wait(h.api.locationDraft(h.request(false,false,"location-1")));
        QCOMPARE(reloaded.status,200);
        QCOMPARE(json(reloaded)["scene"].toObject(),candidate);
        QCOMPARE(h.state->saves.load(),1);
    }
    void auxiliaryHistorySelectionDoesNotRequireGraphicalEditing() {
        Harness h(false);
        auto grant=binding("project.edit",identity::ScopeType::Project,"project-1");grant.permissions.unite({"point.edit","point.read"});
        h.state->authorization.bindings={grant};
        QCOMPARE(wait(h.api.historySelection(h.request())).status,200);
        h.state->authorization.bindings[0].permissions.remove("point.edit");
        QCOMPARE(wait(h.api.historySelection(h.request())).status,403);
    }
    void historySelectionRequiresProjectWideGrantAndExplicitChanges() {
        Harness h;
        h.state->historyReferences.insert("point-1",{"screen-1"});
        h.state->historyReferenceTypes.insert("point-1",project::LogicalPointType::Analog);
        auto query=h.request();
        QCOMPARE(wait(h.api.historySelection(query)).status,403);
        auto limited=binding("screen.edit",identity::ScopeType::Point,"point-1");
        limited.permissions.unite({"project.edit","point.edit","point.read"});
        h.state->authorization.bindings.append(limited);
        QCOMPARE(wait(h.api.historySelection(query)).status,403);
        auto grant=binding("screen.edit",identity::ScopeType::Project,"project-1");
        grant.permissions.unite({"project.edit","point.edit","point.read"});
        h.state->authorization.bindings.append(grant);
        const auto snapshot=wait(h.api.historySelection(query)); QCOMPARE(snapshot.status,200);
        QCOMPARE(json(snapshot)["selected"].toArray().size(),0);
        QCOMPARE(json(snapshot)["screenReferences"].toArray().size(),1);
        QCOMPARE(json(snapshot)["screenReferences"].toArray().first().toObject()["type"].toString(),QString("analog"));
        auto request=h.request(true);
        const auto policy=QJsonDocument::fromJson(project::encodeHistoryRecordPolicy(history::HistoryRecordPolicy{})).object();
        QJsonObject body{{"schemaVersion",1},{"projectId","project-1"},{"revisionId","revision-draft"},
            {"operationId","history-1"},{"expectedRevisionRowVersion","4"},
            {"changes",QJsonArray{QJsonObject{{"pointId","point-1"},{"historyPolicy",policy}}}}};
        request.body=QJsonDocument(body).toJson(QJsonDocument::Compact);
        auto noCsrf=request;noCsrf.headers.remove("x-csrf-token");QCOMPARE(wait(h.api.historySelection(noCsrf)).status,403);
        auto duplicate=body;duplicate["changes"]=QJsonArray{body["changes"].toArray().first(),body["changes"].toArray().first()};
        auto invalid=request;invalid.body=QJsonDocument(duplicate).toJson(QJsonDocument::Compact);QCOMPARE(wait(h.api.historySelection(invalid)).status,400);
        const auto saved=wait(h.api.historySelection(request));QCOMPARE(saved.status,200);
        QCOMPARE(json(saved)["revisionRowVersion"].toString(),QString("5"));QCOMPARE(h.state->historySaves.load(),1);
        const auto selected=wait(h.api.historySelection(query));QCOMPARE(selected.status,200);
        QCOMPARE(json(selected)["selected"].toArray().first().toObject()["pointId"].toString(),QString("point-1"));
        QCOMPARE(wait(h.api.historySelection(request)).status,409);
    }
    void historySelectionAdmitsFiftyThousandPointsOnBothProfiles() {
        for(const auto &scheme:{QStringLiteral("central"),QStringLiteral("auxiliary")}){
            Harness h(scheme==u"central");
            auto grant=binding("screen.edit",identity::ScopeType::Project,"project-1");
            grant.permissions.unite({"project.edit","point.edit","point.read"});
            h.state->authorization.bindings.append(grant);
            QJsonArray changes;
            const auto policy=QJsonDocument::fromJson(project::encodeHistoryRecordPolicy(history::HistoryRecordPolicy{})).object();
            for(int i=0;i<50000;++i){
                const auto id=QStringLiteral("point-%1").arg(i,58,10,QChar('0'));
                h.state->historyReferenceTypes.insert(id,project::LogicalPointType::Analog);
                changes.append(QJsonObject{{"pointId",id},{"historyPolicy",policy}});
            }
            auto request=h.request(true);
            request.body=QJsonDocument(QJsonObject{{"schemaVersion",1},{"projectId","project-1"},
                {"revisionId","revision-draft"},{"operationId","history-50k"},{"expectedRevisionRowVersion","4"},
                {"changes",changes}}).toJson(QJsonDocument::Compact);
            QVERIFY(request.body.size()>4*1024*1024);
            QCOMPARE(wait(h.api.historySelection(request)).status,200);
            const auto read=wait(h.api.historySelection(h.request()));
            QCOMPARE(read.status,200);
            QCOMPARE(json(read)["selected"].toArray().size(),50000);
        }
    }
    void historySelectionRejectsRevokedAuthorizationAndUnknownResult() {
        Harness h;
        auto grant=binding("screen.edit",identity::ScopeType::Project,"project-1");
        grant.permissions.unite({"project.edit","point.edit","point.read"});
        h.state->authorization.bindings.append(grant);
        auto request=h.request(true);
        request.body=QJsonDocument(QJsonObject{{"schemaVersion",1},{"projectId","project-1"},{"revisionId","revision-draft"},
            {"operationId","history-1"},{"expectedRevisionRowVersion","4"},
            {"changes",QJsonArray{QJsonObject{{"pointId","point-1"},{"historyPolicy",QJsonValue(QJsonValue::Null)}}}}}).toJson(QJsonDocument::Compact);
        h.state->unknownCommit=true;
        auto unknown=wait(h.api.historySelection(request));QCOMPARE(unknown.status,503);
        QCOMPARE(json(unknown)["code"].toString(),QString("HISTORY_SELECTION_RESULT_UNKNOWN"));
        h.state->unknownCommit=false;h.state->revokeDuringBinding=true;
        QCOMPARE(wait(h.api.historySelection(request)).status,403);QCOMPARE(h.state->historySaves.load(),0);
    }
    void graphVersionsRequireCompleteSameProjectGrantAtReadAndWrite()
    {
        Harness h;
        h.prepareVersions();
        const auto all=wiringGrant();
        for (const auto &permission : all.permissions) {
            auto reduced=all;
            reduced.permissions.remove(permission);
            h.state->authorization.bindings={reduced,binding(permission,identity::ScopeType::Project,"project-1")};
            QCOMPARE(wait(h.api.versions(h.versionsRequest())).status,403);
            QCOMPARE(wait(h.api.versions(h.versionsRequest("revision-history"))).status,403);
            QCOMPARE(wait(h.api.versions(h.checkRequest())).status,403);
            QCOMPARE(wait(h.api.versions(h.restoreRequest())).status,403);
        }
        auto scoped=all;
        scoped.scopeType=identity::ScopeType::Station;
        scoped.scopeId="station";
        h.state->authorization.bindings={scoped};
        QCOMPARE(wait(h.api.versions(h.versionsRequest())).status,403);
        QCOMPARE(h.state->factories.load(),0);
        h.state->authorization.bindings={all};
        auto csrf=h.restoreRequest(); csrf.headers.remove("x-csrf-token");
        QCOMPARE(wait(h.api.versions(csrf)).status,403);
        auto origin=h.restoreRequest(); origin.headers["origin"]="https://other.example.com";
        QCOMPARE(wait(h.api.versions(origin)).status,403);
        auto anonymous=h.versionsRequest(); anonymous.headers.remove("cookie");
        QCOMPARE(wait(h.api.versions(anonymous)).status,401);
        QCOMPARE(h.state->factories.load(),0);
        h.state->revokeAfterList=true;
        const auto result=wait(h.api.versions(h.versionsRequest()));
        QCOMPARE(result.status,403);
        QVERIFY(!json(result).contains("versions"));
    }

    void graphVersionRequestRejectsUnsupportedFieldsAndNonCanonicalNumbers()
    {
        Harness h;
        h.prepareVersions();
        for (const auto &suffix : QStringList{"&revisionId=", "&revisionId=a&beforeRevisionNumber=2",
                "&beforeRevisionNumber=0","&beforeRevisionNumber=01","&beforeRevisionNumber=-3",
                "&beforeRevisionNumber=18446744073709551616","&projectId=project-1","&revisionId=bad%0A",
                "&screenId=a","&revisionId=history&revisionId=draft","&checkPublication=true",
                "&revisionId=revision-draft&checkPublication=","&revisionId=revision-draft&checkPublication=false",
                "&revisionId=revision-draft&checkPublication=1","&revisionId=revision-draft&checkPublication=TRUE",
                "&revisionId=revision-draft&checkPublication=true&checkPublication=true"}) {
            auto get=h.versionsRequest(); get.query+=suffix;
            QCOMPARE(wait(h.api.versions(get)).status,400);
        }
        auto request=h.restoreRequest(); request.method="PUT";
        QCOMPARE(wait(h.api.versions(request)).status,400);
        request=h.restoreRequest(); request.query="checkPublication=true";
        QCOMPARE(wait(h.api.versions(request)).status,400);
        request=h.restoreRequest(); request.query="projectId=project-1";
        QCOMPARE(wait(h.api.versions(request)).status,400);
        const QJsonObject invalid{{"schemaVersion",2},{"projectId","bad/id"},{"expectedSourceRowVersion",3},
            {"expectedProjectRowVersion","05"},{"sourceRevisionId","restored"},{"revisionId","revision-live"},
            {"expectedActiveRevisionId",QJsonValue::Null},{"changeNote",QString(501,'a')},{"directory",QJsonObject{}}};
        for (auto it=invalid.begin(); it!=invalid.end(); ++it) {
            auto body=graphRequestBody(); body.insert(it.key(),it.value());
            QCOMPARE(wait(h.api.versions(h.restoreRequest(body))).status,400);
        }
        QCOMPARE(h.state->factories.load(),0);
    }

    void graphVersionsUseExclusiveCursorAndNeverIncludeRuntimeArtifacts()
    {
        Harness h;
        h.prepareVersions();
        h.state->graphPage.versions.removeLast();
        h.state->graphPage.nextBeforeRevisionNumber=2;
        auto get=h.versionsRequest();
        auto response=wait(h.api.versions(get));
        QCOMPARE(response.status,200);
        QVERIFY(response.headers.contains({"Cache-Control","no-store"}));
        auto body=json(response);
        QCOMPARE(body["projectRowVersion"].toString(),QString("5"));
        QCOMPARE(body["activeRevisionId"].toString(),QString("revision-live"));
        QCOMPARE(body["versions"].toArray().size(),2);
        QCOMPARE(body["versions"].toArray().first().toObject()["status"].toString(),QString("draft"));
        QCOMPARE(body["nextBeforeRevisionNumber"].toString(),QString("2"));
        get.query+="&beforeRevisionNumber=2";
        QCOMPARE(wait(h.api.versions(get)).status,503); // storage did not apply the cursor
        QCOMPARE(h.state->graphCursor,quint64(2));
        h.state->graphPage.versions={h.state->archive};
        h.state->graphPage.nextBeforeRevisionNumber=0;
        response=wait(h.api.versions(get));
        QCOMPARE(response.status,200);
        QVERIFY(!response.body.contains("privateArtifact"));
        body=json(response);
        QVERIFY(body["nextBeforeRevisionNumber"].isNull());
        const auto archived=body["versions"].toArray().first().toObject();
        QCOMPARE(archived.size(),7);
        QCOMPARE(archived["status"].toString(),QString("published"));
        QCOMPARE(archived["revisionRowVersion"].toString(),QString("3"));
        QVERIFY(archived["updatedAtUtc"].toString().endsWith("Z"));
        QVERIFY(archived["basedOnRevisionId"].isNull());
        h.state->graphPage.versions.append(h.state->archive);
        QCOMPARE(wait(h.api.versions(get)).status,503);
        h.state->graphPage.versions={h.state->archive};
        h.state->graphPage.versions.first().projectId="other";
        QCOMPARE(wait(h.api.versions(get)).status,503);
        h.state->graphPage.projectRowVersion=4;
        QCOMPARE(wait(h.api.versions(get)).status,409);
    }

    void graphSnapshotUsesRequestedRevisionAndChecksBothHeaders()
    {
        Harness h;
        h.prepareVersions();
        h.addRecord("revision-history",scene("old","point-1"));
        h.addRecord("revision-live",scene("live"));
        h.addRecord("revision-draft",scene("edited"));
        const auto history=h.versionsRequest("revision-history");
        const auto read=wait(h.api.versions(history));
        QCOMPARE(read.status,200);
        QVERIFY(read.headers.contains({"Cache-Control","no-store"}));
        QVERIFY(!read.body.contains("privateArtifact"));
        const auto body=json(read);
        QCOMPARE(body["screens"].toArray().size(),1);
        QCOMPARE(body["screens"].toArray().first().toObject()["scene"].toObject(),scene("old","point-1"));
        QVERIFY(body["directory"].isNull());
        QCOMPARE(body["directoryRowVersion"].toString(),QString("0"));
        const auto directory=jointBody()["wiringUpdate"].toObject()["directory"].toObject();
        h.graphDirectory("revision-history",directory);
        const auto withDirectory=wait(h.api.versions(history));
        QCOMPARE(withDirectory.status,200);
        QCOMPARE(json(withDirectory)["directory"].toObject(),directory);
        QCOMPARE(json(withDirectory)["directoryRowVersion"].toString(),QString("2"));
        QVERIFY(!withDirectory.body.contains("privateApplications"));
        h.state->directory->revisionId="revision-live";
        QCOMPARE(wait(h.api.versions(history)).status,503);
        h.state->directory.reset();
        QCOMPARE(wait(h.api.versions(h.versionsRequest("unknown"))).status,404);
        h.state->archive.projectId="other";
        QCOMPARE(wait(h.api.versions(history)).status,404);
        const auto current=h.versionsRequest("revision-draft");
        h.state->staleProjectDuringRead=true;
        QCOMPARE(wait(h.api.versions(current)).status,409);
        h.state->staleProjectDuringRead=false;
        h.state->staleDraftDuringRead=true;
        QCOMPARE(wait(h.api.versions(current)).status,409);
        h.state->staleDraftDuringRead=false;
        h.state->draft.basedOnRevisionId="expired";
        QCOMPARE(wait(h.api.versions(current)).status,409);
        h.state->draft.basedOnRevisionId="revision-live";
        h.state->revokeAfterDirectory=true;
        const auto revoked=wait(h.api.versions(current));
        QCOMPARE(revoked.status,403);
        QVERIFY(!json(revoked).contains("screens"));
    }

    void graphSnapshotRejectsPartialOrCorruptContent()
    {
        Harness h;
        h.prepareVersions();
        const auto current=h.versionsRequest("revision-draft");
        h.addRecord("revision-draft",scene("valid"));
        h.state->records["another"]=record("revision-draft",scene("valid"));
        QCOMPARE(wait(h.api.versions(current)).status,503);
        h.state->records["another"].screenId="another";
        QCOMPARE(wait(h.api.versions(current)).status,503);
        h.state->records.remove("another");
        for (int i=0;i<100;++i) h.addRecord("revision-draft",scene("screen-"+QString::number(i)));
        const auto oversized=wait(h.api.versions(current));
        QCOMPARE(oversized.status,503);
        QVERIFY(!json(oversized).contains("screens"));
        h.state->records.clear();
        h.state->project.status=project::ProjectStatus::PendingActivation;
        h.state->project.activeRevisionId.clear();
        h.state->draft.basedOnRevisionId.clear();
        const auto pending=wait(h.api.versions(current));
        QCOMPARE(pending.status,200);
        QVERIFY(json(pending)["activeRevisionId"].isNull());
    }

    void graphSnapshotAndRestoreRespectTemplateLibraryVisibility()
    {
        Harness h;
        h.prepareVersions();
        auto directory=jointBody()["wiringUpdate"].toObject()["directory"].toObject();
        const QJsonObject definition{{"schemaVersion",1},{"name","工程模板"},{"category","general"},
            {"attributeDefinitions",QJsonArray{}},{"slots",QJsonArray{}},{"roles",QJsonArray{}},{"suggestions",QJsonArray{}}};
        const QJsonObject version{{"templateId","template"},{"disabled",false},{"definition",definition},
            {"versionId",equipment::projectTemplateDefinitionDigest(definition)}};
        directory["projectTemplates"]=QJsonObject{{"schemaVersion",1},{"versions",QJsonArray{version}}};
        h.graphDirectory("revision-history",directory);
        auto role=wiringGrant();
        h.state->authorization.bindings={role,binding("equipment.template.read",identity::ScopeType::Project,"project-1")};
        QCOMPARE(wait(h.api.versions(h.versionsRequest("revision-history"))).status,403);
        QCOMPARE(wait(h.api.versions(h.restoreRequest())).status,403);
        QVERIFY(!h.state->restore);
        role.permissions.insert("equipment.template.read");
        h.state->authorization.bindings={role};
        QCOMPARE(wait(h.api.versions(h.versionsRequest("revision-history"))).status,200);
        h.graphDirectory("revision-draft",directory);
        h.state->authorization.bindings={wiringGrant(),binding("equipment.template.read",identity::ScopeType::Project,"project-1")};
        QCOMPARE(wait(h.api.versions(h.checkRequest())).status,403);
        QCOMPARE(h.state->publicationChecks,0);
        h.state->authorization.bindings={role};
        QCOMPARE(wait(h.api.versions(h.checkRequest())).status,200);
        QCOMPARE(h.state->publicationChecks,1);
    }

    void graphPublicationCheckIsOptInAndReportsOnlyDomainErrors()
    {
        Harness h;
        h.prepareVersions();
        h.addRecord("revision-draft",scene("main"));
        const auto read=wait(h.api.versions(h.versionsRequest("revision-draft")));
        QCOMPARE(read.status,200);
        QVERIFY(!json(read).contains("publicationCheck"));
        QCOMPARE(wait(h.api.versions(h.checkRequest("revision-history"))).status,409);
        QCOMPARE(wait(h.api.versions(h.checkRequest("revision-live"))).status,409);
        QCOMPARE(h.state->publicationChecks,0);

        const auto request=h.checkRequest();
        auto result=wait(h.api.versions(request));
        QCOMPARE(result.status,200);
        auto body=json(result);
        const auto check=body.take("publicationCheck").toObject();
        QCOMPARE(body,json(read));
        QCOMPARE(check["ready"],QJsonValue(true));
        QCOMPARE(check["message"],QJsonValue(""));
        QCOMPARE(h.state->publicationChecks,1);

        using Code=persistence::DbErrorCode;
        h.state->publicationError=persistence::DbError{Code::InvalidData,"跨图接线目标不存在","privateDiagnostic",false};
        result=wait(h.api.versions(request));
        QCOMPARE(result.status,200);
        const auto blocked=json(result)["publicationCheck"].toObject();
        QCOMPARE(blocked["ready"],QJsonValue(false));
        QCOMPARE(blocked["message"].toString(),QString("跨图接线目标不存在"));
        QVERIFY(!result.body.contains("privateDiagnostic"));
        h.state->publicationError->userMessage=QString(501,'a');
        result=wait(h.api.versions(request));
        QCOMPARE(json(result)["publicationCheck"].toObject()["message"].toString(),QString(500,'a'));

        h.state->publicationError=persistence::DbError{Code::Unavailable,"sensitive SQL path","privateDiagnostic",true};
        result=wait(h.api.versions(request));
        QCOMPARE(result.status,503);
        QVERIFY(!result.body.contains("sensitive SQL path"));
        QVERIFY(!result.body.contains("privateDiagnostic"));
        QVERIFY(!json(result).contains("publicationCheck"));
        QVERIFY(!json(result).contains("screens"));
        h.state->publicationError->code=Code::Conflict;
        QCOMPARE(wait(h.api.versions(request)).status,409);
        h.state->publicationError->code=Code::PermissionDenied;
        QCOMPARE(wait(h.api.versions(request)).status,403);
        QVERIFY(!h.state->restore);
    }

    void graphPublicationCheckRechecksGrantAndDraftAfterValidation()
    {
        Harness h;
        h.prepareVersions();
        const auto request=h.checkRequest();
        h.state->staleDuringCheck=true;
        const auto changed=wait(h.api.versions(request));
        QCOMPARE(changed.status,409);
        QVERIFY(!json(changed).contains("publicationCheck"));
        h.state->staleDuringCheck=false;
        h.state->revokeDuringCheck=true;
        const auto revoked=wait(h.api.versions(request));
        QCOMPARE(revoked.status,403);
        QVERIFY(!json(revoked).contains("publicationCheck"));
        QCOMPARE(h.state->publicationChecks,2);

        Harness early;
        early.prepareVersions();
        early.state->revokeAfterDirectory=true;
        QCOMPARE(wait(early.api.versions(early.checkRequest())).status,403);
        QCOMPARE(early.state->publicationChecks,0);
    }

    void graphRestoreMakesNewDraftWithoutSwitchingTheActiveVersion()
    {
        Harness h;
        h.prepareVersions();
        for (const auto &field : QStringList{"expectedSourceRowVersion","expectedProjectRowVersion","expectedActiveRevisionId"}) {
            auto body=graphRequestBody(); body[field]="7";
            QCOMPARE(wait(h.api.versions(h.restoreRequest(body))).status,409);
        }
        auto draft=graphRequestBody(); draft["sourceRevisionId"]="revision-draft"; draft["expectedSourceRowVersion"]="4";
        QCOMPARE(wait(h.api.versions(h.restoreRequest(draft))).status,409);
        QVERIFY(!h.state->restore);
        h.state->conflictOnSave=true;
        QCOMPARE(wait(h.api.versions(h.restoreRequest())).status,409);
        h.state->conflictOnSave=false;
        const auto response=wait(h.api.versions(h.restoreRequest()));
        QCOMPARE(response.status,201);
        QVERIFY(h.state->restore);
        QCOMPARE(h.state->restore->sourceRevisionId,QString("revision-history"));
        QCOMPARE(h.state->restore->revisionId,QString("restored"));
        QCOMPARE(h.state->project.activeRevisionId,QString("revision-live"));
        const auto version=json(response)["version"].toObject();
        QCOMPARE(json(response).size(),3);
        QCOMPARE(version["basedOnRevisionId"].toString(),QString("revision-live"));
        QCOMPARE(version["status"].toString(),QString("draft"));
        QCOMPARE(version["changeNote"].toString(),QString("历史图模"));
        QCOMPARE(version["revisionRowVersion"].toString(),QString("1"));
        QCOMPARE(wait(h.api.versions(h.restoreRequest())).status,409);
    }

    void graphRestoreRechecksAuthorizationAndRetainsUnknownOutcome()
    {
        Harness revoked;
        revoked.prepareVersions();
        revoked.state->revokeDuringRestore=true;
        QCOMPARE(wait(revoked.api.versions(revoked.restoreRequest())).status,403);
        QVERIFY(!revoked.state->restore);
        for (int i=0; i<3; ++i) {
            Harness h;
            h.prepareVersions();
            h.state->revokeAfterRestore=i==0;
            h.state->staleRestoreReceipt=i==1;
            h.state->unknownCommit=i==2;
            const auto result=wait(h.api.versions(h.restoreRequest()));
            QCOMPARE(result.status,503);
            QVERIFY(h.state->restore);
            QVERIFY(!json(result).contains("version"));
            QVERIFY(result.body.contains("SCREEN_SAVE_RESULT_UNKNOWN"));
        }
    }

    void completeListRejectsPartialVisibilityWithoutChangingTheFilteredList()
    {
        Harness h;
        h.addRecord("revision-draft",scene("a"));
        auto protectedScene=scene("b");
        auto item=element(); item["equipmentId"]="device-1";
        protectedScene["elements"]=QJsonArray{item};
        h.addRecord("revision-draft",protectedScene);
        const auto ordinary=json(wait(h.api.draft(h.request())));
        QCOMPARE(ordinary.value("screens").toArray().size(),1);
        QVERIFY(!ordinary.contains("complete"));
        auto all=h.request();
        all.query+="&requireComplete=true";
        const auto denied = wait(h.api.draft(all));
        QCOMPARE(denied.status,403);
        QVERIFY(!json(denied).contains("screens"));
        h.state->authorization.bindings.append(binding("equipment.read",identity::ScopeType::Project,"project-1"));
        QCOMPARE(wait(h.api.draft(all)).status,403);
        h.state->authorization.bindings[0].permissions.insert("equipment.read");
        const auto response=wait(h.api.draft(all));
        QCOMPARE(response.status,200);
        QCOMPARE(json(response).value("complete"),QJsonValue(true));
        QCOMPARE(json(response).value("screens").toArray().size(),2);
        for (const auto &suffix : QStringList{"false","1","True","true&screenId=a","true&requireComplete=true"}) {
            auto invalid=h.request();
            invalid.query+="&requireComplete="+suffix;
            QCOMPARE(wait(h.api.draft(invalid)).status,400);
        }
        auto live=h.request(false,true); live.query+="&requireComplete=true";
        QCOMPARE(wait(h.api.published(live)).status,400);
        QCOMPARE(wait(h.api.pointOptions(all)).status,400);
        QCOMPARE(wait(h.api.historySelection(all)).status,400);
        Harness auxiliary(false);
        auto location=auxiliary.request(); location.query+="&requireComplete=true";
        QCOMPARE(wait(auxiliary.api.locationDraft(location)).status,400);
    }
    void jointSaveRequiresOneProjectGrantAndChecksItAgainBeforeCommit()
    {
        Harness h;
        auto req=h.jointRequest();
        auto grant=wiringGrant();
        for (const auto &permission : grant.permissions) {
            auto split=grant; split.permissions.remove(permission);
            h.state->authorization.bindings={split,binding(permission,identity::ScopeType::Project,"project-1")};
            QCOMPARE(wait(h.api.batch(req)).status,403);
        }
        grant.scopeType=identity::ScopeType::Station;
        grant.scopeId="station-1";
        h.state->authorization.bindings={grant,binding("screen.edit",identity::ScopeType::Project,"project-1")};
        QCOMPARE(wait(h.api.batch(req)).status,403);
        QCOMPARE(h.state->factories.load(),0);
        h.state->authorization.bindings={wiringGrant()};
        auto csrf=req; csrf.headers.remove("x-csrf-token");
        QCOMPARE(wait(h.api.batch(csrf)).status,403);
        h.state->revokeDuringBinding=true;
        QCOMPARE(wait(h.api.batch(req)).status,403);
        QCOMPARE(h.state->saves.load(),0);
    }
    void jointSaveRejectsNonCanonicalOrAmbiguousRequests()
    {
        Harness h;
        h.state->authorization.bindings={wiringGrant()};
        const auto body=jointBody();
        const auto update=body.value("wiringUpdate").toObject();
        const auto badUpdate=[&](const QJsonObject &u) {
            auto invalid=body; invalid["wiringUpdate"]=u;
            QCOMPARE(wait(h.api.batch(h.jointRequest(invalid))).status,400);
        };
        auto invalid=body;
        invalid["screens"]=QJsonArray{};
        QCOMPARE(wait(h.api.batch(h.jointRequest(invalid))).status,400);
        invalid["screens"]=QJsonArray{QJsonObject{{"scene",scene("a")},{"expectedScreenRowVersion","0"}}};
        QCOMPARE(wait(h.api.batch(h.jointRequest(invalid))).status,400);
        invalid=body; invalid["expectedRevisionRowVersion"]="18446744073709551615";
        QCOMPARE(wait(h.api.batch(h.jointRequest(invalid))).status,400);
        for (const auto &v : QStringList{"0","02","+1","18446744073709551615"}) {
            auto bad=update; bad["expectedDirectoryRowVersion"]=v; badUpdate(bad);
        }
        auto mixed=update; mixed["rollbackOf"]="orig"; badUpdate(mixed);
        mixed.remove("directory"); badUpdate(mixed);
        auto version=update; version["schemaVersion"]=2; badUpdate(version);
        auto wrong=update; auto d=update.value("directory").toObject();
        d["projectId"]="other"; wrong["directory"]=d; badUpdate(wrong);
        d["projectId"]="project-1"; d["primaryWiring"]=QJsonObject{}; wrong["directory"]=d; badUpdate(wrong);
        d.remove("primaryWiring"); wrong["directory"]=d; badUpdate(wrong);
        QCOMPARE(h.state->saves.load(),0);
    }
    void jointReceiptNeverDisclosesTheArchiveAndRollbackRequiresTheOriginalActor()
    {
        Harness h;
        h.state->authorization.bindings={wiringGrant()};
        auto post=h.jointRequest();
        post.requestId="request-1";
        post.peerAddress="127.0.0.1";
        const auto first=wait(h.api.batch(post));
        QCOMPARE(first.status,200);
        QCOMPARE(json(first).size(),7);
        QCOMPARE(json(first).value("directoryRowVersion").toString(),QString("3"));
        QVERIFY(!first.body.contains("wiringBefore") && !first.body.contains("private-point"));
        QVERIFY(h.state->operation->result.contains("wiringBefore"));
        QCOMPARE(h.state->batchAudit.requestId,post.requestId);
        QCOMPARE(h.state->batchAudit.sessionId,h.state->session.record.sessionId);
        QCOMPARE(h.state->batchAudit.authzVersion,h.state->user.authzVersion);
        QVERIFY(h.state->batchAudit.sourceId.startsWith("http.peer:"));
        QVERIFY(!h.state->batchAudit.sourceId.contains(post.peerAddress));
        QCOMPARE(json(wait(h.api.batch(post))),json(first));
        QCOMPARE(h.state->saves.load(),1);
        auto read=h.request(); read.path=post.path; read.query="projectId=project-1&operationId=joint-1";
        QCOMPARE(json(wait(h.api.batch(read))),json(first));
        auto rollback=jointBody();
        rollback["expectedRevisionRowVersion"]="6"; rollback["operationId"]="undo-1"; rollback["screens"]=QJsonArray{};
        rollback["wiringUpdate"]=QJsonObject{{"schemaVersion",1},{"expectedDirectoryRowVersion","3"},{"rollbackOf","joint-1"}};
        h.state->authorization.bindings[0].permissions.remove("equipment.edit");
        QCOMPARE(wait(h.api.batch(read)).status,403);
        QCOMPARE(wait(h.api.batch(h.jointRequest(rollback))).status,403);
        h.state->authorization.bindings={wiringGrant()};
        h.state->operation->actorUserId="other";
        QCOMPARE(wait(h.api.batch(read)).status,403);
        QCOMPARE(wait(h.api.batch(h.jointRequest(rollback))).status,403);
        h.state->operation->actorUserId="user-1";
        auto stale=rollback; stale["expectedRevisionRowVersion"]="7";
        QCOMPARE(wait(h.api.batch(h.jointRequest(stale))).status,409);
        QCOMPARE(h.state->saves.load(),1);
        const auto result=wait(h.api.batch(h.jointRequest(rollback)));
        QCOMPARE(result.status,200);
        QCOMPARE(json(result).value("rollbackOf").toString(),QString("joint-1"));
        QCOMPARE(json(result).value("directoryRowVersion").toString(),QString("4"));
        QVERIFY(!json(result).contains("wiringBefore"));
        QCOMPARE(h.state->saves.load(),2);
    }
    void jointCreateRequiresExplicitNewRowsAndKeepsRemovalServerOwned()
    {
        Harness h;
        auto body=jointBody();
        auto update=body.value("wiringUpdate").toObject();
        update["createScreens"]=true;
        body["wiringUpdate"]=update;
        h.state->authorization.bindings={wiringGrant()};
        QCOMPARE(wait(h.api.batch(h.jointRequest(body))).status,400);
        const QJsonObject item{{"scene",scene("a","point-1")},{"expectedScreenRowVersion","0"}};
        body["screens"]=QJsonArray{item,QJsonObject{{"scene",scene("b")},{"expectedScreenRowVersion","1"}}};
        QCOMPARE(wait(h.api.batch(h.jointRequest(body))).status,400);
        body["screens"]=QJsonArray{item};
        for (const auto &flag : {QJsonValue(false),QJsonValue(1),QJsonValue("true"),QJsonValue(QJsonValue::Null)}) {
            auto invalid=body;
            auto options=update;
            options["createScreens"]=flag;
            invalid["wiringUpdate"]=options;
            QCOMPARE(wait(h.api.batch(h.jointRequest(invalid))).status,400);
        }
        h.state->authorization.bindings[0].permissions.remove("equipment.edit");
        const auto post=h.jointRequest(body);
        QCOMPARE(wait(h.api.batch(post)).status,403);
        QCOMPARE(h.state->saves.load(),0);
        h.state->authorization.bindings={wiringGrant()};
        const auto first=wait(h.api.batch(post));
        QCOMPARE(first.status,200);
        QVERIFY(json(first).value("createdScreens").toBool());
        QCOMPARE(json(first)["screens"].toArray().first().toObject()["rowVersion"].toString(),QString("1"));
        QVERIFY(!first.body.contains("wiringBefore"));
        auto read=h.request(); read.path=post.path; read.query="projectId=project-1&operationId=joint-1";
        QCOMPARE(json(wait(h.api.batch(read))),json(first));
        auto rollback=body;
        rollback["operationId"]="undo-1";
        rollback["expectedRevisionRowVersion"]="6";
        auto undo=QJsonObject{{"schemaVersion",1},{"expectedDirectoryRowVersion","3"},{"rollbackOf","joint-1"}};
        rollback["wiringUpdate"]=undo;
        QCOMPARE(wait(h.api.batch(h.jointRequest(rollback))).status,400);
        rollback["screens"]=QJsonArray{};
        undo["createScreens"]=true;
        rollback["wiringUpdate"]=undo;
        QCOMPARE(wait(h.api.batch(h.jointRequest(rollback))).status,400);
        undo.remove("createScreens");
        rollback["wiringUpdate"]=undo;
        h.state->authorization.bindings[0].permissions.remove("point.edit");
        QCOMPARE(wait(h.api.batch(read)).status,403);
        QCOMPARE(wait(h.api.batch(h.jointRequest(rollback))).status,403);
        h.state->authorization.bindings={wiringGrant()};
        const auto removed=wait(h.api.batch(h.jointRequest(rollback)));
        QCOMPARE(removed.status,200);
        QVERIFY(json(removed).value("createdScreens").toBool());
        QCOMPARE(json(removed).value("rollbackOf").toString(),QString("joint-1"));
        QCOMPARE(json(removed)["screens"].toArray().first().toObject()["rowVersion"].toString(),QString("0"));
        QVERIFY(!removed.body.contains("wiringBefore"));
        QCOMPARE(h.state->saves.load(),2);
    }

    void jointSaveRetainsUnknownResultWhenRevokedAfterCommit()
    {
        Harness h;
        h.state->authorization.bindings={wiringGrant()};
        h.state->revokeAfterBatch=true;
        const auto result=wait(h.api.batch(h.jointRequest()));
        QCOMPARE(result.status,503);
        QCOMPARE(h.state->saves.load(),1);
        QVERIFY(!result.body.contains("directoryRowVersion"));
        QVERIFY(!result.body.contains("private-point"));
    }
    void atomicBatchApiChecksScopeCsrfAndOriginalOwner() {
        Harness h;auto request=h.request(true);request.method="POST";request.path="/api/v1/screens/batch";
        const QJsonObject body{{"schemaVersion",1},{"projectId","project-1"},{"revisionId","revision-draft"},{"operationId","operation-1"},{"expectedRevisionRowVersion","4"},{"screens",QJsonArray{QJsonObject{{"scene",scene("a","point-1")},{"expectedScreenRowVersion","0"}},QJsonObject{{"scene",scene("b","point-2")},{"expectedScreenRowVersion","0"}}}}};
        request.body=QJsonDocument(body).toJson(QJsonDocument::Compact);
        auto missing=request;missing.headers.remove("x-csrf-token");QCOMPARE(wait(h.api.batch(missing)).status,403);QCOMPARE(h.state->saves.load(),0);
        h.state->pointExists=false;QCOMPARE(wait(h.api.batch(request)).status,400);QCOMPARE(h.state->saves.load(),0);h.state->pointExists=true;
        QCOMPARE(wait(h.api.batch(request)).status,200);QCOMPARE(h.state->saves.load(),1);
        auto query=h.request();query.path=request.path;query.query="projectId=project-1&operationId=operation-1";
        QCOMPARE(wait(h.api.batch(query)).status,200);h.state->operation->actorUserId="someone-else";QCOMPARE(wait(h.api.batch(query)).status,403);
        h.state->revokeDuringBinding=true;QCOMPARE(wait(h.api.batch(request)).status,403);QCOMPARE(h.state->saves.load(),1);
    }
    void collectorPublishedSceneUsesPointStateSemantics() {
        Harness h;
        auto value=scene();auto e=element("point-1");e["kind"]="breaker";e["groupId"]="group-1";
        value["drawingLayers"]=drawingLayers();e["drawingLayerId"]="status";
        auto binding=e["binding"].toObject();binding["property"]="state";binding["unit"]="";binding["states"]=QJsonArray{};e["binding"]=binding;
        value["elements"]=QJsonArray{e};value["collector"]=QJsonObject{{"schemaVersion",1},{"stationName","测试站"},{"source","configured"},{"requiredElementIds",QJsonArray{}},{"devices",QJsonArray{QJsonObject{{"key","device-1"},{"code","A01"},{"line","A"},{"branchBox",""},{"groupId","group-1"},{"anchorId","element-1"},{"detailElementIds",QJsonArray{}}}}}};
        h.addRecord("revision-live",value);
        project::LogicalPoint point;point.projectId="project-1";point.revisionId="revision-live";point.pointId="point-1";point.type=project::LogicalPointType::SinglePoint;point.name="开关";
        point.stateSemantics=project::SinglePointStateSemantics{QStringLiteral("合"),QStringLiteral("分")};h.state->points.append(point);
        auto response=wait(h.api.published(h.request(false,true,"screen-1")));QCOMPARE(response.status,200);
        QCOMPARE(json(response)["scene"].toObject()["drawingLayers"].toArray(), drawingLayers());
        auto states=json(response)["scene"].toObject()["elements"].toArray()[0].toObject()["binding"].toObject()["states"].toArray();
        QCOMPARE(states.size(),2);QCOMPARE(states[0].toObject()["meaning"].toString(),QStringLiteral("closed"));
        for(auto &entry:h.state->points)if(entry.revisionId=="revision-live"&&entry.pointId=="point-1")entry.stateSemantics.reset();response=wait(h.api.published(h.request(false,true,"screen-1")));QCOMPARE(response.status,200);
        states=json(response)["scene"].toObject()["elements"].toArray()[0].toObject()["binding"].toObject()["states"].toArray();QVERIFY(states.isEmpty());
        for(auto &entry:h.state->points)if(entry.revisionId=="revision-live"&&entry.pointId=="point-1") {
            entry.type=project::LogicalPointType::DoublePoint;project::SinglePointStateSemantics codes;codes.openValue="on";codes.closedValue="off";entry.stateSemantics=codes;
        }
        response=wait(h.api.published(h.request(false,true,"screen-1")));QCOMPARE(response.status,200);
        states=json(response)["scene"].toObject()["elements"].toArray()[0].toObject()["binding"].toObject()["states"].toArray();
        QCOMPARE(states.size(),2);QCOMPARE(states[0].toObject()["value"].toString(),QString("on"));QCOMPARE(states[0].toObject()["meaning"].toString(),QString("open"));
    }
    void ordinaryScreenWebSocketUsesPublishedBindingsAndTracksPointRevocation()
    {
        Harness h;
        auto value = scene();
        QJsonArray elements;
        auto image = std::make_shared<realtime::PointPartitionSnapshot>();
        image->identity = {"project-1", "node-1", "instance-1", "revision-live", "stream-1"};
        image->sessionEpoch = 1;
        image->nextSequence = 2;
        image->availability = realtime::PartitionAvailability::Current;
        image->coverage = realtime::PointCoverageSnapshot{QByteArray(32, 'a'), {}};
        for (int index = 0; index < 256; ++index) {
            const auto id = QString("point-%1").arg(index);
            auto item = element(id);
            item["id"] = QString("element-%1").arg(index);
            elements.append(item);
            realtime::PointState point;
            point.pointId = id;
            point.bindingId = QString("binding-%1").arg(index);
            point.channelId = "input";
            point.sourceGeneration = 1;
            point.value = true;
            point.quality.validity = realtime::Validity::Good;
            point.quality.freshness = realtime::Freshness::Fresh;
            image->points.insert(id, point);
            image->coverage->entries.insert(id, {{id, point.bindingId, point.channelId, "iec104", "singlePoint", 1},
                realtime::PointAvailability::Current, 1});
        }
        value["elements"] = elements;
        h.addRecord("revision-live", value);
        app::RealtimePointSetHttpApi points(h.auth, [image](QStringView, QStringView) { return realtime::PointPartitionView(image); });
        app::ScreenWebSocketApi stream(h.api, points, {"https://scada.example.com"});
        auto request = h.request(false, true);
        request.path = "/api/v1/screens/subscribe";
        request.query = "projectId=project-1&screenId=screen-1&revisionId=revision-live&rowVersion=1";
        auto extra = request;
        extra.query += "&points=point-1";
        QVERIFY(!stream.canAccept(extra));
        extra = request;
        extra.query += "&deviceKey=unexpected";
        ScreenPeer invalidDevice;
        stream.accept(extra, &invalidDevice);
        QTRY_VERIFY_WITH_TIMEOUT(invalidDevice.closed, 3000);
        QVERIFY(invalidDevice.messages.isEmpty());

        // The default grants contain screen.view and point.read, without equipment.read.
        ScreenPeer peer;
        stream.accept(request, &peer);
        QTRY_VERIFY_WITH_TIMEOUT(!peer.messages.isEmpty(), 3000);
        const auto snapshot = QJsonDocument::fromJson(peer.messages.first()).object();
        QCOMPARE(snapshot["messageType"].toString(), QString("ScreenSnapshot"));
        QCOMPARE(snapshot["deviceKey"].toString(), QString(""));
        QCOMPARE(snapshot["points"].toArray().size(), 256);
        for (const auto &entry : snapshot["points"].toArray()) {
            const auto item = entry.toObject(), state = item["state"].toObject();
            QCOMPARE(item["availability"].toString(), QString("current"));
            QCOMPARE(item["configRevision"].toString(), QString("revision-live"));
            QCOMPARE(state["schemaVersion"].toInt(), 2);
            QCOMPARE(state["coverage"].toObject(), item["coverage"].toObject());
            QVERIFY(!state.contains("nextSequence"));
        }
        { QMutexLocker lock(&h.state->mutex); h.state->authorization.bindings[2].permissions.clear(); }
        QTRY_VERIFY_WITH_TIMEOUT(peer.closed, 1500);
    }
    void ordinaryEquipmentScreenWebSocketTracksEquipmentRevocation()
    {
        Harness h;
        h.state->authorization.bindings[1].permissions.insert("equipment.read");
        auto value = scene();
        auto item = element("point-1");
        item["equipmentId"] = "device-1";
        value["elements"] = QJsonArray{item};
        h.addRecord("revision-live", value);
        app::RealtimePointSetHttpApi points(h.auth, [](QStringView, QStringView) { return realtime::PointPartitionView{}; });
        app::ScreenWebSocketApi stream(h.api, points, {"https://scada.example.com"});
        auto request = h.request(false, true);
        request.path = "/api/v1/screens/subscribe";
        request.query = "projectId=project-1&screenId=screen-1&revisionId=revision-live&rowVersion=1";
        ScreenPeer peer;
        stream.accept(request, &peer);
        QTRY_VERIFY_WITH_TIMEOUT(!peer.messages.isEmpty(), 3000);
        { QMutexLocker lock(&h.state->mutex); h.state->authorization.bindings[1].permissions.remove("equipment.read"); }
        QTRY_VERIFY_WITH_TIMEOUT(peer.closed, 1500);
    }
    void collectorWebSocketFullSnapshotDeltaAuthorizationAndQueue() {
        Harness h;h.state->authorization.bindings[1].permissions.insert("equipment.read");
        auto value=scene();QJsonArray elements,details;
        for(int i=0;i<288;i++){auto e=element(QString("point-%1").arg(i));e["id"]=QString("element-%1").arg(i);e["groupId"]="device-group";elements.append(e);if(i>=256)details.append(e["id"]);}
        value["elements"]=elements;value["collector"]=QJsonObject{{"schemaVersion",1},{"stationName","测试站"},{"source","sample"},{"requiredElementIds",QJsonArray{}},{"devices",QJsonArray{QJsonObject{{"key","device-1"},{"code","A01"},{"line","A"},{"branchBox","F01"},{"groupId","device-group"},{"anchorId","element-0"},{"detailElementIds",details}}}}};
        h.addRecord("revision-live",value);
        auto directoryRequest=h.request(false,true);directoryRequest.query="projectId=project-1";
        const auto directory=wait(h.api.published(directoryRequest));QCOMPARE(directory.status,200);
        const auto navigation=json(directory)["screens"].toArray().first().toObject()["collectorNavigation"].toObject();
        QCOMPARE(navigation["stationName"].toString(),QString("测试站"));QCOMPARE(navigation["devices"].toArray().first().toObject()["code"].toString(),QString("A01"));
        auto snapshot=std::make_shared<realtime::PointPartitionSnapshot>();snapshot->identity={"project-1","node-1","instance-1","revision-live","stream-1"};snapshot->sessionEpoch=1;snapshot->nextSequence=1;
        app::RealtimePointSetHttpApi points(h.auth,[&](QStringView,QStringView){return realtime::PointPartitionView(snapshot);});
        app::ScreenWebSocketApi stream(h.api,points,{"https://scada.example.com"});
        auto request=h.request(false,true);request.path="/api/v1/screens/subscribe";request.query="projectId=project-1&screenId=screen-1&revisionId=revision-live&rowVersion=1&deviceKey=device-1";
        ScreenPeer peer;QVERIFY(stream.canAccept(request));stream.accept(request,&peer);QTRY_COMPARE_WITH_TIMEOUT(peer.messages.size(),1,3000);QCOMPARE(QJsonDocument::fromJson(peer.messages[0]).object()["points"].toArray().size(),288);
        QTest::qWait(250);QCOMPARE(peer.messages.size(),1);
        realtime::PointState point;point.pointId="point-0";point.channelId="input";point.bindingId="binding";point.sourceGeneration=1;point.value=true;point.quality.validity=realtime::Validity::Good;point.quality.freshness=realtime::Freshness::Fresh;
        auto changed=std::make_shared<realtime::PointPartitionSnapshot>(*snapshot);changed->points.insert(point.pointId,point);snapshot=changed;
        QTRY_COMPARE_WITH_TIMEOUT(peer.messages.size(),2,3000);const auto delta=QJsonDocument::fromJson(peer.messages[1]).object();QCOMPARE(delta["messageType"].toString(),QString("ScreenDelta"));QCOMPARE(delta["sequence"].toString(),QString("2"));QCOMPARE(delta["points"].toArray().size(),1);
        changed=std::make_shared<realtime::PointPartitionSnapshot>(*snapshot);++changed->nextSequence;snapshot=changed;QTest::qWait(250);QCOMPARE(peer.messages.size(),2);
        changed=std::make_shared<realtime::PointPartitionSnapshot>(*snapshot);changed->availability=realtime::PartitionAvailability::Stale;snapshot=changed;
        QTRY_VERIFY_WITH_TIMEOUT(peer.messages.size()>=3,3000);const auto stale=QJsonDocument::fromJson(peer.messages.last()).object()["points"].toArray();QCOMPARE(stale.size(),1);QCOMPARE(stale.first().toObject()["availability"].toString(),QString("stale"));
        peer.backlog=1024*1024;QTRY_VERIFY_WITH_TIMEOUT(peer.closed,1500);
        const auto originalSnapshot=snapshot;changed=std::make_shared<realtime::PointPartitionSnapshot>(*snapshot);changed->identity.configRevision="next-published";snapshot=changed;
        ScreenPeer wrongVersion;stream.accept(request,&wrongVersion);QTRY_VERIFY_WITH_TIMEOUT(wrongVersion.closed,3000);QVERIFY(wrongVersion.messages.isEmpty());snapshot=originalSnapshot;
        ScreenPeer revoked;stream.accept(request,&revoked);QTRY_COMPARE_WITH_TIMEOUT(revoked.messages.size(),1,3000);{QMutexLocker lock(&h.state->mutex);h.state->authorization.bindings.clear();}QTRY_VERIFY_WITH_TIMEOUT(revoked.closed,1500);
    }
    void requiresCurrentSessionBeforeStorage()
    {
        Harness h;
        auto request = h.request();
        request.headers.remove("cookie");
        QCOMPARE(wait(h.api.draft(request)).status, 401);
        QCOMPARE(h.state->factories.load(), 0);
        h.state->revoked = true;
        QCOMPARE(wait(h.api.draft(h.request())).status, 401);
        QCOMPARE(h.state->factories.load(), 0);
    }
    void requiresOriginAndCsrf()
    {
        Harness h;
        auto request = h.saveRequest();
        request.headers.insert("origin", "https://attacker.example");
        QCOMPARE(wait(h.api.saveDraft(request)).status, 403);
        request = h.saveRequest();
        request.headers.remove("x-csrf-token");
        QCOMPARE(wait(h.api.saveDraft(request)).status, 403);
        QCOMPARE(h.state->factories.load(), 0);
        QCOMPARE(h.state->saves.load(), 0);
    }
    void positionedEquipmentRequiresReadAndScreenActionInTheSameGrant()
    {
        Harness h;auto input=scene();auto elements=input["elements"].toArray();auto element=elements[0].toObject();element["equipmentId"]="device-1";elements[0]=element;input["elements"]=elements;
        QCOMPARE(wait(h.api.saveDraft(h.saveRequest(input))).status,403);
        h.state->authorization.bindings.append(binding("equipment.read",identity::ScopeType::Project,"project-1"));
        QCOMPARE(wait(h.api.saveDraft(h.saveRequest(input))).status,403);
        QCOMPARE(h.state->saves.load(),0);
        h.state->authorization.bindings[0].permissions.insert("equipment.read");
        QCOMPARE(wait(h.api.saveDraft(h.saveRequest(input))).status,200);
        QCOMPARE(h.state->saves.load(),1);
    }
    void modelReferencesRequireEquipmentReadOnTheEditingGrant()
    {
        Harness h;
        auto drawing = scene();
        auto value = element();
        value["equipmentId"] = "device-1";
        value["kind"] = "value";
        value["modelRef"] = QJsonObject{{"schemaVersion",1},{"role","slotValue"},
                                        {"slotId","temperature"},{"baseline","0123456789abcdef"}};
        drawing["elements"] = QJsonArray{value};
        h.state->authorization.bindings.append(binding("equipment.read",identity::ScopeType::Project,"project-1"));
        QCOMPARE(wait(h.api.saveDraft(h.saveRequest(drawing))).status, 403);
        h.state->authorization.bindings[0].permissions.insert("equipment.read");
        QCOMPARE(wait(h.api.saveDraft(h.saveRequest(drawing))).status, 200);
        h.state->authorization.bindings[0].permissions.remove("equipment.read");
        QCOMPARE(wait(h.api.saveDraft(h.saveRequest(drawing))).status, 403);
        QCOMPARE(h.state->saves.load(), 1);
    }
    void primaryNodeWithoutEquipmentIdRequiresEquipmentRead()
    {
        Harness h;
        auto input = scene();
        auto bus = element();
        bus["kind"] = "busbar";
        bus["electrical"] = QJsonObject{{"role","node"},{"terminal",0},{"voltageV",10000}};
        bus["primaryRef"] = QJsonObject{{"schemaVersion",1},{"role","node"},{"nodeId","bus-node"}};
        input["elements"] = QJsonArray{bus};
        QVERIFY(app::ScreenHttpApi::requiresEquipmentRead(input));
        h.state->authorization.bindings.append(binding("equipment.read",identity::ScopeType::Project,"project-1"));
        QCOMPARE(wait(h.api.saveDraft(h.saveRequest(input))).status, 403);
        h.state->authorization.bindings[0].permissions.insert("equipment.read");
        QCOMPARE(wait(h.api.saveDraft(h.saveRequest(input))).status, 200);
        h.state->authorization.bindings[0].permissions.remove("equipment.read");
        QCOMPARE(wait(h.api.draft(h.request(false, false, "screen-1"))).status, 403);
        QCOMPARE(h.state->saves.load(), 1);
    }
    void rejectsOversizeAndUnknownFields()
    {
        Harness h;
        auto request = h.saveRequest();
        request.body.append(QByteArray(app::ScreenHttpApi::MaximumBodyBytes, ' '));
        QCOMPARE(wait(h.api.saveDraft(request)).status, 400);
        auto invalidScene = scene();
        invalidScene.insert("script", "return true");
        QCOMPARE(wait(h.api.saveDraft(h.saveRequest(invalidScene))).status, 400);
        QCOMPARE(h.state->factories.load(), 0);
    }
    void doesNotUnionActionAndScopeBindings()
    {
        Harness h;
        h.addRecord("revision-draft", scene("screen-1", "point-2"));
        h.state->authorization.bindings = {
            binding("screen.edit", identity::ScopeType::Project, "project-1"),
            binding("point.read", identity::ScopeType::Point, "point-1"),
            binding("history.read", identity::ScopeType::Point, "point-2")};
        QCOMPARE(wait(h.api.draft(h.request(false, false, "screen-1"))).status, 403);
        const auto response = wait(h.api.draft(h.request()));
        QCOMPARE(response.status, 200);
        QVERIFY(json(response).value("screens").toArray().isEmpty());
        QVERIFY(!response.body.contains("screen-1"));
        QCOMPARE(wait(h.api.saveDraft(h.saveRequest(scene("screen-2", "point-2")))).status, 403);
        QCOMPARE(h.state->saves.load(), 0);
    }
    void secondaryBindingsCannotBypassPointScopeOnReadListOrSave()
    {
        for (const bool primary : {false, true}) {
            Harness h;
            auto payload = scene("status-screen", primary ? QStringLiteral("point-1") : QString{});
            auto symbol = payload["elements"].toArray().first().toObject();
            if (primary) {
                payload["drawingLayers"] = drawingLayers();
                symbol["drawingLayerId"] = "status";
            }
            auto secondary = element("point-2")["binding"].toObject();
            secondary["property"] = "state"; secondary["unit"] = "";
            symbol["statusBindings"] = QJsonObject{{"trip", secondary}};
            payload["elements"] = QJsonArray{symbol};
            h.addRecord("revision-draft", payload);
            h.addRecord("revision-live", payload);
            h.state->authorization.bindings = {
                binding("screen.edit", identity::ScopeType::Project, "project-1"),
                binding("screen.view", identity::ScopeType::Project, "project-1"),
                binding("point.read", identity::ScopeType::Point, "point-1"),
                // Another action on the secondary point must not grant point.read.
                binding("history.read", identity::ScopeType::Point, "point-2")};
            QCOMPARE(wait(h.api.draft(h.request(false, false, "status-screen"))).status, 403);
            QCOMPARE(wait(h.api.published(h.request(false, true, "status-screen"))).status, 403);
            const auto draftList = wait(h.api.draft(h.request()));
            QCOMPARE(draftList.status, 200);
            QVERIFY(json(draftList)["screens"].toArray().isEmpty());
            QVERIFY(!draftList.body.contains("status-screen"));
            const auto publishedList = wait(h.api.published(h.request(false, true)));
            QCOMPARE(publishedList.status, 200);
            QVERIFY(json(publishedList)["screens"].toArray().isEmpty());
            QVERIFY(!publishedList.body.contains("status-screen"));
            QCOMPARE(wait(h.api.saveDraft(h.saveRequest(payload, "4", "1"))).status, 403);
            QCOMPARE(h.state->saves.load(), 0);
            // The authorized secondary reference enables the same existing routes.
            h.state->authorization.bindings.append(
                binding("point.read", identity::ScopeType::Point, "point-2"));
            QCOMPARE(wait(h.api.draft(h.request(false, false, "status-screen"))).status, 200);
            QCOMPARE(wait(h.api.published(h.request(false, true, "status-screen"))).status, 200);
            QCOMPARE(wait(h.api.saveDraft(h.saveRequest(payload, "4", "1"))).status, 200);
            QCOMPARE(h.state->saves.load(), 1);
        }
    }
    void secondaryOnlyBindingsCheckNodeAndReauthorizeBeforeSaving()
    {
        auto payload = scene("secondary-only");
        auto symbol = payload["elements"].toArray().first().toObject();
        auto secondary = element("point-1")["binding"].toObject();
        secondary["property"] = "state"; secondary["unit"] = "";
        secondary["nodeId"] = "wrong-node";
        symbol["statusBindings"] = QJsonObject{{"alarm", secondary}};
        payload["elements"] = QJsonArray{symbol};
        Harness h;
        auto response = wait(h.api.saveDraft(h.saveRequest(payload)));
        QCOMPARE(response.status, 400);
        QVERIFY(response.body.contains("SCREEN_BINDING_INVALID"));
        QCOMPARE(h.state->saves.load(), 0);
        secondary["nodeId"] = "node-1";
        symbol["statusBindings"] = QJsonObject{{"alarm", secondary}};
        payload["elements"] = QJsonArray{symbol};
        h.state->pointExists = false;
        QCOMPARE(wait(h.api.saveDraft(h.saveRequest(payload))).status, 400);
        QCOMPARE(h.state->saves.load(), 0);
        h.state->pointExists = true; h.state->revokeDuringBinding = true;
        QCOMPARE(wait(h.api.saveDraft(h.saveRequest(payload))).status, 403);
        QCOMPARE(h.state->saves.load(), 0);
    }
    void rejectsStaleDraftAndSeparatesPublishedRevision()
    {
        Harness h;
        h.addRecord("revision-live", scene("live-screen"));
        h.addRecord("revision-draft", scene("draft-screen"));
        auto request = h.request(false, true);
        const auto published = wait(h.api.published(request));
        QCOMPARE(published.status, 200);
        QCOMPARE(json(published).value("revisionId").toString(), QStringLiteral("revision-live"));
        QVERIFY(published.body.contains("live-screen"));
        QVERIFY(!published.body.contains("draft-screen"));
        request.query += "&revisionId=revision-draft";
        QCOMPARE(wait(h.api.published(request)).status, 400);
        request = h.request();
        request.query = "projectId=project-1&revisionId=revision-live";
        QCOMPARE(wait(h.api.draft(request)).status, 409);
        h.state->draft.basedOnRevisionId = "old-revision";
        QCOMPARE(wait(h.api.draft(h.request())).status, 409);
    }
    void savesDraftWithBothCasVersionsAndKeepsActiveRevision()
    {
        Harness h;
        auto response = wait(h.api.saveDraft(h.saveRequest(scene("screen-1", "point-1"))));
        QCOMPARE(response.status, 200);
        QCOMPARE(json(response).value("rowVersion").toString(), QStringLiteral("1"));
        QCOMPARE(json(response).value("revisionRowVersion").toString(), QStringLiteral("5"));
        QCOMPARE(h.state->project.activeRevisionId, QStringLiteral("revision-live"));
        QCOMPARE(wait(h.api.saveDraft(h.saveRequest())).status, 409);
        QCOMPARE(wait(h.api.saveDraft(h.saveRequest(scene(), "5", "0"))).status, 409);
        auto edited = scene(); edited.insert("name", "修改画面");
        response = wait(h.api.saveDraft(h.saveRequest(edited, "5", "1")));
        QCOMPARE(response.status, 200);
        QCOMPARE(json(response).value("rowVersion").toString(), QStringLiteral("2"));
        QCOMPARE(json(response).value("revisionRowVersion").toString(), QStringLiteral("6"));
        QCOMPARE(h.state->saves.load(), 2);
        QVERIFY(!h.state->wrongThread.load());
    }
    void reauthorizesImmediatelyBeforeSaving()
    {
        Harness h;
        h.state->revokeDuringBinding = true;
        QCOMPARE(wait(h.api.saveDraft(h.saveRequest(scene("screen-1", "point-1")))).status, 403);
        QCOMPARE(h.state->saves.load(), 0);
        QCOMPARE(h.state->authentications.load(), 2);
    }
    void rejectsPointNodeMismatchAndDanglingLinks()
    {
        Harness h;
        h.state->pointExists = false;
        QCOMPARE(wait(h.api.saveDraft(h.saveRequest(scene("screen-1", "point-1")))).status, 400);
        auto linked = scene();
        auto linkedElement = element(); linkedElement.insert("linkScreenId", "missing-screen");
        linked.insert("elements", QJsonArray{linkedElement});
        QCOMPARE(wait(h.api.saveDraft(h.saveRequest(linked))).status, 400);
        QCOMPARE(h.state->saves.load(), 0);
    }
    void pointOptionsUsePointScopeWithoutChannelEdit()
    {
        Harness h;
        h.state->authorization.bindings = {
            binding("screen.edit", identity::ScopeType::Project, "project-1"),
            binding("point.read", identity::ScopeType::Point, "point-1"),
            binding("point.read", identity::ScopeType::Point, "point-3")};
        auto request = h.request();
        request.query += "&afterPointId=&limit=1";
        auto response = wait(h.api.pointOptions(request));
        QCOMPARE(response.status, 200);
        const auto first = json(response);
        QCOMPARE(first.value("points").toArray().size(), 1);
        QCOMPARE(first.value("points").toArray().first().toObject().value("type").toString(), project::logicalPointTypeName(h.state->points.first().type));
        QCOMPARE(first.value("nextAfterPointId").toString(), QStringLiteral("point-1"));
        QVERIFY(!response.body.contains("point-2"));
        QCOMPARE(first.value("points").toArray().first().toObject().value("nodes").toArray().first().toString(), QStringLiteral("node-1"));
        request.query = "projectId=project-1&revisionId=revision-draft&afterPointId=point-1&limit=1";
        response = wait(h.api.pointOptions(request));
        QCOMPARE(response.status, 200);
        QCOMPARE(json(response).value("points").toArray().first().toObject().value("pointId").toString(), QStringLiteral("point-3"));
        QVERIFY(json(response).value("nextAfterPointId").isNull());
        QCOMPARE(h.state->nodeReads.load(), 2);
    }
    void pointOptionsRecheckAuthorizationAfterNodeLookup()
    {
        Harness h;
        h.state->revokeDuringNodes = true;
        QCOMPARE(wait(h.api.pointOptions(h.request())).status, 403);
    }
    void pointSearchUsesRepositoryCandidatesAndVisibleCursor()
    {
        Harness h;
        const auto seed = h.state->points.first();
        h.state->points.clear();
        for (int n = 0; n < 1203; ++n) {
            auto point = seed;
            point.pointId = QStringLiteral("point-%1").arg(n, 4, 10, QLatin1Char('0'));
            point.name = n >= 1200 ? QStringLiteral("主变 Temp 温度") : QStringLiteral("其他遥信");
            h.state->points.append(point);
        }
        h.state->authorization.bindings = {
            binding("screen.edit", identity::ScopeType::Project, "project-1"),
            binding("point.read", identity::ScopeType::Point, "point-1200"),
            binding("point.read", identity::ScopeType::Point, "point-1202")};
        auto request = h.request();
        request.query += "&search=%20temp%20&limit=1";
        auto response = wait(h.api.pointOptions(request));
        QCOMPARE(response.status, 200);
        QCOMPARE(h.state->lastPointSearch, QStringLiteral("temp"));
        QCOMPARE(h.state->pointSearchReads.load(), 1);
        QCOMPARE(h.state->pointListReads.load(), 0);
        QCOMPARE(json(response).value("points").toArray().first().toObject().value("pointId").toString(), QStringLiteral("point-1200"));
        QCOMPARE(json(response).value("nextAfterPointId").toString(), QStringLiteral("point-1200"));
        QVERIFY(!response.body.contains("point-1201"));
        request.query += "&afterPointId=point-1200";
        response = wait(h.api.pointOptions(request));
        QCOMPARE(response.status, 200);
        QCOMPARE(json(response).value("points").toArray().first().toObject().value("pointId").toString(), QStringLiteral("point-1202"));
        QVERIFY(json(response).value("nextAfterPointId").isNull());
    }
    void pointSearchTreatsWildcardsAndUnicodeAsLiteralText()
    {
        Harness h;
        h.state->points[0].name = QStringLiteral("烟感 A%_!\\B");
        h.state->points[1].name = QStringLiteral("烟感 AXXB");
        QUrlQuery query(h.request().query);
        query.addQueryItem(QStringLiteral("search"), QStringLiteral("  A%_!\\B  "));
        auto request = h.request();
        request.query = query.toString(QUrl::FullyEncoded);
        auto response = wait(h.api.pointOptions(request));
        QCOMPARE(response.status, 200);
        QCOMPARE(json(response).value("points").toArray().size(), 1);
        QCOMPARE(h.state->lastPointSearch, QStringLiteral("A%_!\\B"));
        query.removeAllQueryItems(QStringLiteral("search"));
        query.addQueryItem(QStringLiteral("search"), QStringLiteral("烟感"));
        request.query = query.toString(QUrl::FullyEncoded);
        QCOMPARE(json(wait(h.api.pointOptions(request))).value("points").toArray().size(), 2);
        request.query = h.request().query + QStringLiteral("&search=POINT-3");
        QCOMPARE(json(wait(h.api.pointOptions(request))).value("points").toArray().size(), 1);
        h.state->points[2].name = QStringLiteral("温度 + A&B");
        request.query = h.request().query + QStringLiteral("&search=%E6%B8%A9%E5%BA%A6+%2B+A%26B");
        QCOMPARE(json(wait(h.api.pointOptions(request))).value("points").toArray().size(), 1);
        QCOMPARE(h.state->lastPointSearch, QStringLiteral("温度 + A&B"));
    }
    void pointSearchBoundsUnicodeLengthAndRejectsDuplicateFields()
    {
        Harness h;
        QUrlQuery query(h.request().query);
        query.addQueryItem(QStringLiteral("search"), QString(128, QChar(0x6e29)));
        auto request = h.request();
        request.query = query.toString(QUrl::FullyEncoded);
        QCOMPARE(wait(h.api.pointOptions(request)).status, 200);
        QCOMPARE(h.state->pointSearchReads.load(), 1);
        query.removeAllQueryItems(QStringLiteral("search"));
        query.addQueryItem(QStringLiteral("search"), QString(129, QChar(0x6e29)));
        request.query = query.toString(QUrl::FullyEncoded);
        QCOMPARE(wait(h.api.pointOptions(request)).status, 400);
        request.query = h.request().query + QStringLiteral("&search=one&search=two");
        QCOMPARE(wait(h.api.pointOptions(request)).status, 400);
        request.query = h.request().query + QStringLiteral("&search=%20%20");
        QCOMPARE(wait(h.api.pointOptions(request)).status, 200);
        QCOMPARE(h.state->pointSearchReads.load(), 1);
        QCOMPARE(h.state->pointListReads.load(), 1);
    }
    void pointSearchRetainsScanBudgetAndRevocationChecks()
    {
        Harness h;
        const auto seed = h.state->points.first();
        h.state->points.clear();
        for (int n = 0; n < 1001; ++n) {
            auto point = seed;
            point.pointId = QStringLiteral("point-%1").arg(n, 4, 10, QLatin1Char('0'));
            point.name = QStringLiteral("匹配");
            h.state->points.append(point);
        }
        h.state->authorization.bindings = {
            binding("screen.edit", identity::ScopeType::Project, "project-1"),
            binding("point.read", identity::ScopeType::Point, "point-1000")};
        auto request = h.request();
        request.query += QStringLiteral("&search=") + QString::fromLatin1(QUrl::toPercentEncoding(QStringLiteral("匹配")));
        auto response = wait(h.api.pointOptions(request));
        QCOMPARE(response.status, 503);
        QVERIFY(response.body.contains("SCREEN_POINT_SCAN_LIMIT"));
        QVERIFY(!response.body.contains("point-0000"));
        QCOMPARE(h.state->pointSearchReads.load(), 10);
        h.state->authorization.bindings.append(binding("point.read", identity::ScopeType::Project, "project-1"));
        h.state->revokeDuringNodes = true;
        QCOMPARE(wait(h.api.pointOptions(request)).status, 403);
    }
    void pointSearchRejectsBackendResultsOutsideRequestedSearch()
    {
        Harness h;
        h.state->ignorePointSearch = true;
        auto request = h.request();
        request.query += "&search=missing";
        auto response = wait(h.api.pointOptions(request));
        QCOMPARE(response.status, 503);
        QVERIFY(!response.body.contains("point-1"));
    }
    void mapsRepositoryConflictAndUnknownCommitWithoutInternalDetails()
    {
        Harness h;
        h.state->conflictOnSave = true;
        QCOMPARE(wait(h.api.saveDraft(h.saveRequest())).status, 409);
        h.state->conflictOnSave = false;
        h.state->unknownCommit = true;
        const auto response = wait(h.api.saveDraft(h.saveRequest()));
        QCOMPARE(response.status, 503);
        QVERIFY(response.body.contains("SCREEN_SAVE_RESULT_UNKNOWN"));
        QVERIFY(!response.body.contains("sensitive SQL path"));
        QCOMPARE(h.state->saves.load(), 0);
    }
    void boundedCapacityRejectsOverflowAndResumesAfterStop()
    {
        Harness h;
        QSemaphore gate;
        h.state->gate = &gate;
        QList<QFuture<transport::HttpResponse>> futures;
        for (int i = 0; i < app::ScreenHttpApi::MaximumInFlight; ++i) futures.append(h.api.draft(h.request()));
        QCOMPARE(wait(h.api.draft(h.request())).status, 503);
        QCOMPARE(h.api.rejectedCount(), quint64(1));
        gate.release(app::ScreenHttpApi::MaximumInFlight);
        for (const auto &future : futures) QCOMPARE(wait(future).status, 200);
        h.api.stop();
        QCOMPARE(wait(h.api.draft(h.request())).status, 503);
        h.state->gate = nullptr;
        h.api.resume();
        QCOMPARE(wait(h.api.draft(h.request())).status, 200);
    }
};
QTEST_GUILESS_MAIN(ScreenHttpApiTest)
#include "test_screen_http_api.moc"
