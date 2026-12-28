#include "powercommscada/app/EquipmentHttpApi.h"
#include "powercommscada/identity/Session.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMutexLocker>
#include <QSemaphore>
#include <QTest>
#include <QThread>

#include <atomic>
#include <memory>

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
    QString projectScheme = QStringLiteral("auxiliary");
    QString schemeRevisionRead;
    bool unknownCommit = false;
    bool failBeforeCommit = false;
    project::Project project;
    project::ProjectRevision draft;
    project::ProjectRevision published;
    QHash<QString, equipment::EquipmentDirectoryRecord> directories;
    QHash<QString, equipment::EquipmentOperationRecord> operations;
    std::atomic<int> factories{0};
    std::atomic<int> saves{0};
    std::atomic<int> authentications{0};
    std::atomic<int> commitAuthorizationChecks{0};
    std::atomic<bool> wrongThread{false};
    QThread *mainThread = QThread::currentThread();
    QSemaphore *gate = nullptr;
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
{ return {"equipment.read", "equipment.edit", "project.edit", "project.structure.edit", "point.read", "point.edit"}; }

equipment::EquipmentDirectory directory(QString name = QStringLiteral("草稿设备"))
{
    equipment::EquipmentDirectory result;
    result.projectId = "project-1";
    result.auxiliaryModules=QStringList{"fire", "environment"};
    result.stations.append({"station-1", std::move(name), "", ""});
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

class EquipmentBackend final : public app::IEquipmentHttpBackend
{
public:
    persistence::DbResult<QString> projectScheme(QStringView, QStringView revisionId) override {
        QMutexLocker lock(&m_state->mutex);
        m_state->schemeRevisionRead=revisionId.toString();
        return okay(m_state->projectScheme);
    }
    explicit EquipmentBackend(std::shared_ptr<State> state)
        : m_state(std::move(state)), m_thread(QThread::currentThread())
    {
        ++m_state->factories;
        if (m_thread == m_state->mainThread) m_state->wrongThread = true;
        if (m_state->gate) m_state->gate->acquire();
    }
    ~EquipmentBackend() override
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
    persistence::DbResult<std::optional<equipment::EquipmentDirectoryRecord>> find(QStringView project, QStringView revision) override
    {
        QMutexLocker lock(&m_state->mutex);
        std::optional<equipment::EquipmentDirectoryRecord> found;
        if (project == QStringLiteral("project-1") && m_state->directories.contains(revision.toString()))
            found = m_state->directories.value(revision.toString());
        if (m_state->revokeOnRead) m_state->authorization.bindings.clear();
        if (m_state->changeRevisionOnRead) ++m_state->draft.rowVersion;
        return okay(found);
    }
    persistence::DbResult<equipment::EquipmentSaveResult> save(
        const equipment::EquipmentDirectoryRecord &candidate, quint64 expectedDirectory,
        quint64 expectedRevision, QStringView operation, QStringView actor,
        std::function<bool()> authorize) override
    {
        if (m_state->revokeBeforeCommit) {
            QMutexLocker lock(&m_state->mutex);
            m_state->authorization.bindings.clear();
        }
        ++m_state->commitAuthorizationChecks;
        if (!authorize || !authorize()) return error<equipment::EquipmentSaveResult>(persistence::DbErrorCode::PermissionDenied);
        QMutexLocker lock(&m_state->mutex);
        const auto fingerprint = QCryptographicHash::hash(QJsonDocument(QJsonObject{
            {"project", candidate.projectId}, {"revision", candidate.revisionId}, {"actor", actor.toString()},
            {"directoryVersion", QString::number(expectedDirectory)}, {"revisionVersion", QString::number(expectedRevision)},
            {"content", QString::fromLatin1(candidate.sha256.toHex())}}).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256);
        const auto receipt = [](const equipment::EquipmentOperationRecord &record, bool replayed) {
            return equipment::EquipmentSaveResult{record.projectId, record.revisionId, record.operationId,
                record.directoryRowVersion, record.revisionRowVersion, record.contentSha256, replayed};
        };
        if (m_state->operations.contains(operation.toString())) {
            const auto stored = m_state->operations.value(operation.toString());
            if (stored.actorUserId != actor || stored.requestSha256 != fingerprint)
                return error<equipment::EquipmentSaveResult>(persistence::DbErrorCode::Conflict);
            return okay(receipt(stored, true));
        }
        if (m_state->failBeforeCommit) return error<equipment::EquipmentSaveResult>(persistence::DbErrorCode::Unavailable);
        if (candidate.projectId != m_state->project.projectId || candidate.revisionId != m_state->draft.revisionId
            || expectedRevision != m_state->draft.rowVersion
            || expectedDirectory != m_state->directories.value(candidate.revisionId).rowVersion)
            return error<equipment::EquipmentSaveResult>(persistence::DbErrorCode::Conflict);
        ++m_state->saves;
        auto saved = candidate;
        saved.rowVersion = expectedDirectory + 1;
        m_state->directories.insert(saved.revisionId, saved);
        ++m_state->draft.rowVersion;
        equipment::EquipmentOperationRecord record{saved.projectId, saved.revisionId, operation.toString(), actor.toString(),
            fingerprint, saved.sha256, saved.rowVersion, m_state->draft.rowVersion, QDateTime::currentDateTimeUtc()};
        m_state->operations.insert(record.operationId, record);
        if (m_state->revokeAfterCommit) m_state->authorization.bindings.clear();
        if (m_state->unknownCommit) return error<equipment::EquipmentSaveResult>(persistence::DbErrorCode::CommitResultUnknown);
        return okay(receipt(record, false));
    }
    persistence::DbResult<std::optional<equipment::EquipmentOperationRecord>> operation(QStringView project, QStringView operation) override
    {
        QMutexLocker lock(&m_state->mutex);
        if (project == QStringLiteral("project-1") && m_state->operations.contains(operation.toString()))
            return okay(std::optional{m_state->operations.value(operation.toString())});
        return okay(std::optional<equipment::EquipmentOperationRecord>{});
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
    app::EquipmentHttpApi api{auth, policy, [state = state] { return std::make_unique<EquipmentBackend>(state); }};
    Harness() { if (!auth.start()) qFatal("authentication worker failed to start"); }
    ~Harness() { api.stop(); auth.stop(); }
    transport::HttpRequest request(bool save = false, bool published = false)
    {
        transport::HttpRequest result;
        result.method = save ? "PUT" : "GET";
        result.path = published ? "/api/v1/equipment/published" : "/api/v1/equipment/draft";
        result.headers.insert("cookie", QString::fromLatin1(app::session_http::kSessionCookieName) + u'=' + state->session.rawToken);
        result.headers.insert("origin", "https://scada.example.com");
        result.headers.insert("x-csrf-token", QString::fromLatin1(app::session_http::csrfToken(state->session.rawToken.toLatin1())));
        result.headers.insert("content-type", "application/json");
        if (!save) result.query = published ? "projectId=project-1" : "projectId=project-1&revisionId=revision-draft";
        return result;
    }
    transport::HttpRequest saveRequest(equipment::EquipmentDirectory model = directory(),
        QString operation = QStringLiteral("operation-1"), QString revision = QStringLiteral("4"), QString current = QStringLiteral("0"))
    {
        auto result = request(true);
        result.body = QJsonDocument(QJsonObject{{"schemaVersion", 1}, {"projectId", "project-1"}, {"revisionId", "revision-draft"},
            {"expectedRevisionRowVersion", revision}, {"expectedDirectoryRowVersion", current}, {"operationId", operation},
            {"directory", equipment::equipmentDirectoryToJson(model)}}).toJson(QJsonDocument::Compact);
        return result;
    }
    transport::HttpRequest operationRequest(QString id = QStringLiteral("operation-1"))
    {
        auto result = request();
        result.path = "/api/v1/equipment/operations";
        result.query = "projectId=project-1&operationId=" + id;
        return result;
    }
    void addDirectory(QString revision, equipment::EquipmentDirectory model)
    {
        equipment::EquipmentDirectoryRecord record;
        record.projectId = model.projectId;
        record.revisionId = revision;
        record.rowVersion = 1;
        record.directoryJson = equipment::encodeEquipmentDirectory(model);
        record.sha256 = QCryptographicHash::hash(record.directoryJson, QCryptographicHash::Sha256);
        state->directories.insert(revision, record);
    }
};

transport::HttpResponse wait(QFuture<transport::HttpResponse> future)
{ future.waitForFinished(); return future.result(); }
QJsonObject json(const transport::HttpResponse &response)
{ return QJsonDocument::fromJson(response.body).object(); }
}  // namespace

class EquipmentHttpApiTest final : public QObject
{
    Q_OBJECT
private slots:

    void projectTemplateLibraryNeedsSameGrantAndRuntimeOmitsDefinitions()
    {
        Harness h;auto model=directory();QJsonObject definition{{"schemaVersion",1},{"name","工程模板"},{"category","general"},{"attributeDefinitions",QJsonArray{}},{"slots",QJsonArray{}},{"roles",QJsonArray{}},{"suggestions",QJsonArray{}}};
        const auto hash=equipment::projectTemplateDefinitionDigest(definition);
        model.projectTemplates=QJsonObject{{"schemaVersion",1},{"versions",QJsonArray{QJsonObject{{"templateId","template"},{"versionId",hash},{"disabled",false},{"definition",definition}}}}};
        QCOMPARE(wait(h.api.saveDraft(h.saveRequest(model))).status,403);
        h.state->authorization.bindings={binding(allPermissions()),binding({"equipment.template.edit","equipment.template.read"})};
        QCOMPARE(wait(h.api.saveDraft(h.saveRequest(model))).status,403);
        h.state->authorization.bindings={binding(allPermissions()+QStringList{"equipment.template.edit","equipment.template.read"})};
        QCOMPARE(wait(h.api.saveDraft(h.saveRequest(model))).status,200);
        h.state->authorization.bindings={binding(allPermissions())};
        QCOMPARE(wait(h.api.draft(h.request())).status,403);
        QCOMPARE(wait(h.api.saveDraft(h.saveRequest(model,"blind-template-save","5","1"))).status,403);
        h.addDirectory("revision-live",model);
        auto published=wait(h.api.published(h.request(false,true)));QCOMPARE(published.status,200);
        QVERIFY(!json(published)["directory"].toObject().contains("projectTemplates"));
        auto apps=h.saveRequest(model,"with-policies","5","1");auto body=QJsonDocument::fromJson(apps.body).object();body["templateApplications"]=QJsonArray{QJsonObject{{"mode","alarm"}}};apps.body=QJsonDocument(body).toJson(QJsonDocument::Compact);
        h.state->authorization.bindings={binding(allPermissions()+QStringList{"equipment.template.read"})};
        QCOMPARE(wait(h.api.saveDraft(apps)).status,403);
    }

    void pinnedTemplatesUseCurrentDirectoryAuthorizationAndRejectUnknownVersions()
    {
        Harness h; auto model = directory();
        equipment::Equipment e; e.equipmentId = "water"; e.stationId = "station-1";
        e.name = "水浸"; e.category = "aux.water.v2";
        e.pointSlots.append({"alarm", "人工槽名", {equipment::PointSemantic::SinglePoint}, "", false});
        e.cardTemplate = equipment::CardTemplateInstance{"water", 2, {{"alarm", "alarm", false}}};
        model.equipment.append(e);
        QCOMPARE(wait(h.api.saveDraft(h.saveRequest(model))).status, 200);
        const auto read = wait(h.api.draft(h.request())); QCOMPARE(read.status, 200);
        const auto pin = json(read)["directory"].toObject()["equipment"].toArray()[0].toObject()["cardTemplate"].toObject();
        QCOMPARE(pin["version"].toInt(), 2); QCOMPARE(pin["roles"].toArray()[0].toObject()["activeValue"], QJsonValue(false));
        h.state->authorization.bindings = {binding({"equipment.read"}), binding({"point.read", "project.edit", "point.edit"})};
        QCOMPARE(wait(h.api.draft(h.request())).status, 403);
        QCOMPARE(wait(h.api.saveDraft(h.saveRequest(model))).status, 403);
        Harness invalid; model.equipment[0].cardTemplate->version = 3;
        QCOMPARE(wait(invalid.api.saveDraft(invalid.saveRequest(model))).status, 400);
        QCOMPARE(invalid.state->saves.load(), 0);
    }
    void auxiliarySpatialUsesDirectoryAuthorizationAndOnlyPublishesWithRevision()
    {
        Harness h;
        auto model = directory();
        equipment::Equipment pump;
        pump.equipmentId = "pump";
        pump.stationId = "station-1";
        pump.name = "排水泵";
        pump.category = "water";
        model.equipment.append(pump);
        h.addDirectory("revision-live", model);
        model.equipment.first().auxiliarySpatial = equipment::AuxiliarySpatial{pump.stationId,
            "graph_studio.auxiliary.water", "1.0.0", QString(64, u'a'), "drain_pump"};
        h.state->authorization.bindings = {binding({"equipment.edit", "equipment.read"}),
            binding({"project.edit", "project.structure.edit", "point.edit", "point.read"})};
        QCOMPARE(wait(h.api.saveDraft(h.saveRequest(model))).status, 403);
        QCOMPARE(h.state->saves.load(), 0);
        h.state->authorization.bindings = {binding(allPermissions())};
        QCOMPARE(wait(h.api.saveDraft(h.saveRequest(model))).status, 200);
        const auto draft = wait(h.api.draft(h.request()));
        QCOMPARE(draft.status, 200);
        QCOMPARE(json(draft)["directory"].toObject(), equipment::equipmentDirectoryToJson(model));
        const auto published = wait(h.api.published(h.request(false, true)));
        QCOMPARE(published.status, 200);
        QVERIFY(!published.body.contains("auxiliarySpatial"));
        h.addDirectory("revision-live", model);
        const auto updated = wait(h.api.published(h.request(false, true)));
        QCOMPARE(updated.status, 200);
        QCOMPARE(json(updated)["directory"].toObject(), equipment::equipmentDirectoryToJson(model));

        model.equipment.first().auxiliarySpatial.reset();
        QCOMPARE(wait(h.api.saveDraft(h.saveRequest(model, "stale", "5", "0"))).status, 409);
        h.state->authorization.bindings = {binding(allPermissions(), identity::ScopeType::Equipment, "pump")};
        QCOMPARE(wait(h.api.saveDraft(h.saveRequest(model, "unlink", "5", "1"))).status, 403);
        QCOMPARE(h.state->saves.load(), 1);
        h.state->authorization.bindings = {binding(allPermissions())};
        h.state->revokeOnRead = true;
        const auto denied = wait(h.api.published(h.request(false, true)));
        QCOMPARE(denied.status, 403);
        QVERIFY(!denied.body.contains("auxiliarySpatial"));
        QVERIFY(!denied.body.contains("drain_pump"));
    }
    void specializedMonitoringUsesExistingSaveAndReadAuthorization()
    {
        Harness h;
        auto model = directory();
        equipment::Equipment e; e.equipmentId = "controller"; e.stationId = "station-1";
        e.name = "消防主机"; e.category = "fire";
        e.pointSlots.append({"fire", "arbitrary name", {equipment::PointSemantic::SinglePoint}, "", false});
        equipment::AuxiliaryMonitoring m; m.profileId = "fireController";
        m.signalBindings.append({"fire", "fire", false}); e.auxiliaryMonitoring = m;
        model.equipment.append(e);
        const auto response = wait(h.api.saveDraft(h.saveRequest(model)));
        QCOMPARE(response.status, 200);
        const auto read = wait(h.api.draft(h.request()));
        QCOMPARE(read.status, 200);
        const auto stored = json(read)["directory"].toObject()["equipment"].toArray()[0].toObject()["auxiliaryMonitoring"].toObject();
        QCOMPARE(stored["profileId"].toString(), QString("fireController"));
        QCOMPARE(stored["signals"].toArray()[0].toObject()["activeValue"], QJsonValue(false));
        h.state->authorization.bindings = {binding({"equipment.read"}), binding({"point.read", "project.edit", "point.edit"})};
        QCOMPARE(wait(h.api.draft(h.request())).status, 403);
        h.state->authorization.bindings = {binding(allPermissions())};
        h.state->revokeOnRead = true;
        const auto deniedRead = wait(h.api.draft(h.request()));
        QCOMPARE(deniedRead.status, 403); QVERIFY(!deniedRead.body.contains("auxiliaryMonitoring"));
        Harness invalid;
        model.equipment[0].auxiliaryMonitoring->signalBindings[0].activeValue.reset();
        QCOMPARE(wait(invalid.api.saveDraft(invalid.saveRequest(model))).status, 400);
        QCOMPARE(invalid.state->saves.load(), 0);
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
    void oldEmptyDirectoryAndPublishedReadStaySeparate()
    {
        Harness h;
        auto response = wait(h.api.draft(h.request()));
        QCOMPARE(response.status, 200);
        QCOMPARE(json(response).value("rowVersion").toString(), QStringLiteral("0"));
        QVERIFY(!json(response).contains("projectScheme"));
        QVERIFY(h.state->schemeRevisionRead.isEmpty());
        QVERIFY(json(response).value("directory").toObject().value("stations").toArray().isEmpty());
        h.addDirectory("revision-live", directory(QStringLiteral("运行设备")));
        h.addDirectory("revision-draft", directory(QStringLiteral("草稿设备")));
        response = wait(h.api.published(h.request(false, true)));
        QCOMPARE(response.status, 200);
        QCOMPARE(json(response).value("revisionId").toString(), QStringLiteral("revision-live"));
        QCOMPARE(json(response).value("projectScheme").toString(), QStringLiteral("auxiliary"));
        QCOMPARE(h.state->schemeRevisionRead,QStringLiteral("revision-live"));
        QCOMPARE(json(response).value("directory").toObject().value("auxiliaryPresentation").toObject().value("enabledModules").toArray(), (QJsonArray{"fire", "environment"}));
        QVERIFY(response.body.contains(QStringLiteral("运行设备").toUtf8()));
        QVERIFY(!response.body.contains(QStringLiteral("草稿设备").toUtf8()));
        auto request = h.request(false, true);
        request.query += "&revisionId=revision-draft";
        QCOMPARE(wait(h.api.published(request)).status, 400);
        request = h.request();
        request.query = "projectId=project-1&revisionId=revision-live";
        QCOMPARE(wait(h.api.draft(request)).status, 409);
        h.state->draft.basedOnRevisionId = "old-live";
        QCOMPARE(wait(h.api.draft(h.request())).status, 409);
    }
    void presentationSchemeIsValidatedAndDoesNotChangeAuthorization()
    {
        Harness h;
        for(const auto &scheme:QStringList{"auxiliary","central","forward","custom"}){
            h.state->projectScheme=scheme;
            const auto response=wait(h.api.published(h.request(false,true)));
            QCOMPARE(response.status,200);QCOMPARE(json(response).value("projectScheme").toString(),scheme);
        }
        h.state->projectScheme="invalid";
        QCOMPARE(wait(h.api.published(h.request(false,true))).status,503);
        h.state->authorization.bindings={binding({"equipment.read"}),binding({"point.read"})};
        QCOMPARE(wait(h.api.published(h.request(false,true))).status,403);
    }
    void saveReturnsDurableReceiptAndReplaysOldResultAfterNewerSaves()
    {
        Harness h;
        const auto request = h.saveRequest();
        auto response = wait(h.api.saveDraft(request));
        QCOMPARE(response.status, 200);
        QCOMPARE(json(response).value("directoryRowVersion").toString(), QStringLiteral("1"));
        QCOMPARE(json(response).value("revisionRowVersion").toString(), QStringLiteral("5"));
        QVERIFY(!json(response).value("replayed").toBool());
        QVERIFY(!json(response).contains("directory"));
        response = wait(h.api.saveDraft(h.saveRequest(directory(QStringLiteral("新草稿")), "operation-2", "5", "1")));
        QCOMPARE(response.status, 200);
        response = wait(h.api.saveDraft(request));
        QCOMPARE(response.status, 200);
        QVERIFY(json(response).value("replayed").toBool());
        QCOMPARE(json(response).value("directoryRowVersion").toString(), QStringLiteral("1"));
        QCOMPARE(json(response).value("revisionRowVersion").toString(), QStringLiteral("5"));
        QCOMPARE(h.state->saves.load(), 2);
        QCOMPARE(h.state->project.activeRevisionId, QStringLiteral("revision-live"));
        QCOMPARE(wait(h.api.saveDraft(h.saveRequest(directory(QStringLiteral("偷换内容"))))).status, 409);
        QCOMPARE(wait(h.api.saveDraft(h.saveRequest(directory(), "operation-3"))).status, 409);
        QVERIFY(!h.state->wrongThread.load());
    }
    void commitRechecksCurrentAuthorizationAndReadRechecksBeforeResponse()
    {
        Harness h;
        h.state->revokeBeforeCommit = true;
        QCOMPARE(wait(h.api.saveDraft(h.saveRequest())).status, 403);
        QCOMPARE(h.state->saves.load(), 0);
        QCOMPARE(h.state->commitAuthorizationChecks.load(), 1);
        QVERIFY(h.state->directories.isEmpty());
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
        h.state->authorization.bindings = {binding({"equipment.read", "point.read"})};
        QCOMPARE(wait(h.api.operation(h.operationRequest())).status, 403);
    }
    void authorizationLostAfterCommitPreservesUnknownReceiptForLaterVerification()
    {
        Harness h;
        h.state->revokeAfterCommit = true;
        const auto response = wait(h.api.saveDraft(h.saveRequest()));
        QCOMPARE(response.status, 503);
        QVERIFY(response.body.contains("EQUIPMENT_SAVE_RESULT_UNKNOWN"));
        QVERIFY(!response.body.contains("contentSha256"));
        QVERIFY(!response.body.contains("directoryRowVersion"));
        QCOMPARE(h.state->commitAuthorizationChecks.load(), 1);
        QCOMPARE(h.state->saves.load(), 1);
        QCOMPARE(h.state->operations.size(), 1);
        QCOMPARE(h.state->draft.rowVersion, quint64(5));
        QCOMPARE(wait(h.api.operation(h.operationRequest())).status, 403);
        h.state->authorization.bindings = {binding(allPermissions())};
        const auto verified = wait(h.api.operation(h.operationRequest()));
        QCOMPARE(verified.status, 200);
        QCOMPARE(json(verified).value("operationId").toString(), QStringLiteral("operation-1"));
        QCOMPARE(json(verified).value("directoryRowVersion").toString(), QStringLiteral("1"));
        QCOMPARE(h.state->saves.load(), 1);
    }
    void unknownCommitIsQueryableAndNeverLeaksInternalError()
    {
        Harness h;
        h.state->unknownCommit = true;
        const auto response = wait(h.api.saveDraft(h.saveRequest()));
        QCOMPARE(response.status, 503);
        QVERIFY(response.body.contains("EQUIPMENT_SAVE_RESULT_UNKNOWN"));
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
        for (const auto &field : {"expectedRevisionRowVersion", "expectedDirectoryRowVersion"}) {
            request = h.saveRequest();
            body = QJsonDocument::fromJson(request.body).object();
            body[field] = body[field].toString() + QLatin1Char('\n');
            request.body = QJsonDocument(body).toJson(QJsonDocument::Compact);
            QCOMPARE(wait(h.api.saveDraft(request)).status, 400);
        }
        request = h.saveRequest();
        request.body.append(QByteArray(app::EquipmentHttpApi::MaximumBodyBytes, ' '));
        QCOMPARE(wait(h.api.saveDraft(request)).status, 400);
        request = h.request();
        request.query += "&projectId=project-1";
        QCOMPARE(wait(h.api.draft(request)).status, 400);
        request = h.request();
        request.query += "&trustedStation=station-1";
        QCOMPARE(wait(h.api.draft(request)).status, 400);
        QCOMPARE(h.state->factories.load(), 0);
    }
    void boundedQueueRejectsOverflowAndCanResume()
    {
        Harness h;
        QSemaphore gate;
        h.state->gate = &gate;
        QList<QFuture<transport::HttpResponse>> futures;
        for (int i = 0; i < app::EquipmentHttpApi::MaximumInFlight; ++i) futures.append(h.api.draft(h.request()));
        QCOMPARE(wait(h.api.draft(h.request())).status, 503);
        QCOMPARE(h.api.rejectedCount(), quint64(1));
        gate.release(app::EquipmentHttpApi::MaximumInFlight);
        for (const auto &future : futures) QCOMPARE(wait(future).status, 200);
        h.api.stop();
        QCOMPARE(wait(h.api.draft(h.request())).status, 503);
        h.state->gate = nullptr;
        h.api.resume();
        QCOMPARE(wait(h.api.draft(h.request())).status, 200);
        QVERIFY(!h.state->wrongThread.load());
    }
};

QTEST_GUILESS_MAIN(EquipmentHttpApiTest)
#include "test_equipment_http_api.moc"
