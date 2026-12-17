#include "powercommscada/app/ScreenHttpApi.h"

#include "powercommscada/business/auxiliary/LocationDrawingNames.h"
#include "powercommscada/identity/Authorization.h"
#include "powercommscada/persistence/mysql/MySqlChannelRepository.h"
#include "powercommscada/persistence/mysql/MySqlLogicalPointRepository.h"
#include "powercommscada/persistence/mysql/MySqlProjectRepository.h"
#include "powercommscada/persistence/mysql/MySqlProjectRevisionRepository.h"
#include "powercommscada/persistence/mysql/MySqlScreenSceneRepository.h"
#include "powercommscada/screens/IScreenSceneRepository.h"

#include <QDeadlineTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QMutexLocker>
#include <QPromise>
#include <QRegularExpression>
#include <QRunnable>
#include <QThread>
#include <QUrlQuery>
#include <limits>
#include <cmath>

namespace powercommscada::app {
using namespace session_http;
namespace {
using persistence::DbResult;

bool validId(const QString &value)
{
    static const QRegularExpression pattern(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    return pattern.match(value).hasMatch();
}

struct ScreenRequest
{
    QString operationId;
    QList<screens::ScreenBatchEntry> batchScreens;
    QString projectId;
    QString revisionId;
    QString screenId;
    quint64 expectedRevision = 0;
    quint64 expectedScreen = 0;
    QJsonObject scene;
    QString afterPointId;
    QString search;
    int limit = 50;
    QMap<QString, std::optional<history::HistoryRecordPolicy>> historyChanges;
};

std::optional<ScreenRequest> parseRequest(const transport::HttpRequest &request,
                                         bool published, bool save, bool pointList, bool batch = false, bool historySelection = false)
{
    ScreenRequest result;
    if (historySelection && save) {
        if (!request.query.isEmpty() || !contentTypeIsJson(request) || request.body.isEmpty()
            || request.body.size() > history::MaximumHistorySelectionWriteBytes) return std::nullopt;
        QJsonParseError parseError;
        const auto document = QJsonDocument::fromJson(request.body, &parseError);
        if (parseError.error != QJsonParseError::NoError || !document.isObject()) return std::nullopt;
        const auto object = document.object();
        const QSet<QString> keys{"schemaVersion","projectId","revisionId","operationId","expectedRevisionRowVersion","changes"};
        if (object.size() != keys.size() || object.value("schemaVersion") != QJsonValue(1)) return std::nullopt;
        for (auto it = object.begin(); it != object.end(); ++it) if (!keys.contains(it.key())) return std::nullopt;
        result.projectId = object.value("projectId").toString(); result.revisionId = object.value("revisionId").toString();
        result.operationId = object.value("operationId").toString();
        const auto version = object.value("expectedRevisionRowVersion").toString(); bool ok = false;
        result.expectedRevision = version.toULongLong(&ok);
        if (!ok || !result.expectedRevision || result.expectedRevision == std::numeric_limits<quint64>::max()
            || version != QString::number(result.expectedRevision) || !validId(result.projectId)
            || !validId(result.revisionId) || !validId(result.operationId) || !object.value("changes").isArray()) return std::nullopt;
        const auto changes = object.value("changes").toArray();
        if (changes.isEmpty() || changes.size() > history::MaximumHistorySelectionChanges) return std::nullopt;
        for (const auto &value : changes) {
            if (!value.isObject()) return std::nullopt;
            const auto entry = value.toObject(); const auto pointId = entry.value("pointId").toString();
            if (entry.size() != 2 || !entry.contains("historyPolicy") || !validId(pointId) || result.historyChanges.contains(pointId)) return std::nullopt;
            if (entry.value("historyPolicy").isNull()) result.historyChanges.insert(pointId, std::nullopt);
            else {
                if (!entry.value("historyPolicy").isObject()) return std::nullopt;
                history::HistoryRecordPolicy policy;
                if (!project::decodeHistoryRecordPolicy(QJsonDocument(entry.value("historyPolicy").toObject()).toJson(QJsonDocument::Compact), &policy)) return std::nullopt;
                result.historyChanges.insert(pointId, policy);
            }
        }
        return result;
    }
    if (batch) {
        if (save) {
            if (!request.query.isEmpty() || !contentTypeIsJson(request) || request.body.size()>8*1024*1024 || request.body.isEmpty()) return std::nullopt;
            const auto doc=QJsonDocument::fromJson(request.body);if(!doc.isObject())return std::nullopt;const auto o=doc.object();
            if(o.size()!=6||o["schemaVersion"]!=QJsonValue(1)||!o["screens"].isArray()||o["screens"].toArray().isEmpty()||o["screens"].toArray().size()>16)return std::nullopt;
            result.projectId=o["projectId"].toString();result.revisionId=o["revisionId"].toString();result.operationId=o["operationId"].toString();
            bool ok=false;const auto version=o["expectedRevisionRowVersion"].toString();result.expectedRevision=version.toULongLong(&ok);
            if(!ok||!result.expectedRevision||version!=QString::number(result.expectedRevision))return std::nullopt;
            QSet<QString> ids;for(const auto &v:o["screens"].toArray()){
                const auto entry=v.toObject();if(entry.size()!=2||!entry["scene"].isObject())return std::nullopt;
                QJsonObject scene;const auto bytes=QJsonDocument(entry["scene"].toObject()).toJson(QJsonDocument::Compact);
                if(!screens::decodeScreenScene(bytes,&scene)||scene["projectId"]!=result.projectId)return std::nullopt;
                const auto id=scene["screenId"].toString();if(ids.contains(id))return std::nullopt;ids.insert(id);
                const auto text=entry["expectedScreenRowVersion"].toString();const auto row=text.toULongLong(&ok);if(!ok||text!=QString::number(row)||row==std::numeric_limits<quint64>::max())return std::nullopt;
                result.batchScreens.append({{result.projectId,result.revisionId,id,row+1,bytes},row});
            }
        } else {
            if(!request.body.isEmpty()||request.query.size()>512)return std::nullopt;
            const auto fields=QUrlQuery(request.query).queryItems(QUrl::FullyDecoded);QSet<QString> seen;
            for(const auto &f:fields){if(seen.contains(f.first))return std::nullopt;seen.insert(f.first);if(f.first=="projectId")result.projectId=f.second;else if(f.first=="operationId")result.operationId=f.second;else return std::nullopt;}
        }
        if(!validId(result.projectId)||!validId(result.operationId)||(save&&!validId(result.revisionId)))return std::nullopt;
        return result;
    }
    if (save) {
        if (!request.query.isEmpty() || !contentTypeIsJson(request)
            || request.body.isEmpty() || request.body.size() > ScreenHttpApi::MaximumBodyBytes)
            return std::nullopt;
        QJsonParseError error;
        const auto document = QJsonDocument::fromJson(request.body, &error);
        if (error.error != QJsonParseError::NoError || !document.isObject()) return std::nullopt;
        const auto object = document.object();
        const QSet<QString> keys{QStringLiteral("schemaVersion"), QStringLiteral("projectId"),
            QStringLiteral("revisionId"), QStringLiteral("expectedRevisionRowVersion"),
            QStringLiteral("expectedScreenRowVersion"), QStringLiteral("scene")};
        if (object.size() != keys.size() || object.value(QStringLiteral("schemaVersion")) != QJsonValue(1))
            return std::nullopt;
        for (auto it = object.begin(); it != object.end(); ++it)
            if (!keys.contains(it.key())) return std::nullopt;
        result.projectId = object.value(QStringLiteral("projectId")).toString();
        result.revisionId = object.value(QStringLiteral("revisionId")).toString();
        static const QRegularExpression version(QStringLiteral("^(0|[1-9][0-9]*)$"));
        const auto parseVersion = [&](const QString &key, quint64 *output) {
            const auto value = object.value(key);
            if (!value.isString() || !version.match(value.toString()).hasMatch()) return false;
            bool okay = false;
            *output = value.toString().toULongLong(&okay);
            return okay;
        };
        if (!parseVersion(QStringLiteral("expectedRevisionRowVersion"), &result.expectedRevision)
            || !parseVersion(QStringLiteral("expectedScreenRowVersion"), &result.expectedScreen)
            || result.expectedRevision == 0 || result.expectedRevision == std::numeric_limits<quint64>::max()
            || result.expectedScreen == std::numeric_limits<quint64>::max()
            || !object.value(QStringLiteral("scene")).isObject())
            return std::nullopt;
        const auto payload = QJsonDocument(object.value(QStringLiteral("scene")).toObject()).toJson(QJsonDocument::Compact);
        if (!screens::decodeScreenScene(payload, &result.scene)) return std::nullopt;
        result.screenId = result.scene.value(QStringLiteral("screenId")).toString();
        if (result.scene.value(QStringLiteral("projectId")) != result.projectId) return std::nullopt;
    } else {
        if (!request.body.isEmpty() || request.query.size() > (pointList ? 2048 : 650)) return std::nullopt;
        QString encodedQuery = request.query;
        // OpenAPI query form encoding / URLSearchParams uses '+' for spaces.
        // Decode before percent escapes so a literal '%2B' remains a plus sign.
        if (pointList) encodedQuery.replace(u'+', QStringLiteral("%20"));
        const auto fields = QUrlQuery(encodedQuery).queryItems(QUrl::FullyDecoded);
        QSet<QString> seen;
        for (const auto &field : fields) {
            if (seen.contains(field.first)) return std::nullopt;
            seen.insert(field.first);
            if (field.first == QStringLiteral("projectId")) result.projectId = field.second;
            else if (!published && field.first == QStringLiteral("revisionId")) result.revisionId = field.second;
            else if (!pointList && field.first == QStringLiteral("screenId")) result.screenId = field.second;
            else if (pointList && field.first == QStringLiteral("afterPointId")) {
                result.afterPointId = field.second;
                if (field.second.isEmpty()) continue;
            }
            else if (pointList && field.first == QStringLiteral("limit")) {
                static const QRegularExpression limit(QStringLiteral("^[1-9][0-9]{0,2}$"));
                if (!limit.match(field.second).hasMatch()) return std::nullopt;
                result.limit = field.second.toInt();
                if (result.limit > 100) return std::nullopt;
                continue;
            }
            else if (pointList && field.first == QStringLiteral("search")) {
                result.search = field.second.trimmed();
                if (result.search.size() > 128) return std::nullopt;
                continue;
            }
            else return std::nullopt;
            if (!validId(field.second)) return std::nullopt;
        }
    }
    if (!validId(result.projectId) || (!published && !validId(result.revisionId))
        || (!result.screenId.isEmpty() && !validId(result.screenId))
        || (historySelection && !result.screenId.isEmpty())) return std::nullopt;
    return result;
}

transport::HttpResponse screenError(const transport::HttpRequest &context, int status,
                                    const QString &code, const QString &message)
{
    return publicError(context, status, code, message);
}

transport::HttpResponse forbidden(const transport::HttpRequest &context)
{
    return screenError(context, 403, QStringLiteral("SCREEN_ACCESS_DENIED"), QStringLiteral("无权访问该画面或绑定点位"));
}

transport::HttpResponse storageError(const transport::HttpRequest &context, const persistence::DbError &error)
{
    switch (error.code) {
    case persistence::DbErrorCode::NotFound:
        return screenError(context, 404, QStringLiteral("SCREEN_NOT_FOUND"), QStringLiteral("画面或修订不存在"));
    case persistence::DbErrorCode::Conflict:
        return screenError(context, 409, QStringLiteral("SCREEN_VERSION_CONFLICT"), QStringLiteral("草稿或画面版本已变化，请重新加载"));
    case persistence::DbErrorCode::PermissionDenied: return forbidden(context);
    case persistence::DbErrorCode::InvalidData:
        return screenError(context, 400, QStringLiteral("SCREEN_INVALID"), QStringLiteral("画面或绑定无效"));
    case persistence::DbErrorCode::CommitResultUnknown:
        return screenError(context, 503, QStringLiteral("SCREEN_SAVE_RESULT_UNKNOWN"), QStringLiteral("保存结果未知，请重新读取画面版本"));
    case persistence::DbErrorCode::CapacityExceeded:
        return screenError(context,422,QStringLiteral("SCREEN_CAPACITY_EXCEEDED"),QStringLiteral("画面数量或全部内容超出预算，请简化 CAD 图层或裁剪范围"));
    default: return unavailableResponse(context, error.code == persistence::DbErrorCode::CapacityExceeded);
    }
}

bool validSession(const identity::CurrentSessionResult &result)
{
    return result.succeeded() && result.evaluatedAtUtc.isValid()
        && result.evaluatedAtUtc.timeSpec() == Qt::UTC
        && result.success->authorization.authzVersion > 0
        && result.success->authorization.authzVersion == result.success->user.authzVersion
        && identity::SessionTokenService{}.evaluate(result.success->session, result.success->user,
            result.evaluatedAtUtc) == identity::SessionState::Active;
}

bool allowedScreen(const identity::CurrentSessionResult &session, const ScreenRequest &query,
             bool published, const QJsonObject *scene, bool location, bool locationWrite)
{
    if (!validSession(session)) return false;
    const auto &success = *session.success;
    identity::ResourceContext resource;
    resource.projectId = query.projectId;
    identity::AuthorizationEvaluator evaluator;
    const auto permission = location ? (locationWrite ? QStringLiteral("equipment.edit") : QStringLiteral("equipment.read"))
        : (published ? QStringLiteral("screen.view") : QStringLiteral("screen.edit"));
    if (!evaluator.allows(success.user.userId, success.authorization.bindings,
            permission,
            resource, session.evaluatedAtUtc)) return false;
    if (scene) {
        bool equipment=location||scene->contains("cadBackground");for(const auto &v:scene->value("elements").toArray())equipment|=v.toObject().contains("equipmentId");
        if(equipment){bool sameGrant=false;for(const auto &binding:success.authorization.bindings)
            sameGrant|=evaluator.allows(success.user.userId,{binding},permission,resource,session.evaluatedAtUtc)
                &&evaluator.allows(success.user.userId,{binding},QStringLiteral("equipment.read"),resource,session.evaluatedAtUtc);
            if(!sameGrant)return false;
        }
        for (const auto &reference : screens::screenPointReferences(*scene)) {
            resource.scopeIds.insert(identity::ScopeType::Point, reference.pointId);
            if (!evaluator.allows(success.user.userId, success.authorization.bindings,
                    QStringLiteral("point.read"), resource, session.evaluatedAtUtc)) return false;
        }
    }
    return true;
}

// The snapshot spans the whole project. Require one project-wide grant for all
// actions, so point-scoped roles cannot learn or alter points outside scope.
bool allowedHistory(const identity::CurrentSessionResult &session, const ScreenRequest &query, bool graphicalScreens)
{
    if (!validSession(session)) return false;
    const auto &success = *session.success;
    identity::ResourceContext resource; resource.projectId = query.projectId;
    identity::AuthorizationEvaluator evaluator;
    for (const auto &binding : success.authorization.bindings) {
        const QVector<identity::RoleBinding> single{binding};
        if (evaluator.allows(success.user.userId, single, u"project.edit", resource, session.evaluatedAtUtc)
            && evaluator.allows(success.user.userId, single, u"point.edit", resource, session.evaluatedAtUtc)
            && evaluator.allows(success.user.userId, single, u"point.read", resource, session.evaluatedAtUtc)
            && (!graphicalScreens || evaluator.allows(success.user.userId, single, u"screen.edit", resource, session.evaluatedAtUtc))) return true;
    }
    return false;
}

// Locations are backgrounds with equipment markers inside the fixed auxiliary
// page. They cannot expose collector diagrams, navigation or reusable graphics.
bool auxiliaryLocation(const QJsonObject &scene)
{
    if (scene.contains("collector") || scene.contains("navigation") || scene.contains("componentTemplates")) return false;
    bool location = scene.contains("cadBackground");
    for (const auto &value : scene.value("elements").toArray()) {
        const auto element = value.toObject();
        if (element.contains("linkScreenId") || element.contains("bindingSlot")) return false;
        location |= element.contains("equipmentId") || element.value("kind") == "image";
    }
    return location;
}

bool auxiliaryLocationChange(const QJsonObject &previous, const QJsonObject &candidate)
{
    if (!auxiliaryLocation(candidate) || (!previous.isEmpty() && !auxiliaryLocation(previous))) return false;
    auto fixed = [](QJsonObject scene) { for (const auto *key : {"elements", "cadBackground", "name"}) scene.remove(key); return scene; };
    if (!previous.isEmpty() && fixed(previous) != fixed(candidate)) return false;
    // New location pages originate from CAD backgrounds; raster/outline pages
    // are generated by engineering, never uploaded through this editing API.
    if (previous.isEmpty() && (!candidate.contains("cadBackground") || !candidate.value("resources").toArray().isEmpty())) return false;
    QHash<QString, QJsonObject> existing;
    QHash<QString, int> previousDevices, retainedDevices;
    QJsonArray oldDecoration, newDecoration;
    for (const auto &value : previous.value("elements").toArray()) {
        const auto element = value.toObject(); existing.insert(element.value("id").toString(), element);
        if (!element.contains("equipmentId")) oldDecoration.append(value);
        else ++previousDevices[element.value("equipmentId").toString()];
    }
    QHash<QString, QPair<double,double>> offsets;
    QSet<QString> newDevices, compactMarkers;
    for (const auto &value : candidate.value("elements").toArray()) {
        auto element = value.toObject();
        if (!element.contains("equipmentId")) { newDecoration.append(value); continue; }
        const auto old = existing.value(element.value("id").toString());
        if (!old.isEmpty()) {
            auto unchanged = old;
            const auto device = old.value("equipmentId").toString();
            ++retainedDevices[device];
            const QPair<double,double> delta{element.value("x").toDouble()-old.value("x").toDouble(), element.value("y").toDouble()-old.value("y").toDouble()};
            if (offsets.contains(device) && (std::abs(offsets.value(device).first-delta.first)>1e-8
                || std::abs(offsets.value(device).second-delta.second)>1e-8)) return false;
            offsets.insert(device,delta);
            for (const auto *key : {"x", "y", "placementStatus"}) { element.remove(key); unchanged.remove(key); }
            if (element != unchanged) return false;
        } else {
            const auto device = element.value("equipmentId").toString();
            const auto kind = element.value("kind").toString();
            if (previousDevices.contains(device) || compactMarkers.contains(device)
                || element.value("placementStatus") != "manual" || element.value("rotation").toDouble() != 0) return false;
            if (kind == "ellipse") {
                // The auxiliary editor adds one marker referencing the whole device.
                if (newDevices.contains(device)) return false;
                auto marker = element;
                for (const auto *key : {"id", "equipmentId", "x", "y", "fill", "stroke"}) marker.remove(key);
                const QJsonObject compact{{"kind", "ellipse"}, {"width", 22}, {"height", 22},
                    {"rotation", 0}, {"layer", 0}, {"templateVersion", 1}, {"strokeWidth", 2},
                    {"text", ""}, {"placementStatus", "manual"}};
                if (marker != compact) return false;
                compactMarkers.insert(device);
            } else if (element.value("groupId").toString().isEmpty() || element.contains("statusBindings")
                || (kind != "roundRectangle" && kind != "text" && kind != "value")
                || element.value("width").toInt() != (kind == "text" ? 200 : 210)
                || element.value("height").toInt() != (kind == "text" ? 32 : kind == "value" ? 30 : 38)
                || (element.contains("binding") && (kind != "value" || element.value("binding").toObject().value("property") != "value"))) return false;
            newDevices.insert(device);
        }
    }
    for (auto it=previousDevices.cbegin();it!=previousDevices.cend();++it)
        if (retainedDevices.value(it.key()) && retainedDevices.value(it.key())!=it.value()) return false;
    return oldDecoration == newDecoration;
}

transport::HttpResponse detailResponse(const ScreenRequest &query,
    const screens::ScreenSceneRecord &record, quint64 revisionRowVersion, bool published)
{
    QJsonObject scene;
    if (!screens::decodeScreenScene(record.sceneJson, &scene))
        return transport::HttpResponse::json({}, 503);
    QJsonObject object{{QStringLiteral("schemaVersion"), 1}, {QStringLiteral("projectId"), query.projectId},
        {QStringLiteral("revisionId"), query.revisionId}, {QStringLiteral("rowVersion"), QString::number(record.rowVersion)},
        {QStringLiteral("scene"), scene}};
    if (!published) object.insert(QStringLiteral("revisionRowVersion"), QString::number(revisionRowVersion));
    auto response = transport::HttpResponse::json(object);
    disableCaching(&response);
    return response;
}

class MySqlScreenHttpBackend final : public IScreenHttpBackend
{
public:
    std::unique_ptr<project::IProjectRepository> projects;
    std::unique_ptr<project::IProjectRevisionRepository> revisions;
    std::unique_ptr<screens::IScreenSceneRepository> screens;
    std::unique_ptr<persistence::mysql::MySqlLogicalPointRepository> points;
    std::unique_ptr<project::IChannelRepository> channels;
    DbResult<std::optional<project::Project>> project(QStringView id) override { return projects->findById(id); }
    DbResult<std::optional<project::ProjectRevision>> revision(QStringView id) override { return revisions->findById(id); }
    DbResult<QList<screens::ScreenSceneRecord>> list(QStringView projectId, QStringView revisionId) override { return screens->list(projectId, revisionId); }
    DbResult<std::optional<screens::ScreenSceneRecord>> find(QStringView projectId, QStringView revisionId, QStringView screenId) override { return screens->find(projectId, revisionId, screenId); }
    DbResult<screens::ScreenSaveResult> save(const screens::ScreenSceneRecord &record, quint64 expectedScreen, quint64 expectedRevision, std::function<bool()> authorize = {}) override { return screens->saveDraft(record, expectedScreen, expectedRevision,std::move(authorize)); }
    DbResult<screens::ScreenBatchOperation> saveBatch(const screens::ScreenBatchRequest &r, std::function<bool()> authorize) override { return screens->saveBatch(r,std::move(authorize)); }
    DbResult<std::optional<screens::ScreenBatchOperation>> batchOperation(QStringView p, QStringView id) override { return screens->batchOperation(p,id); }
    DbResult<project::HistorySelectionPreview> historySelection(QStringView p, QStringView r) override { return points->previewStoredHistorySelection(p,r); }
    DbResult<project::EngineeringWriteResult> saveHistorySelection(QStringView p, QStringView r, quint64 v,
        const QMap<QString,std::optional<history::HistoryRecordPolicy>> &changes, const project::EngineeringWriteContext &context) override
    { return points->updateHistoryPoliciesInDraft(p,r,v,changes,context); }
    DbResult<bool> containsPoint(QStringView projectId, QStringView revisionId, const screens::ScreenPointReference &reference) override
    {
        auto point = points->find(revisionId, reference.pointId);
        if (!point) return DbResult<bool>::failure(point.error());
        if (!point.value() || point.value()->projectId != projectId || point.value()->revisionId != revisionId)
            return DbResult<bool>::success(false);
        for (const auto &input : point.value()->iec104Inputs) {
            auto channel = channels->find(revisionId, input.channelId);
            if (!channel) return DbResult<bool>::failure(channel.error());
            if (channel.value() && channel.value()->projectId == projectId
                && channel.value()->revisionId == revisionId && channel.value()->nodeId == reference.nodeId)
                return DbResult<bool>::success(true);
        }
        return DbResult<bool>::success(false);
    }
    DbResult<QList<project::LogicalPoint>> listPoints(QStringView revisionId, QStringView afterPointId, int limit) override
    { return points->list(revisionId, afterPointId, {}, limit); }
    DbResult<std::optional<project::LogicalPoint>> findPoint(QStringView revisionId, QStringView pointId) override
    { return points->find(revisionId, pointId); }
    DbResult<QList<project::LogicalPoint>> searchPoints(
        QStringView revisionId, QStringView afterPointId, QStringView search, int limit) override
    { return points->search(revisionId, afterPointId, search, limit); }
    DbResult<QStringList> pointNodes(const project::LogicalPoint &point) override
    {
        QStringList nodes;
        for (const auto &input : point.iec104Inputs) {
            auto channel = channels->find(point.revisionId, input.channelId);
            if (!channel) return DbResult<QStringList>::failure(channel.error());
            if (channel.value() && channel.value()->projectId == point.projectId
                && channel.value()->revisionId == point.revisionId && !nodes.contains(channel.value()->nodeId))
                nodes.append(channel.value()->nodeId);
        }
        nodes.sort();
        return DbResult<QStringList>::success(std::move(nodes));
    }
};
} // namespace

ScreenHttpBackendFactory createMySqlScreenHttpBackendFactory(
    AppConfig::IdentitySettings settings, std::shared_ptr<const ISecretProvider> secrets)
{
    return [settings = std::move(settings), secrets = std::move(secrets)]() -> std::unique_ptr<IScreenHttpBackend> {
        if (!settings.enabled || !secrets) return nullptr;
        QString password;
        if (!settings.mysql.allowEmptyPassword) {
            const auto resolved = secrets->resolve(settings.mysql.passwordSecretRef);
            if (!resolved.succeeded()) return nullptr;
            password = QString::fromUtf8(resolved.value->bytes());
        }
        struct PasswordWipe { QString &value; ~PasswordWipe() { wipe(value); } } guard{password};
        persistence::mysql::MySqlProbeConfig config;
        config.host = settings.mysql.host;
        config.port = settings.mysql.port;
        config.databaseName = settings.mysql.databaseName;
        config.username = settings.mysql.username;
        config.connectOptions = settings.mysql.connectOptions;
        auto projects = persistence::mysql::MySqlProjectRepository::connect(config, password);
        if (!projects) return nullptr;
        auto revisions = persistence::mysql::MySqlProjectRevisionRepository::connect(config, password);
        if (!revisions) return nullptr;
        auto screens = persistence::mysql::MySqlScreenSceneRepository::connect(config, password);
        if (!screens) return nullptr;
        auto points = persistence::mysql::MySqlLogicalPointRepository::connect(config, password);
        if (!points) return nullptr;
        auto channels = persistence::mysql::MySqlChannelRepository::connect(config, password);
        if (!channels) return nullptr;
        auto backend = std::make_unique<MySqlScreenHttpBackend>();
        backend->projects = projects.takeValue();
        backend->revisions = revisions.takeValue();
        backend->screens = screens.takeValue();
        backend->points = points.takeValue();
        backend->channels = channels.takeValue();
        return backend;
    };
}

ScreenHttpApi::ScreenHttpApi(identity::BoundedAuthenticationWorker &auth, AuthenticationHttpPolicy policy,
    ScreenHttpBackendFactory backend, bool graphicalScreensEnabled) : m_auth(auth), m_policy(std::move(policy)), m_backend(std::move(backend)), m_graphicalScreensEnabled(graphicalScreensEnabled)
{
    m_pool.setMaxThreadCount(2);
    m_pool.setExpiryTimeout(-1);
}
ScreenHttpApi::~ScreenHttpApi() { stop(); }
void ScreenHttpApi::resume() { QMutexLocker lock(&m_mutex); m_stopping = false; }
void ScreenHttpApi::stop()
{
    { QMutexLocker lock(&m_mutex); m_stopping = true; }
    m_pool.waitForDone();
}
qsizetype ScreenHttpApi::inFlight() const { QMutexLocker lock(&m_mutex); return m_inFlight; }
quint64 ScreenHttpApi::rejectedCount() const { QMutexLocker lock(&m_mutex); return m_rejected; }
QFuture<transport::HttpResponse> ScreenHttpApi::draft(const transport::HttpRequest &request) { return handle(request, false, false); }
QFuture<transport::HttpResponse> ScreenHttpApi::published(const transport::HttpRequest &request) { return handle(request, true, false); }
QFuture<transport::HttpResponse> ScreenHttpApi::saveDraft(const transport::HttpRequest &request) { return handle(request, false, true); }
QFuture<transport::HttpResponse> ScreenHttpApi::pointOptions(const transport::HttpRequest &request) { return handle(request, false, false, true); }

QFuture<transport::HttpResponse> ScreenHttpApi::batch(const transport::HttpRequest &request) { return handle(request, false, request.method=="POST", false, true); }
QFuture<transport::HttpResponse> ScreenHttpApi::historySelection(const transport::HttpRequest &request) { return handle(request, false, request.method=="PUT", false, false, true); }
QFuture<transport::HttpResponse> ScreenHttpApi::locationDraft(const transport::HttpRequest &request) { return handle(request, false, false, false, false, false, true); }
QFuture<transport::HttpResponse> ScreenHttpApi::locationPublished(const transport::HttpRequest &request) { return handle(request, true, false, false, false, false, true); }
QFuture<transport::HttpResponse> ScreenHttpApi::saveLocation(const transport::HttpRequest &request) { return handle(request, false, true, false, false, false, true); }
QFuture<transport::HttpResponse> ScreenHttpApi::locationPoints(const transport::HttpRequest &request) { return handle(request, false, false, true, false, false, true); }

QFuture<transport::HttpResponse> ScreenHttpApi::handle(const transport::HttpRequest &request, bool published, bool save, bool pointList, bool batch, bool historySelection, bool location)
{
    const auto context = responseContext(request);
    if (!historySelection && location == m_graphicalScreensEnabled)
        return ready(screenError(context,404,"SCREEN_BUSINESS_UNSUPPORTED",QStringLiteral("当前业务不提供此画面接口")));
    if (save && !originAllowed(request, m_policy))
        return ready(screenError(context, 403, QStringLiteral("AUTH_ORIGIN_REJECTED"), QStringLiteral("请求来源不受信任")));
    auto session = cookie(request, kSessionCookieName);
    if (session.state != CookieState::Found || !canonicalToken(session.value)) {
        wipe(session.value);
        auto response = screenError(context, 401, QStringLiteral("AUTH_SESSION_INVALID"), QStringLiteral("登录会话无效或已过期"));
        addClearedCookies(&response);
        return ready(std::move(response));
    }
    if (save) {
        QByteArray supplied = request.headers.value(QStringLiteral("x-csrf-token")).toLatin1();
        auto expected = csrfToken(session.value);
        const bool accepted = canonicalToken(supplied) && constantTimeEqual(supplied, expected);
        wipe(supplied); wipe(expected);
        if (!accepted) {
            wipe(session.value);
            return ready(screenError(context, 403, QStringLiteral("AUTH_CSRF_REJECTED"), QStringLiteral("请求安全校验失败")));
        }
    }
    auto parsed = parseRequest(request, published, save, pointList, batch, historySelection);
    if (!parsed) {
        wipe(session.value);
        return ready(screenError(context, 400, QStringLiteral("SCREEN_INVALID"), QStringLiteral("画面参数无效")));
    }
    auto promise = std::make_shared<QPromise<transport::HttpResponse>>();
    promise->start();
    auto future = promise->future();
    {
        QMutexLocker lock(&m_mutex);
        if (m_stopping || m_inFlight >= MaximumInFlight) {
            ++m_rejected; wipe(session.value);
            return ready(unavailableResponse(context, !m_stopping));
        }
        ++m_inFlight;
    }
    QString token = QString::fromLatin1(session.value);
    wipe(session.value);
    m_pool.start(QRunnable::create([this, promise, context, query = *parsed, published, save, pointList, batch, historySelection, location, token = std::move(token)]() mutable {
        struct TaskEnd {
            ScreenHttpApi *self;
            QString &token;
            ~TaskEnd() { wipe(token); QMutexLocker lock(&self->m_mutex); --self->m_inFlight; }
        } guard{this, token};
        const auto execute = [&]() -> transport::HttpResponse {
            {
                QMutexLocker lock(&m_mutex);
                if (m_stopping) return unavailableResponse(context, false);
            }
            const auto current = [&]() {
                auto result = m_auth.submit(identity::CurrentSessionRequest{token, {}, false});
                if (!result.accepted()) return identity::CurrentSessionResult{};
                QDeadlineTimer deadline(20000);
                while (!result.result.isFinished() && !deadline.hasExpired()) QThread::msleep(2);
                return result.result.isFinished() ? result.result.result() : identity::CurrentSessionResult{};
            };
            const auto authError = [&](const identity::CurrentSessionResult &auth) {
                if (auth.outcome == identity::CurrentSessionOutcome::InvalidSession) {
                    auto response = screenError(context, 401, QStringLiteral("AUTH_SESSION_INVALID"), QStringLiteral("登录会话无效或已过期"));
                    addClearedCookies(&response); return response;
                }
                return unavailableResponse(context, false);
            };
            const auto allowed = [&](const identity::CurrentSessionResult &session, const ScreenRequest &query, bool published, const QJsonObject *scene = nullptr) {
                return allowedScreen(session,query,published,scene,location,save||pointList);
            };
            auto authorization = current();
            if (!validSession(authorization)) return authError(authorization);
            if (historySelection ? !allowedHistory(authorization, query, m_graphicalScreensEnabled)
                : !allowed(authorization, query, published, save && !batch ? &query.scene : nullptr)) return forbidden(context);
            const auto historyActor = historySelection ? authorization.success->user.userId : QString{};
            const auto historySession = historySelection ? authorization.success->session.sessionId : QString{};
            const auto historyAuthzVersion = historySelection ? authorization.success->user.authzVersion : 0;
            const auto historyStillAuthorized = [&] {
                return allowedHistory(authorization,query,m_graphicalScreensEnabled) && authorization.success->user.userId == historyActor
                    && authorization.success->session.sessionId == historySession
                    && authorization.success->user.authzVersion == historyAuthzVersion;
            };
            auto backend = m_backend ? m_backend() : nullptr;
            if (!backend) return unavailableResponse(context, false);
            auto project = backend->project(query.projectId);
            if (!project) return storageError(context, project.error());
            if (!project.value() || project.value()->projectId != query.projectId
                || project.value()->status == project::ProjectStatus::Disabled)
                return screenError(context, 404, QStringLiteral("SCREEN_NOT_FOUND"), QStringLiteral("工程或画面不存在"));
            if (published) {
                if (project.value()->status != project::ProjectStatus::Active || project.value()->activeRevisionId.isEmpty())
                    return screenError(context, 404, QStringLiteral("SCREEN_NOT_PUBLISHED"), QStringLiteral("工程尚无已发布画面"));
                query.revisionId = project.value()->activeRevisionId;
            }
            if(batch && !save){
                const auto operation=backend->batchOperation(query.projectId,query.operationId);
                if(!operation)return storageError(context,operation.error());
                if(!operation.value())return screenError(context,404,"SCREEN_BATCH_NOT_FOUND","未查到已提交结果，请保持原号核查");
                authorization=current();if(!allowed(authorization,query,false)||operation.value()->actorUserId!=authorization.success->user.userId)return forbidden(context);
                auto response=transport::HttpResponse::json(operation.value()->result);disableCaching(&response);return response;
            }
            auto revision = backend->revision(query.revisionId);
            if (!revision) return storageError(context, revision.error());
            if (!revision.value() || revision.value()->revisionId != query.revisionId
                || revision.value()->projectId != query.projectId)
                return screenError(context, 404, QStringLiteral("SCREEN_NOT_FOUND"), QStringLiteral("画面修订不存在"));
            if (revision.value()->status != (published ? project::ProjectRevisionStatus::Published : project::ProjectRevisionStatus::Draft)
                || (!published && revision.value()->basedOnRevisionId != project.value()->activeRevisionId))
                return screenError(context, 409, QStringLiteral("SCREEN_REVISION_CONFLICT"), QStringLiteral("修订不符合画面访问条件"));
            const auto verifyReadBaseline = [&]() -> std::optional<transport::HttpResponse> {
                auto latestProject = backend->project(query.projectId);
                if (!latestProject) return storageError(context, latestProject.error());
                auto latestRevision = backend->revision(query.revisionId);
                if (!latestRevision) return storageError(context, latestRevision.error());
                if (!latestProject.value() || !latestRevision.value()
                    || latestProject.value()->projectId != query.projectId
                    || latestRevision.value()->projectId != query.projectId
                    || latestProject.value()->status != project.value()->status
                    || latestProject.value()->activeRevisionId != project.value()->activeRevisionId
                    || latestRevision.value()->rowVersion != revision.value()->rowVersion
                    || latestRevision.value()->status != revision.value()->status)
                    return screenError(context, 409, QStringLiteral("SCREEN_VERSION_CONFLICT"), QStringLiteral("工程或草稿版本已变化，请重新加载"));
                return std::nullopt;
            };
            if (historySelection) {
                if (save) {
                    const auto actor = historyActor;
                    project::EngineeringWriteContext write;
                    write.operationId = query.operationId; write.actorUserId = actor;
                    write.auditContext.requestId = context.requestId;
                    write.auditContext.sessionId = authorization.success->session.sessionId;
                    write.auditContext.authzVersion = authorization.success->user.authzVersion;
                    write.authorize = [&] {
                        authorization = current();
                        return historyStillAuthorized();
                    };
                    const auto stored = backend->saveHistorySelection(query.projectId, query.revisionId,
                        query.expectedRevision, query.historyChanges, write);
                    if (!stored) {
                        if (stored.error().code == persistence::DbErrorCode::CommitResultUnknown)
                            return screenError(context, 503, QStringLiteral("HISTORY_SELECTION_RESULT_UNKNOWN"), QStringLiteral("保存结果未知，请按原操作号核查，不要重复提交"));
                        if (stored.error().code == persistence::DbErrorCode::CapacityExceeded)
                            return screenError(context, 422, QStringLiteral("HISTORY_SELECTION_POINT_LIMIT"), QStringLiteral("留史点数超过 %1，请调整选择").arg(history::MaximumHistoryPoints));
                        return storageError(context, stored.error());
                    }
                    const auto &receipt = stored.value().operation;
                    if (!project::validateEngineeringOperationRecord(receipt) || receipt.projectId != query.projectId
                        || receipt.revisionId != query.revisionId || receipt.operationId != query.operationId
                        || receipt.actorUserId != actor || receipt.action != u"historySelect"
                        || receipt.revisionRowVersion != query.expectedRevision + 1)
                        return unavailableResponse(context, false);
                    auto response = transport::HttpResponse::json({{"schemaVersion",1},{"projectId",receipt.projectId},
                        {"revisionId",receipt.revisionId},{"operationId",receipt.operationId},
                        {"revisionRowVersion",QString::number(receipt.revisionRowVersion)},
                        {"requestSha256",QString::fromLatin1(receipt.requestSha256)},{"replayed",stored.value().replayed}});
                    disableCaching(&response); return response;
                }
                const auto preview = backend->historySelection(query.projectId, query.revisionId);
                if (!preview) {
                    if (preview.error().diagnosticCode == u"HISTORY_SELECTION_POINT_LIMIT")
                        return screenError(context, 422, QStringLiteral("HISTORY_SELECTION_POINT_LIMIT"), QStringLiteral("草稿中已有的留史点超过 %1，请先在点位维护中减少选择").arg(history::MaximumHistoryPoints));
                    return storageError(context, preview.error());
                }
                if (preview.value().projectId != query.projectId || preview.value().revisionId != query.revisionId
                    || preview.value().revisionRowVersion != revision.value()->rowVersion
                    || preview.value().points.size() > history::MaximumHistoryPoints) return unavailableResponse(context, false);
                authorization = current();
                if (!historyStillAuthorized()) return forbidden(context);
                if (auto changed = verifyReadBaseline()) return *changed;
                authorization = current();
                if (!historyStillAuthorized()) return forbidden(context);
                QJsonArray selected;
                for (auto it = preview.value().points.cbegin(); it != preview.value().points.cend(); ++it) {
                    const auto encoded = project::encodeHistoryRecordPolicy(it.value().policy);
                    const auto policy = QJsonDocument::fromJson(encoded);
                    if (!validId(it.key()) || !it.value().manuallySelected || !policy.isObject()
                        || !preview.value().pointTypes.contains(it.key()) || !preview.value().selectedPointNames.contains(it.key())) return unavailableResponse(context, false);
                    const auto type = project::logicalPointTypeName(preview.value().pointTypes.value(it.key()));
                    const auto name = preview.value().selectedPointNames.value(it.key());
                    if (type.isEmpty() || name.trimmed().isEmpty() || name.size() > 200) return unavailableResponse(context, false);
                    QJsonArray screenIds; for (const auto &id : it.value().screenIds) { if (!validId(id)) return unavailableResponse(context, false); screenIds.append(id); }
                    selected.append(QJsonObject{{"pointId",it.key()},{"name",name},{"type",type},{"historyPolicy",policy.object()},{"screenIds",screenIds}});
                }
                QJsonArray references;
                for (auto it = preview.value().screenReferences.cbegin(); it != preview.value().screenReferences.cend(); ++it) {
                    if (!validId(it.key()) || !preview.value().pointTypes.contains(it.key())) return unavailableResponse(context, false);
                    const auto type = project::logicalPointTypeName(preview.value().pointTypes.value(it.key()));
                    if (type.isEmpty()) return unavailableResponse(context, false);
                    QJsonArray screenIds; for (const auto &id : it.value()) { if (!validId(id)) return unavailableResponse(context, false); screenIds.append(id); }
                    references.append(QJsonObject{{"pointId",it.key()},{"type",type},{"screenIds",screenIds}});
                }
                auto response = transport::HttpResponse::json({{"schemaVersion",1},{"projectId",query.projectId},
                    {"revisionId",query.revisionId},{"revisionRowVersion",QString::number(preview.value().revisionRowVersion)},
                    {"selected",selected},{"screenReferences",references}});
                disableCaching(&response); return response;
            }
            const auto checkBindings = [&](const QJsonObject &scene) -> std::optional<transport::HttpResponse> {
                if (!allowed(authorization, query, published, &scene)) return forbidden(context);
                for (const auto &reference : screens::screenPointReferences(scene)) {
                    auto exists = backend->containsPoint(query.projectId, query.revisionId, reference);
                    if (!exists) return storageError(context, exists.error());
                    if (!exists.value()) return screenError(context, 400, QStringLiteral("SCREEN_BINDING_INVALID"), QStringLiteral("绑定点位与修订或节点不匹配"));
                }
                QSet<QString> checkedLinks;
                for (const auto &element : scene.value(QStringLiteral("elements")).toArray()) {
                    const QString target = element.toObject().value(QStringLiteral("linkScreenId")).toString();
                    if (target.isEmpty() || target == query.screenId || checkedLinks.contains(target)) continue;
                    checkedLinks.insert(target);
                    auto linked = backend->find(query.projectId, query.revisionId, target);
                    if (!linked) return storageError(context, linked.error());
                    if (!linked.value()) return screenError(context, 400, QStringLiteral("SCREEN_LINK_INVALID"), QStringLiteral("链接画面不属于当前修订"));
                }
                return std::nullopt;
            };
            if(batch && save){
                QSet<QString> batchIds;for(const auto &entry:query.batchScreens)batchIds.insert(entry.screen.screenId);
                for(const auto &entry:query.batchScreens){
                    const auto scene=QJsonDocument::fromJson(entry.screen.sceneJson).object();
                    if(!allowed(authorization,query,false,&scene))return forbidden(context);
                    for(const auto &ref:screens::screenPointReferences(scene)){const auto exists=backend->containsPoint(query.projectId,query.revisionId,ref);if(!exists)return storageError(context,exists.error());if(!exists.value())return screenError(context,400,"SCREEN_BINDING_INVALID","画面绑定与来源不一致");}
                    for(const auto &v:scene["elements"].toArray()){const auto target=v.toObject()["linkScreenId"].toString();if(target.isEmpty()||batchIds.contains(target))continue;const auto found=backend->find(query.projectId,query.revisionId,target);if(!found)return storageError(context,found.error());if(!found.value())return screenError(context,400,"SCREEN_LINK_INVALID","画面导航目标不存在");}
                }
                screens::ScreenBatchRequest input{query.projectId,query.revisionId,query.operationId,authorization.success->user.userId,query.expectedRevision,query.batchScreens};
                const auto stored=backend->saveBatch(input,[&]{authorization=current();if(!allowed(authorization,query,false))return false;for(const auto &entry:query.batchScreens){const auto scene=QJsonDocument::fromJson(entry.screen.sceneJson).object();if(!allowed(authorization,query,false,&scene))return false;}return true;});
                if(!stored)return storageError(context,stored.error());
                auto response=transport::HttpResponse::json(stored.value().result);disableCaching(&response);return response;
            }
            if (pointList) {
                QList<project::LogicalPoint> visible;
                QString after = query.afterPointId;
                bool exhausted = false;
                // Bound the amount of database work even when a user's point scope is sparse.
                for (int page = 0; page < 10 && visible.size() <= query.limit; ++page) {
                    auto rows = query.search.isEmpty()
                        ? backend->listPoints(query.revisionId, after, 100)
                        : backend->searchPoints(query.revisionId, after, query.search, 100);
                    if (!rows) return storageError(context, rows.error());
                    if (rows.value().size() > 100) return unavailableResponse(context, false);
                    for (const auto &point : rows.value()) {
                        if (point.projectId != query.projectId || point.revisionId != query.revisionId
                            || !validId(point.pointId) || point.pointId <= after
                            || point.name.trimmed().isEmpty() || point.name.size() > 200 || point.unit.size() > 32
                            || project::logicalPointTypeName(point.type).isEmpty()
                            || (!query.search.isEmpty()
                                && !point.pointId.contains(query.search, Qt::CaseInsensitive)
                                && !point.name.contains(query.search, Qt::CaseInsensitive))) return unavailableResponse(context, false);
                        after = point.pointId;
                        identity::ResourceContext resource;
                        resource.projectId = query.projectId;
                        resource.scopeIds.insert(identity::ScopeType::Point, point.pointId);
                        if (identity::AuthorizationEvaluator{}.allows(authorization.success->user.userId,
                                authorization.success->authorization.bindings, QStringLiteral("point.read"),
                                resource, authorization.evaluatedAtUtc)) visible.append(point);
                        if (visible.size() > query.limit) break;
                    }
                    if (visible.size() > query.limit) break;
                    if (rows.value().size() < 100) { exhausted = true; break; }
                }
                if (!exhausted && visible.size() <= query.limit)
                    return screenError(context, 503, QStringLiteral("SCREEN_POINT_SCAN_LIMIT"), QStringLiteral("点范围过于稀疏，查询超过扫描上限"));
                authorization = current();
                if (!validSession(authorization)) return authError(authorization);
                if (!allowed(authorization, query, false)) return forbidden(context);
                QJsonArray options;
                const bool more = visible.size() > query.limit;
                if (more) visible.removeLast();
                for (const auto &point : visible) {
                    identity::ResourceContext resource;
                    resource.projectId = query.projectId;
                    resource.scopeIds.insert(identity::ScopeType::Point, point.pointId);
                    if (!identity::AuthorizationEvaluator{}.allows(authorization.success->user.userId,
                            authorization.success->authorization.bindings, QStringLiteral("point.read"),
                            resource, authorization.evaluatedAtUtc)) return forbidden(context);
                    auto nodes = backend->pointNodes(point);
                    if (!nodes) return storageError(context, nodes.error());
                    if (nodes.value().size() > 16 || QSet<QString>(nodes.value().cbegin(), nodes.value().cend()).size() != nodes.value().size())
                        return unavailableResponse(context, false);
                    QJsonArray nodeIds;
                    for (const auto &node : nodes.value()) {
                        if (!validId(node)) return unavailableResponse(context, false);
                        nodeIds.append(node);
                    }
                    options.append(QJsonObject{{QStringLiteral("pointId"), point.pointId},
                        {QStringLiteral("name"), point.name}, {QStringLiteral("unit"), point.unit},
                        {QStringLiteral("type"), project::logicalPointTypeName(point.type)},
                        {QStringLiteral("nodes"), nodeIds}});
                }
                authorization = current();
                if (!validSession(authorization)) return authError(authorization);
                if (!allowed(authorization, query, false)) return forbidden(context);
                for (const auto &point : visible) {
                    identity::ResourceContext resource;
                    resource.projectId = query.projectId;
                    resource.scopeIds.insert(identity::ScopeType::Point, point.pointId);
                    if (!identity::AuthorizationEvaluator{}.allows(authorization.success->user.userId,
                            authorization.success->authorization.bindings, QStringLiteral("point.read"),
                            resource, authorization.evaluatedAtUtc)) return forbidden(context);
                }
                if (auto failure = verifyReadBaseline()) return *failure;
                auto response = transport::HttpResponse::json(QJsonObject{{QStringLiteral("schemaVersion"), 1},
                    {QStringLiteral("projectId"), query.projectId}, {QStringLiteral("revisionId"), query.revisionId},
                    {QStringLiteral("revisionRowVersion"), QString::number(revision.value()->rowVersion)},
                    {QStringLiteral("points"), options}, {QStringLiteral("nextAfterPointId"),
                        more ? QJsonValue(visible.last().pointId) : QJsonValue(QJsonValue::Null)}});
                disableCaching(&response); return response;
            }
            if (save) {
                if (revision.value()->rowVersion != query.expectedRevision)
                    return screenError(context, 409, QStringLiteral("SCREEN_VERSION_CONFLICT"), QStringLiteral("草稿版本已变化，请重新加载"));
                if (location) {
                    const auto previous = backend->find(query.projectId,query.revisionId,query.screenId);
                    if (!previous) return storageError(context,previous.error());
                    QJsonObject original;
                    if (previous.value() && !screens::decodeScreenScene(previous.value()->sceneJson,&original)) return unavailableResponse(context,false);
                    if (!auxiliaryLocationChange(original,query.scene))
                        return screenError(context,422,"AUXILIARY_LOCATION_EDIT_INVALID",QStringLiteral("仅可调整位置底图和整台设备位置，不能编辑通用图元画面"));
                }
                if (auto failure = checkBindings(query.scene)) return *failure;
                authorization = current();
                if (!validSession(authorization)) return authError(authorization);
                if (!allowed(authorization, query, false, &query.scene)) return forbidden(context);
                screens::ScreenSceneRecord candidate;
                candidate.projectId = query.projectId; candidate.revisionId = query.revisionId;
                candidate.screenId = query.screenId; candidate.rowVersion = query.expectedScreen + 1;
                candidate.sceneJson = QJsonDocument(query.scene).toJson(QJsonDocument::Compact);
                auto stored = backend->save(candidate, query.expectedScreen, query.expectedRevision,[&]{authorization=current();return allowed(authorization,query,false,&query.scene);});
                if (!stored) return storageError(context, stored.error());
                if (stored.value().screen.projectId != query.projectId || stored.value().screen.revisionId != query.revisionId
                    || stored.value().screen.screenId != query.screenId || !stored.value().revisionRowVersion
                    || stored.value().screen.rowVersion != query.expectedScreen + 1
                    || stored.value().revisionRowVersion != query.expectedRevision + 1
                    || stored.value().screen.sceneJson != candidate.sceneJson
                    || !screens::validateScreenSceneRecord(stored.value().screen)) return unavailableResponse(context, false);
                return detailResponse(query, stored.value().screen, stored.value().revisionRowVersion, false);
            }
            if (!query.screenId.isEmpty()) {
                auto record = backend->find(query.projectId, query.revisionId, query.screenId);
                if (!record) return storageError(context, record.error());
                if (!record.value()) return screenError(context, 404, QStringLiteral("SCREEN_NOT_FOUND"), QStringLiteral("画面不存在"));
                QJsonObject scene;
                if (record.value()->projectId != query.projectId || record.value()->revisionId != query.revisionId
                    || record.value()->screenId != query.screenId || !screens::validateScreenSceneRecord(*record.value())
                    || !screens::decodeScreenScene(record.value()->sceneJson, &scene)) return unavailableResponse(context, false);
                if (location && !auxiliaryLocation(scene)) return screenError(context,404,"SCREEN_NOT_FOUND",QStringLiteral("位置图不存在"));
                if (auto failure = checkBindings(scene)) return *failure;
                auto resultRecord=*record.value();
                if(published && scene.contains("collector")) {
                    QSet<QString> pending;
                    for(const auto &value:scene.value("elements").toArray()) {
                        const auto binding=value.toObject().value("binding").toObject();
                        if(binding.value("property")=="state") pending.insert(binding.value("pointId").toString());
                    }
                    for(const auto &id:pending) {
                        auto point=backend->findPoint(query.revisionId,id);
                        if(!point) return storageError(context,point.error());
                        if(!point.value() || point.value()->projectId!=query.projectId || point.value()->revisionId!=query.revisionId) return unavailableResponse(context,false);
                        const auto semantics=point.value()->stateSemantics?QJsonDocument::fromJson(project::encodeSinglePointStateSemantics(*point.value()->stateSemantics)).object():QJsonObject{};
                        scene=screens::resolveCollectorPointSemantics(scene,id,semantics);
                    }
                    resultRecord.sceneJson=QJsonDocument(scene).toJson(QJsonDocument::Compact);
                }
                authorization = current();
                if (!validSession(authorization)) return authError(authorization);
                if (!allowed(authorization, query, published, &scene)) return forbidden(context);
                if (auto failure = verifyReadBaseline()) return *failure;
                return detailResponse(query, resultRecord, revision.value()->rowVersion, published);
            }
            auto records = backend->list(query.projectId, query.revisionId);
            if (!records) return storageError(context, records.error());
            if (records.value().size() > 100) return unavailableResponse(context, false);
            authorization = current();
            if (!validSession(authorization)) return authError(authorization);
            if (!allowed(authorization, query, published)) return forbidden(context);
            QJsonArray summaries;
            QList<QJsonObject> visibleScenes;
            QList<business::auxiliary::LocationDrawingTitle> locationTitles;
            QSet<QString> ids;
            for (const auto &record : records.value()) {
                QJsonObject scene;
                if (record.projectId != query.projectId || record.revisionId != query.revisionId
                    || ids.contains(record.screenId) || !screens::validateScreenSceneRecord(record)
                    || !screens::decodeScreenScene(record.sceneJson, &scene)) return unavailableResponse(context, false);
                ids.insert(record.screenId);
                if (location && !auxiliaryLocation(scene)) continue;
                if (!allowed(authorization, query, published, &scene)) continue;
                if (auto failure = checkBindings(scene)) return *failure;
                visibleScenes.append(scene);
                QJsonObject summary{{QStringLiteral("screenId"), record.screenId},
                    {QStringLiteral("name"), scene.value(QStringLiteral("name"))},
                    {QStringLiteral("rowVersion"), QString::number(record.rowVersion)}};
                if(scene.contains("cadBackground")){const auto cad=scene["cadBackground"].toObject();summary["cadSourceFileId"]=cad["sourceFileId"];summary["cadSourceSha256"]=cad["sourceSha256"];}
                if (location) {
                    const auto cad = scene.value("cadBackground").toObject();
                    const auto source = cad.value("sourceName").toString();
                    const auto name = scene.value("name").toString();
                    const bool generatedPdf = record.screenId.startsWith(QStringLiteral("location-"))
                        && source.endsWith(QStringLiteral(".pdf"), Qt::CaseInsensitive);
                    const bool legacy = generatedPdf && business::auxiliary::isOriginalFileLocationName(name, source);
                    locationTitles.append({record.screenId, cad.value("stationId").toString(),
                        generatedPdf ? source : QString{}, {}, legacy ? QString{} : name});
                }
                if(scene.contains("collector")){
                    const auto collector=scene["collector"].toObject();QJsonArray navigation;
                    for(const auto &value:collector["devices"].toArray()){const auto d=value.toObject();navigation.append(QJsonObject{{"key",d["key"]},{"code",d["code"]},{"line",d["line"]},{"branchBox",d["branchBox"]}});}
                    summary["collectorNavigation"]=QJsonObject{{"schemaVersion",1},{"stationName",collector["stationName"]},{"devices",navigation}};
                }
                summaries.append(summary);
            }
            authorization = current();
            if (!validSession(authorization)) return authError(authorization);
            if (!allowed(authorization, query, published)) return forbidden(context);
            for (const auto &scene : visibleScenes)
                if (!allowed(authorization, query, published, &scene)) return forbidden(context);
            if (auto failure = verifyReadBaseline()) return *failure;
            if (location) {
                const auto names = business::auxiliary::locationDrawingNames(locationTitles);
                for (auto entry : summaries) {
                    auto summary = entry.toObject();
                    summary["name"] = names.value(summary.value("screenId").toString());
                    entry = summary;
                }
            }
            QJsonObject object{{QStringLiteral("schemaVersion"), 1}, {QStringLiteral("projectId"), query.projectId},
                {QStringLiteral("revisionId"), query.revisionId}, {QStringLiteral("screens"), summaries}};
            if (!published) object.insert(QStringLiteral("revisionRowVersion"), QString::number(revision.value()->rowVersion));
            auto response = transport::HttpResponse::json(object); disableCaching(&response); return response;
        };
        try { promise->addResult(execute()); }
        catch (...) { promise->addResult(unavailableResponse(context, false)); }
        promise->finish();
    }));
    return future;
}

} // namespace powercommscada::app
