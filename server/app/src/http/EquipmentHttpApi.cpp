#include "powercommscada/app/EquipmentHttpApi.h"
#include "powercommscada/identity/Authorization.h"
#include "powercommscada/persistence/mysql/MySqlEquipmentRepository.h"
#include "powercommscada/persistence/mysql/MySqlEngineeringSetupRepository.h"
#include "powercommscada/persistence/mysql/MySqlProjectRepository.h"
#include "powercommscada/persistence/mysql/MySqlProjectRevisionRepository.h"
#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonParseError>
#include <QMutexLocker>
#include <QPromise>
#include <QRegularExpression>
#include <QRunnable>
#include <QThread>
#include <QUrlQuery>
#include <limits>

namespace powercommscada::app {
using namespace session_http;
using persistence::DbResult;
namespace {
struct Query {
    QString projectId, revisionId, operationId;
    quint64 expectedRevision = 0, expectedDirectory = 0;
    equipment::EquipmentDirectory directory;
    QStringList additionalPermissions;
    QJsonArray templateApplications;
};
bool version(const QJsonValue &value, quint64 *out) {
    static const QRegularExpression pattern(QStringLiteral("\\A(0|[1-9][0-9]*)\\z"));
    if (!value.isString() || !pattern.match(value.toString()).hasMatch()) return false;
    bool valid = false; *out = value.toString().toULongLong(&valid);
    return valid && *out < std::numeric_limits<quint64>::max();
}
std::optional<Query> parse(const transport::HttpRequest &request, bool save, bool published, bool operation) {
    Query query;
    if (save) {
        if (!request.query.isEmpty() || !contentTypeIsJson(request) || request.body.isEmpty()
            || request.body.size() > EquipmentHttpApi::MaximumBodyBytes) return {};
        QJsonParseError error;
        auto document = QJsonDocument::fromJson(request.body, &error);
        if (error.error != QJsonParseError::NoError || !document.isObject()) return {};
        auto body = document.object();
        const QSet<QString> fields{"schemaVersion", "projectId", "revisionId", "operationId",
            "expectedRevisionRowVersion", "expectedDirectoryRowVersion", "directory"};
        if (body.size() != fields.size() + (body.contains("templateApplications") ? 1 : 0) || body.value("schemaVersion") != QJsonValue(1)) return {};
        for (auto it = body.begin(); it != body.end(); ++it) if (!fields.contains(it.key()) && it.key()!=u"templateApplications") return {};
        if(body.contains("templateApplications")){if(!body["templateApplications"].isArray()||body["templateApplications"].toArray().size()>16)return {};query.templateApplications=body["templateApplications"].toArray();}
        query.projectId = body.value("projectId").toString();
        query.revisionId = body.value("revisionId").toString();
        query.operationId = body.value("operationId").toString();
        if (!version(body.value("expectedRevisionRowVersion"), &query.expectedRevision)
            || !query.expectedRevision || !version(body.value("expectedDirectoryRowVersion"), &query.expectedDirectory)
            || !body.value("directory").isObject()
            || !equipment::decodeEquipmentDirectory(QJsonDocument(body.value("directory").toObject()).toJson(QJsonDocument::Compact), &query.directory)
            || query.directory.projectId != query.projectId) return {};
    } else {
        if (!request.body.isEmpty() || request.query.size() > 512) return {};
        QSet<QString> fields;
        for (const auto &field : QUrlQuery(request.query).queryItems(QUrl::FullyDecoded)) {
            if (fields.contains(field.first) || !equipment::isEquipmentIdentifier(field.second)) return {};
            fields.insert(field.first);
            if (field.first == "projectId") query.projectId = field.second;
            else if (!published && !operation && field.first == "revisionId") query.revisionId = field.second;
            else if (operation && field.first == "operationId") query.operationId = field.second;
            else return {};
        }
    }
    if (!equipment::isEquipmentIdentifier(query.projectId)
        || (!published && !operation && !equipment::isEquipmentIdentifier(query.revisionId))
        || ((operation || save) && !equipment::isEquipmentIdentifier(query.operationId))) return {};
    return query;
}
bool sessionValid(const identity::CurrentSessionResult &result) {
    return result.succeeded() && result.evaluatedAtUtc.isValid()
        && result.evaluatedAtUtc.timeSpec() == Qt::UTC
        && result.success->authorization.authzVersion > 0
        && result.success->authorization.authzVersion == result.success->user.authzVersion
        && identity::SessionTokenService{}.evaluate(result.success->session, result.success->user,
            result.evaluatedAtUtc) == identity::SessionState::Active;
}
bool allows(const identity::CurrentSessionResult &session, const Query &query, bool save, bool published, bool operation) {
    if (!sessionValid(session)) return false;
    QStringList required = save || operation
        ? QStringList{"equipment.edit", "project.edit", "project.structure.edit", "point.edit"}
        : published ? QStringList{"equipment.read", "point.read"}
                    : QStringList{"equipment.read", "project.edit", "point.edit"};
    required.append(query.additionalPermissions);
    identity::ResourceContext resource; resource.projectId = query.projectId;
    // Evaluate the complete set on each binding separately. A project-only
    // resource cannot match a station/area/equipment/point-scoped binding.
    for (const auto &binding : session.success->authorization.bindings) {
        const QVector<identity::RoleBinding> one{binding};
        bool granted = true;
        for (const auto &permission : required)
            granted = granted && identity::AuthorizationEvaluator{}.allows(session.success->user.userId,
                one, permission, resource, session.evaluatedAtUtc);
        if (granted) return true;
    }
    return false;
}
transport::HttpResponse denied(const transport::HttpRequest &context) {
    return publicError(context, 403, "EQUIPMENT_ACCESS_DENIED", QStringLiteral("无权访问该工程设备目录或点位"));
}
transport::HttpResponse storageError(const transport::HttpRequest &context, const persistence::DbError &error) {
    using persistence::DbErrorCode;
    if(error.diagnosticCode=="AUXILIARY_SITE_REFERENCE_INVALID")
        return publicError(context,400,"AUXILIARY_SITE_REFERENCE_INVALID",QStringLiteral("请先在现场模型中解除对应设备锚点或移除站点模型"));
    switch (error.code) {
    case DbErrorCode::NotFound: return publicError(context, 404, "EQUIPMENT_NOT_FOUND", QStringLiteral("设备目录或操作不存在"));
    case DbErrorCode::Conflict: return publicError(context, 409, "EQUIPMENT_VERSION_CONFLICT", QStringLiteral("目录、草稿或操作内容已变化，请重新核对"));
    case DbErrorCode::InvalidData: return publicError(context, 400, "EQUIPMENT_INVALID", QStringLiteral("目录或点位引用无效"));
    case DbErrorCode::PermissionDenied: return denied(context);
    case DbErrorCode::CommitResultUnknown: return publicError(context, 503, "EQUIPMENT_SAVE_RESULT_UNKNOWN", QStringLiteral("保存结果未知，请按原操作 ID 查询"));
    default: return unavailableResponse(context, error.code == DbErrorCode::CapacityExceeded);
    }
}
QJsonObject receipt(const equipment::EquipmentSaveResult &result) {
    return {{"schemaVersion", 1}, {"projectId", result.projectId}, {"revisionId", result.revisionId},
        {"operationId", result.operationId}, {"directoryRowVersion", QString::number(result.directoryRowVersion)},
        {"revisionRowVersion", QString::number(result.revisionRowVersion)},
        {"contentSha256", QString::fromLatin1(result.contentSha256.toHex())}, {"replayed", result.replayed}};
}
class MySqlBackend final : public IEquipmentHttpBackend {
public:
    std::unique_ptr<project::IProjectRepository> projects;
    std::unique_ptr<project::IProjectRevisionRepository> revisions;
    std::unique_ptr<equipment::IEquipmentRepository> equipmentRepository;
    std::unique_ptr<persistence::mysql::MySqlEngineeringSetupRepository> engineering;
    DbResult<std::optional<project::Project>> project(QStringView id) override { return projects->findById(id); }
    DbResult<std::optional<project::ProjectRevision>> revision(QStringView id) override { return revisions->findById(id); }
    DbResult<std::optional<equipment::EquipmentDirectoryRecord>> find(QStringView p, QStringView r) override { return equipmentRepository->find(p,r); }
    DbResult<QString> projectScheme(QStringView p, QStringView r) override { return engineering->projectScheme(p,r); }
    DbResult<equipment::EquipmentSaveResult> save(const equipment::EquipmentDirectoryRecord &r, quint64 d, quint64 v,
        QStringView operation, QStringView actor, std::function<bool()> authorize) override {
        return equipmentRepository->saveDraft(r,d,v,operation,actor,std::move(authorize));
    }
    DbResult<std::optional<equipment::EquipmentOperationRecord>> operation(QStringView p, QStringView o) override { return equipmentRepository->findOperation(p,o); }
};
} // namespace

EquipmentHttpBackendFactory createMySqlEquipmentHttpBackendFactory(AppConfig::IdentitySettings settings,
    std::shared_ptr<const ISecretProvider> secrets) {
    return [settings = std::move(settings), secrets = std::move(secrets)]() -> std::unique_ptr<IEquipmentHttpBackend> {
        if (!settings.enabled || !secrets) return {};
        QString password;
        if (!settings.mysql.allowEmptyPassword) {
            auto resolved = secrets->resolve(settings.mysql.passwordSecretRef);
            if (!resolved.succeeded() || !resolved.value || resolved.value->isEmpty()) return {};
            const auto bytes=resolved.value->bytes();
            password = QString::fromUtf8(bytes.data(),bytes.size());
        }
        struct Wipe { QString &value; ~Wipe(){ wipe(value); } } guard{password};
        persistence::mysql::MySqlProbeConfig config;
        config.host=settings.mysql.host; config.port=settings.mysql.port;
        config.databaseName=settings.mysql.databaseName; config.username=settings.mysql.username;
        config.connectOptions=settings.mysql.connectOptions;
        auto projects=persistence::mysql::MySqlProjectRepository::connect(config,password);
        if (!projects) return {};
        auto revisions=persistence::mysql::MySqlProjectRevisionRepository::connect(config,password);
        if (!revisions) return {};
        auto equipment=persistence::mysql::MySqlEquipmentRepository::connect(config,password);
        if (!equipment) return {};
        auto engineering=persistence::mysql::MySqlEngineeringSetupRepository::connect(config,password);
        if (!engineering) return {};
        auto result=std::make_unique<MySqlBackend>();
        result->projects=projects.takeValue(); result->revisions=revisions.takeValue();
        result->equipmentRepository=equipment.takeValue();result->engineering=engineering.takeValue();return result;
    };
}
EquipmentHttpApi::EquipmentHttpApi(identity::BoundedAuthenticationWorker &auth, AuthenticationHttpPolicy policy,
    EquipmentHttpBackendFactory backend):m_auth(auth),m_policy(std::move(policy)),m_backend(std::move(backend)) {
    m_pool.setMaxThreadCount(2); m_pool.setExpiryTimeout(-1);
}
EquipmentHttpApi::~EquipmentHttpApi(){stop();}
void EquipmentHttpApi::resume(){QMutexLocker lock(&m_mutex);m_stopping=false;}
void EquipmentHttpApi::stop(){ {QMutexLocker lock(&m_mutex);m_stopping=true;} m_pool.waitForDone(); }
qsizetype EquipmentHttpApi::inFlight()const{QMutexLocker lock(&m_mutex);return m_inFlight;}
quint64 EquipmentHttpApi::rejectedCount()const{QMutexLocker lock(&m_mutex);return m_rejected;}
QFuture<transport::HttpResponse> EquipmentHttpApi::draft(const transport::HttpRequest&r){return handle(r,Mode::Draft);}
QFuture<transport::HttpResponse> EquipmentHttpApi::published(const transport::HttpRequest&r){return handle(r,Mode::Published);}
QFuture<transport::HttpResponse> EquipmentHttpApi::saveDraft(const transport::HttpRequest&r){return handle(r,Mode::Save);}
QFuture<transport::HttpResponse> EquipmentHttpApi::operation(const transport::HttpRequest&r){return handle(r,Mode::Operation);}

QFuture<transport::HttpResponse> EquipmentHttpApi::handle(const transport::HttpRequest &request, Mode mode) {
    const bool save=mode==Mode::Save, published=mode==Mode::Published, operation=mode==Mode::Operation;
    const auto context=responseContext(request);
    const QString auditSource=request.peerAddress.isEmpty()?QStringLiteral("http.unknown"):
        QStringLiteral("http.peer:")+QString::fromLatin1(QCryptographicHash::hash(request.peerAddress.toUtf8(),QCryptographicHash::Sha256).toHex());
    if (save && !originAllowed(request,m_policy)) return ready(publicError(context,403,"AUTH_ORIGIN_REJECTED",QStringLiteral("请求来源不受信任")));
    auto raw=cookie(request,kSessionCookieName);
    if(raw.state!=CookieState::Found || !canonicalToken(raw.value)){wipe(raw.value);auto r=publicError(context,401,"AUTH_SESSION_INVALID",QStringLiteral("登录会话无效"));addClearedCookies(&r);return ready(r);}
    if(save){auto supplied=request.headers.value("x-csrf-token").toLatin1();auto expected=csrfToken(raw.value);
        bool valid=canonicalToken(supplied)&&constantTimeEqual(supplied,expected);wipe(supplied);wipe(expected);
        if(!valid){wipe(raw.value);return ready(publicError(context,403,"AUTH_CSRF_REJECTED",QStringLiteral("请求安全校验失败")));}}
    auto parsed=parse(request,save,published,operation);
    if(!parsed){wipe(raw.value);return ready(publicError(context,400,"EQUIPMENT_INVALID",QStringLiteral("设备目录请求无效")));}
    auto promise=std::make_shared<QPromise<transport::HttpResponse>>();promise->start();auto future=promise->future();
    {QMutexLocker lock(&m_mutex);if(m_stopping||m_inFlight>=MaximumInFlight){++m_rejected;wipe(raw.value);return ready(unavailableResponse(context,!m_stopping));}++m_inFlight;}
    QString token=QString::fromLatin1(raw.value);wipe(raw.value);
    m_pool.start(QRunnable::create([this,promise,context,auditSource,query=*parsed,save,published,operation,token=std::move(token),deadline=QDeadlineTimer(20000)]()mutable{
        struct End {EquipmentHttpApi*self;QString&token;~End(){wipe(token);QMutexLocker lock(&self->m_mutex);--self->m_inFlight;}} guard{this,token};
        const auto execute=[&]()->transport::HttpResponse{
            {QMutexLocker lock(&m_mutex);if(m_stopping)return unavailableResponse(context,false);}
            auto current=[&](){auto auth=m_auth.submit(identity::CurrentSessionRequest{token,{},false});
                if(!auth.accepted())return identity::CurrentSessionResult{};
                while(!auth.result.isFinished()&&!deadline.hasExpired())QThread::msleep(2);
                return auth.result.isFinished()?auth.result.result():identity::CurrentSessionResult{};};
            auto authError=[&](const identity::CurrentSessionResult&auth){
                if(auth.outcome==identity::CurrentSessionOutcome::InvalidSession){auto r=publicError(context,401,"AUTH_SESSION_INVALID",QStringLiteral("登录会话无效"));addClearedCookies(&r);return r;}
                return unavailableResponse(context,false);};
            auto authorization=current();if(!sessionValid(authorization))return authError(authorization);
            if(!allows(authorization,query,save,published,operation))return denied(context);
            auto backend=m_backend?m_backend():nullptr;if(!backend||deadline.hasExpired())return unavailableResponse(context,false);
            if(operation){auto found=backend->operation(query.projectId,query.operationId);if(!found)return storageError(context,found.error());
                if(!found.value())return publicError(context,404,"EQUIPMENT_NOT_FOUND",QStringLiteral("该操作尚无已提交凭证"));
                const auto&r=*found.value();if(!equipment::validateEquipmentOperationRecord(r)||r.projectId!=query.projectId||r.operationId!=query.operationId)return unavailableResponse(context,false);
                authorization=current();if(!sessionValid(authorization))return authError(authorization);
                if(!allows(authorization,query,false,false,true)||authorization.success->user.userId!=r.actorUserId)return denied(context);
                return transport::HttpResponse::json(receipt({r.projectId,r.revisionId,r.operationId,r.directoryRowVersion,r.revisionRowVersion,r.contentSha256,true}));}
            if(save){
                auto existing=backend->find(query.projectId,query.revisionId);
                if(!existing)return storageError(context,existing.error());
                equipment::EquipmentDirectory previous;
                if(existing.value()&&!equipment::decodeEquipmentDirectory(existing.value()->directoryJson,&previous))return unavailableResponse(context,false);
                if(previous.projectTemplates!=query.directory.projectTemplates)query.additionalPermissions={"equipment.template.edit"};
                if(query.directory.projectTemplates&&!(*query.directory.projectTemplates)["versions"].toArray().isEmpty())query.additionalPermissions.append("equipment.template.read");
                if(!query.templateApplications.isEmpty()) {
                    query.additionalPermissions.append("equipment.template.read");
                    for(const auto&v:query.templateApplications)if(v.toObject()["mode"]=="alarm"){query.additionalPermissions.append("rule.edit");break;}
                }
                if(!allows(authorization,query,true,false,false))return denied(context);
                equipment::EquipmentDirectoryRecord record;record.projectId=query.projectId;record.revisionId=query.revisionId;
                record.templateApplications=query.templateApplications;
                record.templateLibraryBaseSha256=QCryptographicHash::hash(QJsonDocument(previous.projectTemplates.value_or(QJsonObject{})).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256);
                record.rowVersion=query.expectedDirectory+1;record.directoryJson=equipment::encodeEquipmentDirectory(query.directory);
                record.sha256=QCryptographicHash::hash(record.directoryJson,QCryptographicHash::Sha256);
                record.auditContext.requestId=context.requestId;record.auditContext.sourceId=auditSource;
                record.auditContext.sessionId=authorization.success->session.sessionId;
                record.auditContext.authzVersion=authorization.success->user.authzVersion;
                auto reauthorize=[&](){auto latest=current();return !deadline.hasExpired()&&allows(latest,query,true,false,false)
                    &&latest.success->user.userId==authorization.success->user.userId;};
                if(!reauthorize())return denied(context);
                auto result=backend->save(record,query.expectedDirectory,query.expectedRevision,query.operationId,authorization.success->user.userId,reauthorize);
                if(!result)return storageError(context,result.error());
                if(result.value().projectId!=query.projectId||result.value().revisionId!=query.revisionId
                    ||result.value().operationId!=query.operationId||!result.value().directoryRowVersion||!result.value().revisionRowVersion
                    ||result.value().contentSha256!=record.sha256)return unavailableResponse(context,false);
                // A commit receipt exists, but current authorization may no
                // longer permit disclosing it. Do not report a definite failure
                // and discard the client's original operation identity.
                authorization=current();
                if(!sessionValid(authorization)||!allows(authorization,query,true,false,false))
                    return publicError(context,503,"EQUIPMENT_SAVE_RESULT_UNKNOWN",
                        QStringLiteral("保存后授权状态已变化，请重新登录并按原操作 ID 查证"));
                return transport::HttpResponse::json(receipt(result.value()));}
            auto project=backend->project(query.projectId);if(!project)return storageError(context,project.error());
            if(!project.value()||project.value()->projectId!=query.projectId||project.value()->status==project::ProjectStatus::Disabled)return publicError(context,404,"EQUIPMENT_NOT_FOUND",QStringLiteral("工程不存在"));
            if(published){if(project.value()->status!=project::ProjectStatus::Active||project.value()->activeRevisionId.isEmpty())return publicError(context,404,"EQUIPMENT_NOT_PUBLISHED",QStringLiteral("工程尚未发布"));query.revisionId=project.value()->activeRevisionId;}
            auto revision=backend->revision(query.revisionId);if(!revision)return storageError(context,revision.error());
            if(!revision.value()||revision.value()->projectId!=query.projectId||revision.value()->revisionId!=query.revisionId)return publicError(context,404,"EQUIPMENT_NOT_FOUND",QStringLiteral("修订不存在"));
            if(revision.value()->status!=(published?project::ProjectRevisionStatus::Published:project::ProjectRevisionStatus::Draft)
                ||(!published&&revision.value()->basedOnRevisionId!=project.value()->activeRevisionId))return publicError(context,409,"EQUIPMENT_VERSION_CONFLICT",QStringLiteral("修订基线已变化"));
            auto found=backend->find(query.projectId,query.revisionId);if(!found)return storageError(context,found.error());
            equipment::EquipmentDirectory directory;directory.projectId=query.projectId;quint64 row=0;
            if(found.value()){const auto&r=*found.value();if(r.projectId!=query.projectId||r.revisionId!=query.revisionId
                ||!equipment::validateEquipmentDirectoryRecord(r)||!equipment::decodeEquipmentDirectory(r.directoryJson,&directory))return unavailableResponse(context,false);row=r.rowVersion;}
            QString scheme;
            if(published){auto profile=backend->projectScheme(query.projectId,query.revisionId);
                if(!profile)return storageError(context,profile.error());scheme=profile.value();
                if(!QSet<QString>{"auxiliary","central","forward","custom"}.contains(scheme))return unavailableResponse(context,false);}
            auto latestProject=backend->project(query.projectId);auto latestRevision=backend->revision(query.revisionId);
            if(!latestProject)return storageError(context,latestProject.error());if(!latestRevision)return storageError(context,latestRevision.error());
            if(!latestProject.value()||!latestRevision.value()||latestProject.value()->activeRevisionId!=project.value()->activeRevisionId
                ||latestProject.value()->rowVersion!=project.value()->rowVersion||latestRevision.value()->rowVersion!=revision.value()->rowVersion
                ||latestRevision.value()->status!=revision.value()->status)return publicError(context,409,"EQUIPMENT_VERSION_CONFLICT",QStringLiteral("工程版本已变化"));
            if(!published&&directory.projectTemplates&&!(*directory.projectTemplates)["versions"].toArray().isEmpty())query.additionalPermissions={"equipment.template.read"};
            authorization=current();if(!sessionValid(authorization))return authError(authorization);
            if(!allows(authorization,query,false,published,false)||deadline.hasExpired())return denied(context);
            if(published){directory.projectTemplates.reset();for(auto&device:directory.equipment)device.projectTemplate.reset();}
            QJsonObject body{{"schemaVersion",1},{"projectId",query.projectId},{"revisionId",query.revisionId},
                {"revisionRowVersion",QString::number(revision.value()->rowVersion)},{"rowVersion",QString::number(row)},
                {"directory",equipment::equipmentDirectoryToJson(directory)}};
            if(published)body.insert("projectScheme",scheme);
            return transport::HttpResponse::json(body);
        };
        auto response=execute();disableCaching(&response);promise->addResult(std::move(response));promise->finish();
    }));
    return future;
}
} // namespace powercommscada::app
