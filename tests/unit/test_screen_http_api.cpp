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
    std::optional<screens::ScreenBatchOperation> operation;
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
        for(const auto &entry:r.screens)results.append(QJsonObject{{"screenId",entry.screen.screenId},{"rowVersion",QString::number(entry.expectedRowVersion+1)}});
        ++m_state->saves;m_state->operation=screens::ScreenBatchOperation{r.actorUserId,QString(64,'a'),QJsonObject{{"schemaVersion",1},{"projectId",r.projectId},{"revisionId",r.revisionId},{"operationId",r.operationId},{"revisionRowVersion","6"},{"screens",results}}};return okay(*m_state->operation);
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
        h.state->authorization.bindings.clear();
        QCOMPARE(wait(h.api.locationPublished(h.request(false,true,"location-1"))).status,403);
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
        auto binding=e["binding"].toObject();binding["property"]="state";binding["unit"]="";binding["states"]=QJsonArray{};e["binding"]=binding;
        value["elements"]=QJsonArray{e};value["collector"]=QJsonObject{{"schemaVersion",1},{"stationName","测试站"},{"source","configured"},{"requiredElementIds",QJsonArray{}},{"devices",QJsonArray{QJsonObject{{"key","device-1"},{"code","A01"},{"line","A"},{"branchBox",""},{"groupId","group-1"},{"anchorId","element-1"},{"detailElementIds",QJsonArray{}}}}}};
        h.addRecord("revision-live",value);
        project::LogicalPoint point;point.projectId="project-1";point.revisionId="revision-live";point.pointId="point-1";point.type=project::LogicalPointType::SinglePoint;point.name="开关";
        point.stateSemantics=project::SinglePointStateSemantics{QStringLiteral("合"),QStringLiteral("分")};h.state->points.append(point);
        auto response=wait(h.api.published(h.request(false,true,"screen-1")));QCOMPARE(response.status,200);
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
