#include "powercommscada/project/SclAcquisition.h"
#include "powercommscada/app/ForwardingHttpApi.h"
#include "powercommscada/app/RcdInspectionWorker.h"
#include "powercommscada/identity/Authorization.h"
#include "powercommscada/persistence/mysql/MySqlForwardingRepository.h"
#include "powercommscada/persistence/mysql/MySqlProjectRepository.h"
#include "powercommscada/persistence/mysql/MySqlProjectRevisionRepository.h"
#include "powercommscada/persistence/mysql/MySqlChannelRepository.h"
#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QJsonDocument>
#include <QJsonArray>
#include <algorithm>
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
    quint64 expectedRevision = 0, expectedConfiguration = 0;
    project::ForwardingConfiguration configuration;
    QString afterPointId, nodeId, search;
    int limit=64;
    project::DraftSourcePageRequest sourcePage;
    QByteArray rcd;
};
bool version(const QJsonValue &value, quint64 *out) {
    static const QRegularExpression pattern(QStringLiteral("\\A(0|[1-9][0-9]*)\\z"));
    if (!value.isString() || !pattern.match(value.toString()).hasMatch()) return false;
    bool valid = false; *out = value.toString().toULongLong(&valid);
    return valid && *out < std::numeric_limits<quint64>::max();
}
std::optional<Query> parse(const transport::HttpRequest &request, bool save, bool published, bool operation, bool sources, bool inspect, bool numbered) {
    Query query;
    if (numbered) {
        if (!request.query.isEmpty() || !contentTypeIsJson(request) || request.body.isEmpty() || request.body.size()>16*1024*1024) return {};
        QJsonParseError error;const auto doc=QJsonDocument::fromJson(request.body,&error);if(error.error!=QJsonParseError::NoError||!doc.isObject())return {};
        const auto body=doc.object();
        const QSet<QString> required{"schemaVersion","projectId","revisionId","expectedRevisionRowVersion","pageNumber","pageSize","nodeId","channelId","pointType","q","acquiredOnly"};
        for(auto it=body.begin();it!=body.end();++it)if(!required.contains(it.key())&&it.key()!=u"selectedPointIds"&&it.key()!=u"searchSelectionIndexes"&&it.key()!=u"includeOriginalOrder")return {};
        for(const auto &key:required)if(!body.contains(key))return {};
        if(body.value("schemaVersion")!=QJsonValue(1)||!version(body.value("expectedRevisionRowVersion"),&query.expectedRevision)||!query.expectedRevision)return {};
        query.projectId=body.value("projectId").toString();query.revisionId=body.value("revisionId").toString();
        auto &page=query.sourcePage;
        const auto pageValue=body.value("pageNumber");page.lastPage=pageValue==QJsonValue("last");
        if(!page.lastPage&&(!pageValue.isDouble()||pageValue.toDouble()!=pageValue.toInt()||pageValue.toInt()<1))return {};
        page.pageNumber=page.lastPage?1:pageValue.toInt();
        const auto size=body.value("pageSize");if(!size.isDouble()||size.toDouble()!=size.toInt()||!QSet<int>{10,20,50,100}.contains(size.toInt()))return {};
        page.pageSize=size.toInt();page.limit=page.pageSize;
        for(const auto &key:{"nodeId","channelId","pointType","q"})if(!body.value(key).isString())return {};
        page.nodeId=body.value("nodeId").toString();page.channelId=body.value("channelId").toString();page.pointType=body.value("pointType").toString();
        if((!page.nodeId.isEmpty()&&!project::isForwardingIdentifier(page.nodeId))||(!page.channelId.isEmpty()&&!project::isForwardingIdentifier(page.channelId)))return {};
        project::LogicalPointType pointType;if(!page.pointType.isEmpty()&&!project::parseLogicalPointType(page.pointType,&pointType))return {};
        if(body.value("q").toString().size()>128||body.value("q").toString().contains(QRegularExpression("[\\x00-\\x1f\\x7f]")))return {};
        page.search=body.value("q").toString().trimmed().toCaseFolded();
        if(page.search.size()>128||page.search.contains(QRegularExpression("[\\x00-\\x1f\\x7f]"))||!body.value("acquiredOnly").isBool())return {};
        page.acquiredOnly=body.value("acquiredOnly").toBool();page.selectedOnly=body.contains("selectedPointIds");
        page.includeOriginalOrder=body.contains("includeOriginalOrder");
        if(page.includeOriginalOrder&&(body.value("includeOriginalOrder")!=QJsonValue(true)||page.pageNumber!=1||page.lastPage||page.nodeId.isEmpty()||page.channelId.isEmpty()||!page.pointType.isEmpty()||!page.search.isEmpty()||!page.acquiredOnly||page.selectedOnly))return {};
        const auto ids=[&](const char *key,QStringList *out,bool unique){if(!body.contains(key))return true;if(!body.value(key).isArray()||body.value(key).toArray().size()>project::MaximumForwardingMappings)return false;QSet<QString> seen;for(const auto &value:body.value(key).toArray()){if(!value.isString()||!project::isForwardingIdentifier(value.toString())||(unique&&seen.contains(value.toString())))return false;seen.insert(value.toString());out->append(value.toString());}return true;};
        if(!ids("selectedPointIds",&page.selectedPointIds,false))return {};
        if(body.contains("searchSelectionIndexes")){
            if(!page.selectedOnly||!body.value("searchSelectionIndexes").isArray()||body.value("searchSelectionIndexes").toArray().size()>project::MaximumForwardingMappings)return {};
            QSet<int> seen;for(const auto &value:body.value("searchSelectionIndexes").toArray()){if(!value.isDouble()||value.toDouble()!=value.toInt()||value.toInt()<0||value.toInt()>=page.selectedPointIds.size()||seen.contains(value.toInt()))return {};seen.insert(value.toInt());page.searchSelectionIndexes.append(value.toInt());}
        }
        query.nodeId=page.nodeId;query.search=page.search;query.limit=page.pageSize;
    } else if (inspect) {
        if (!request.query.isEmpty() || !contentTypeIsJson(request) || request.body.isEmpty() || request.body.size()>ForwardingHttpApi::MaximumBodyBytes) return {};
        QJsonParseError error;const auto doc=QJsonDocument::fromJson(request.body,&error);
        if(error.error!=QJsonParseError::NoError||!doc.isObject())return {};
        const auto body=doc.object();if(body.size()!=4||body.value("schemaVersion")!=QJsonValue(1)||!body.value("contentBase64").isString())return {};
        query.projectId=body.value("projectId").toString();query.revisionId=body.value("revisionId").toString();
        const auto encoded=body.value("contentBase64").toString().toLatin1();
        const auto decoded=QByteArray::fromBase64Encoding(encoded,QByteArray::AbortOnBase64DecodingErrors);
        if(!decoded||decoded.decoded.isEmpty()||decoded.decoded.size()>1024*1024||decoded.decoded.toBase64()!=encoded)return {};
        query.rcd=decoded.decoded;
    } else if (save) {
        if (!request.query.isEmpty() || !contentTypeIsJson(request) || request.body.isEmpty()
            || request.body.size() > ForwardingHttpApi::MaximumBodyBytes) return {};
        QJsonParseError error;
        auto document = QJsonDocument::fromJson(request.body, &error);
        if (error.error != QJsonParseError::NoError || !document.isObject()) return {};
        auto body = document.object();
        const QSet<QString> fields{"schemaVersion", "projectId", "revisionId", "operationId",
            "expectedRevisionRowVersion", "expectedConfigurationRowVersion", "configuration"};
        if (body.size() != fields.size() || body.value("schemaVersion") != QJsonValue(1)) return {};
        for (auto it = body.begin(); it != body.end(); ++it) if (!fields.contains(it.key())) return {};
        query.projectId = body.value("projectId").toString();
        query.revisionId = body.value("revisionId").toString();
        query.operationId = body.value("operationId").toString();
        if (!version(body.value("expectedRevisionRowVersion"), &query.expectedRevision)
            || !query.expectedRevision || !version(body.value("expectedConfigurationRowVersion"), &query.expectedConfiguration)
            || !body.value("configuration").isObject()
            || !project::decodeForwardingConfiguration(QJsonDocument(body.value("configuration").toObject()).toJson(QJsonDocument::Compact), &query.configuration)
            || query.configuration.projectId != query.projectId) return {};
    } else {
        if (!request.body.isEmpty() || request.query.size() > (sources?2048:512)) return {};
        QSet<QString> fields;
        for (const auto &field : QUrlQuery(request.query).queryItems(QUrl::FullyDecoded)) {
            if (fields.contains(field.first)) return {};
            fields.insert(field.first);
            if(sources&&field.first=="q") {if(field.second.size()>128)return {};query.search=field.second.trimmed().toCaseFolded();continue;}
            if(sources&&field.first=="limit") {quint64 limit=0;if(!version(QJsonValue(field.second),&limit)||!limit||limit>quint64(project::MaximumDraftSourcePageSize))return {};query.limit=int(limit);continue;}
            if(sources&&(field.first=="afterPointId"||field.first=="nodeId")) {
                if(!field.second.isEmpty()&&!project::isForwardingIdentifier(field.second))return {};
                if(field.first=="afterPointId")query.afterPointId=field.second;else query.nodeId=field.second;
                continue;
            }
            if(!project::isForwardingIdentifier(field.second))return {};
            if (field.first == "projectId") query.projectId = field.second;
            else if (!published && !operation && field.first == "revisionId") query.revisionId = field.second;
            else if (operation && field.first == "operationId") query.operationId = field.second;
            else return {};
        }
    }
    if (!project::isForwardingIdentifier(query.projectId)
        || (!published && !operation && !project::isForwardingIdentifier(query.revisionId))
        || ((operation || save) && !project::isForwardingIdentifier(query.operationId))) return {};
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
    const QStringList required = save || operation
        ? QStringList{"forwarding.edit", "project.edit", "point.read"}
        : published ? QStringList{"forwarding.read", "point.read"}
                    : QStringList{"forwarding.read", "project.edit", "point.read"};
    identity::ResourceContext resource; resource.projectId = query.projectId;
    // Evaluate the complete set on each binding separately. A project-only
    // resource cannot match a station/area/forwarding/point-scoped binding.
    for (const auto &binding : session.success->authorization.bindings) {
        const QVector<identity::RoleBinding> one{binding};
        bool granted = true;
        for (const auto &permission : required)
            granted = granted && identity::AuthorizationEvaluator{}.allows(session.success->user.userId,
                one, permission, resource, session.evaluatedAtUtc);
        const auto entry = [&](QStringView permission) {
            return identity::AuthorizationEvaluator{}.allows(session.success->user.userId,
                one, permission, resource, session.evaluatedAtUtc);
        };
        granted = granted && (entry(u"workspace.engineering.enter")
            || (published && entry(u"workspace.ops.enter")));
        if (granted) return true;
    }
    return false;
}
transport::HttpResponse denied(const transport::HttpRequest &context) {
    return publicError(context, 403, "FORWARDING_ACCESS_DENIED", QStringLiteral("无权访问该工程转发配置或点位"));
}
transport::HttpResponse storageError(const transport::HttpRequest &context, const persistence::DbError &error) {
    using persistence::DbErrorCode;
    switch (error.code) {
    case DbErrorCode::NotFound: return publicError(context, 404, "FORWARDING_NOT_FOUND", QStringLiteral("转发配置或操作不存在"));
    case DbErrorCode::Conflict: return publicError(context, 409, "FORWARDING_VERSION_CONFLICT", QStringLiteral("配置、草稿或操作内容已变化，请重新核对"));
    case DbErrorCode::InvalidData: return publicError(context, 400, "FORWARDING_INVALID", QStringLiteral("配置或点位引用无效"));
    case DbErrorCode::PermissionDenied: return denied(context);
    case DbErrorCode::CommitResultUnknown: return publicError(context, 503, "FORWARDING_SAVE_RESULT_UNKNOWN", QStringLiteral("保存结果未知，请按原操作 ID 查询"));
    default: return unavailableResponse(context, error.code == DbErrorCode::CapacityExceeded);
    }
}
QJsonObject receipt(const project::ForwardingSaveResult &result) {
    return {{"schemaVersion", 1}, {"projectId", result.projectId}, {"revisionId", result.revisionId},
        {"operationId", result.operationId}, {"configurationRowVersion", QString::number(result.configurationRowVersion)},
        {"revisionRowVersion", QString::number(result.revisionRowVersion)},
        {"contentSha256", QString::fromLatin1(result.contentSha256.toHex())}, {"replayed", result.replayed}};
}
class MySqlBackend final : public IForwardingHttpBackend {
public:
    std::unique_ptr<project::IProjectRepository> projects;
    std::unique_ptr<persistence::mysql::MySqlProjectRevisionRepository> revisions;
    std::unique_ptr<project::IForwardingRepository> forwardingRepository;
    std::unique_ptr<project::IChannelRepository> channelRepository;
    DbResult<std::optional<project::Project>> project(QStringView id) override { return projects->findById(id); }
    DbResult<std::optional<project::ProjectRevision>> revision(QStringView id) override { return revisions->findById(id); }
    DbResult<std::optional<project::ForwardingConfigurationRecord>> find(QStringView p, QStringView r) override { return forwardingRepository->find(p,r); }
    DbResult<project::ForwardingSaveResult> save(const project::ForwardingConfigurationRecord &r, quint64 d, quint64 v,
        QStringView operation, QStringView actor, std::function<bool()> authorize) override {
        return forwardingRepository->saveDraft(r,d,v,operation,actor,std::move(authorize));
    }
    DbResult<std::optional<project::ForwardingOperationRecord>> operation(QStringView p, QStringView o) override { return forwardingRepository->findOperation(p,o); }
    DbResult<project::DraftRuntimeModelSource> sources(QStringView revision, const project::DraftSourcePageRequest &page) override {return revisions->loadDraftSourcePage(revision,page);}
    DbResult<QList<project::Channel>> channels(QStringView revision) override {
        QList<project::Channel> all;
        QString after;
        for (;;) {
            auto page=channelRepository->list(revision,after,101);
            if(!page)return DbResult<QList<project::Channel>>::failure(page.error());
            const auto rows=page.takeValue();
            all.append(rows);
            if(all.size()>256)return DbResult<QList<project::Channel>>::failure({persistence::DbErrorCode::CapacityExceeded,QStringLiteral("通道数量超过运行查询上限"),{},false});
            if(rows.size()<101)break;
            after=rows.last().channelId;
        }
        return DbResult<QList<project::Channel>>::success(std::move(all));
    }
};
} // namespace

ForwardingHttpBackendFactory createMySqlForwardingHttpBackendFactory(AppConfig::IdentitySettings settings,
    std::shared_ptr<const ISecretProvider> secrets) {
    return [settings = std::move(settings), secrets = std::move(secrets)]() -> std::unique_ptr<IForwardingHttpBackend> {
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
        auto forwarding=persistence::mysql::MySqlForwardingRepository::connect(config,password);
        if (!forwarding) return {};
        auto channels=persistence::mysql::MySqlChannelRepository::connect(config,password);
        if (!channels) return {};
        auto result=std::make_unique<MySqlBackend>();
        result->projects=projects.takeValue(); result->revisions=revisions.takeValue();
        result->forwardingRepository=forwarding.takeValue(); result->channelRepository=channels.takeValue(); return result;
    };
}
ForwardingHttpApi::ForwardingHttpApi(identity::BoundedAuthenticationWorker &auth, AuthenticationHttpPolicy policy,
    ForwardingHttpBackendFactory backend, std::function<QJsonObject(QStringView,QStringView,QStringView)> runtime):m_auth(auth),m_policy(std::move(policy)),m_backend(std::move(backend)),m_runtime(std::move(runtime)) {
    m_pool.setMaxThreadCount(2); m_pool.setExpiryTimeout(-1);
}
ForwardingHttpApi::~ForwardingHttpApi(){stop();}
void ForwardingHttpApi::resume(){QMutexLocker lock(&m_mutex);m_stopping=false;}
void ForwardingHttpApi::stop(){ {QMutexLocker lock(&m_mutex);m_stopping=true;} m_pool.waitForDone(); }
qsizetype ForwardingHttpApi::inFlight()const{QMutexLocker lock(&m_mutex);return m_inFlight;}
quint64 ForwardingHttpApi::rejectedCount()const{QMutexLocker lock(&m_mutex);return m_rejected;}
QFuture<transport::HttpResponse> ForwardingHttpApi::draft(const transport::HttpRequest&r){return handle(r,Mode::Draft);}
QFuture<transport::HttpResponse> ForwardingHttpApi::runtime(const transport::HttpRequest&r){return handle(r,Mode::Runtime);}
QFuture<transport::HttpResponse> ForwardingHttpApi::published(const transport::HttpRequest&r){return handle(r,Mode::Published);}
QFuture<transport::HttpResponse> ForwardingHttpApi::saveDraft(const transport::HttpRequest&r){return handle(r,Mode::Save);}
QFuture<transport::HttpResponse> ForwardingHttpApi::operation(const transport::HttpRequest&r){return handle(r,Mode::Operation);}
QFuture<transport::HttpResponse> ForwardingHttpApi::sources(const transport::HttpRequest&r){return handle(r,Mode::Sources);}
QFuture<transport::HttpResponse> ForwardingHttpApi::inspectRcd(const transport::HttpRequest&r){return handle(r,Mode::InspectRcd);}
QFuture<transport::HttpResponse> ForwardingHttpApi::sourcePage(const transport::HttpRequest&r){return handle(r,Mode::SourcePage);}

QFuture<transport::HttpResponse> ForwardingHttpApi::handle(const transport::HttpRequest &request, Mode mode) {
    const bool save=mode==Mode::Save, runtime=mode==Mode::Runtime, published=mode==Mode::Published||runtime, operation=mode==Mode::Operation, numbered=mode==Mode::SourcePage, sources=mode==Mode::Sources||numbered, inspect=mode==Mode::InspectRcd;
    const auto context=responseContext(request);
    if ((save||inspect||numbered) && !originAllowed(request,m_policy)) return ready(publicError(context,403,"AUTH_ORIGIN_REJECTED",QStringLiteral("请求来源不受信任")));
    auto raw=cookie(request,kSessionCookieName);
    if(raw.state!=CookieState::Found || !canonicalToken(raw.value)){wipe(raw.value);auto r=publicError(context,401,"AUTH_SESSION_INVALID",QStringLiteral("登录会话无效"));addClearedCookies(&r);return ready(r);}
    if(save||inspect||numbered){auto supplied=request.headers.value("x-csrf-token").toLatin1();auto expected=csrfToken(raw.value);
        bool valid=canonicalToken(supplied)&&constantTimeEqual(supplied,expected);wipe(supplied);wipe(expected);
        if(!valid){wipe(raw.value);return ready(publicError(context,403,"AUTH_CSRF_REJECTED",QStringLiteral("请求安全校验失败")));}}
    auto parsed=parse(request,save,published,operation,sources,inspect,numbered);
    if(!parsed){wipe(raw.value);return ready(publicError(context,400,"FORWARDING_INVALID",QStringLiteral("转发配置请求无效")));}
    auto promise=std::make_shared<QPromise<transport::HttpResponse>>();promise->start();auto future=promise->future();
    {QMutexLocker lock(&m_mutex);if(m_stopping||m_inFlight>=MaximumInFlight){++m_rejected;wipe(raw.value);return ready(unavailableResponse(context,!m_stopping));}++m_inFlight;}
    QString token=QString::fromLatin1(raw.value);wipe(raw.value);
    const bool large=(save && project::forwardingLargeCapacityConfiguration(parsed->configuration))
        || (numbered && parsed->sourcePage.selectedPointIds.size()>40000);
    m_pool.start(QRunnable::create([this,promise,context,query=*parsed,save,published,runtime,operation,sources,inspect,numbered,token=std::move(token),deadline=QDeadlineTimer(large ? project::LargeForwardingBudgetMillis : project::NormalForwardingBudgetMillis)]()mutable{
        struct End {ForwardingHttpApi*self;QString&token;~End(){wipe(token);QMutexLocker lock(&self->m_mutex);--self->m_inFlight;}} guard{this,token};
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
            if(!allows(authorization,query,save||inspect,published,operation))return denied(context);
            auto backend=m_backend?m_backend():nullptr;if(!backend||deadline.hasExpired())return unavailableResponse(context,false);
            if(operation){auto found=backend->operation(query.projectId,query.operationId);if(!found)return storageError(context,found.error());
                if(!found.value())return publicError(context,404,"FORWARDING_NOT_FOUND",QStringLiteral("该操作尚无已提交凭证"));
                const auto&r=*found.value();if(!project::validateForwardingOperationRecord(r)||r.projectId!=query.projectId||r.operationId!=query.operationId)return unavailableResponse(context,false);
                authorization=current();if(!sessionValid(authorization))return authError(authorization);
                if(!allows(authorization,query,false,false,true)||authorization.success->user.userId!=r.actorUserId)return denied(context);
                return transport::HttpResponse::json(receipt({r.projectId,r.revisionId,r.operationId,r.configurationRowVersion,r.revisionRowVersion,r.contentSha256,true}));}
            if(save){project::ForwardingConfigurationRecord record;record.projectId=query.projectId;record.revisionId=query.revisionId;
                record.rowVersion=query.expectedConfiguration+1;record.configurationJson=project::encodeForwardingConfiguration(query.configuration);
                record.sha256=QCryptographicHash::hash(record.configurationJson,QCryptographicHash::Sha256);
                auto reauthorize=[&](){auto latest=current();return !deadline.hasExpired()&&allows(latest,query,true,false,false)
                    &&latest.success->user.userId==authorization.success->user.userId;};
                if(!reauthorize())return denied(context);
                auto result=backend->save(record,query.expectedConfiguration,query.expectedRevision,query.operationId,authorization.success->user.userId,reauthorize);
                if(!result)return storageError(context,result.error());
                if(result.value().projectId!=query.projectId||result.value().revisionId!=query.revisionId
                    ||result.value().operationId!=query.operationId||!result.value().configurationRowVersion||!result.value().revisionRowVersion
                    ||result.value().contentSha256!=record.sha256)return unavailableResponse(context,false);
                // A commit receipt exists, but current authorization may no
                // longer permit disclosing it. Do not report a definite failure
                // and discard the client's original operation identity.
                authorization=current();
                if(!sessionValid(authorization)||!allows(authorization,query,true,false,false))
                    return publicError(context,503,"FORWARDING_SAVE_RESULT_UNKNOWN",
                        QStringLiteral("保存后授权状态已变化，请重新登录并按原操作 ID 查证"));
                return transport::HttpResponse::json(receipt(result.value()));}
            auto project=backend->project(query.projectId);if(!project)return storageError(context,project.error());
            if(!project.value()||project.value()->projectId!=query.projectId||project.value()->status==project::ProjectStatus::Disabled)return publicError(context,404,"FORWARDING_NOT_FOUND",QStringLiteral("工程不存在"));
            if(published){if(project.value()->status!=project::ProjectStatus::Active||project.value()->activeRevisionId.isEmpty())return publicError(context,404,"FORWARDING_NOT_PUBLISHED",QStringLiteral("工程尚未发布"));query.revisionId=project.value()->activeRevisionId;}
            auto revision=backend->revision(query.revisionId);if(!revision)return storageError(context,revision.error());
            if(!revision.value()||revision.value()->projectId!=query.projectId||revision.value()->revisionId!=query.revisionId)return publicError(context,404,"FORWARDING_NOT_FOUND",QStringLiteral("修订不存在"));
            if(revision.value()->status!=(published?project::ProjectRevisionStatus::Published:project::ProjectRevisionStatus::Draft)
                ||(!published&&revision.value()->basedOnRevisionId!=project.value()->activeRevisionId))return publicError(context,409,"FORWARDING_VERSION_CONFLICT",QStringLiteral("修订基线已变化"));
            if(inspect){
                const auto inspected=runRcdInspector(query.rcd);
                if(!inspected)return publicError(context,inspected.unavailable?503:400,inspected.unavailable?"RCD_INSPECT_UNAVAILABLE":"RCD_INVALID",inspected.error);
                if(deadline.hasExpired())return unavailableResponse(context,false);
                auto latestProject=backend->project(query.projectId);auto latestRevision=backend->revision(query.revisionId);
                if(!latestProject)return storageError(context,latestProject.error());if(!latestRevision)return storageError(context,latestRevision.error());
                if(!latestProject.value()||!latestRevision.value()||latestProject.value()->rowVersion!=project.value()->rowVersion
                    ||latestProject.value()->activeRevisionId!=project.value()->activeRevisionId||latestRevision.value()->rowVersion!=revision.value()->rowVersion
                    ||latestRevision.value()->status!=project::ProjectRevisionStatus::Draft)
                    return publicError(context,409,"FORWARDING_VERSION_CONFLICT",QStringLiteral("工程版本已变化"));
                authorization=current();if(!sessionValid(authorization))return authError(authorization);
                if(!allows(authorization,query,true,false,false)||deadline.hasExpired())return denied(context);
                auto result=inspected.value;result.insert("schemaVersion",1);result.insert("projectId",query.projectId);
                result.insert("revisionId",query.revisionId);result.insert("revisionRowVersion",QString::number(revision.value()->rowVersion));
                return transport::HttpResponse::json(result);
            }
            if(sources){
                if(numbered&&query.expectedRevision!=revision.value()->rowVersion)return publicError(context,409,"FORWARDING_VERSION_CONFLICT",QStringLiteral("源点修订已变化"));
                const auto sourceRequest=numbered?query.sourcePage:project::DraftSourcePageRequest{query.afterPointId,query.search,query.nodeId,query.limit+1};
                auto loaded=backend->sources(query.revisionId,sourceRequest);if(!loaded)return storageError(context,loaded.error());
                auto snapshot=loaded.takeValue();
                if(snapshot.revision.projectId!=query.projectId||snapshot.revision.revisionId!=query.revisionId
                    ||snapshot.revision.rowVersion!=revision.value()->rowVersion||snapshot.revision.status!=project::ProjectRevisionStatus::Draft)
                    return publicError(context,409,"FORWARDING_VERSION_CONFLICT",QStringLiteral("源点修订已变化"));
                QHash<QString,project::Channel> channels;QSet<QString> nodes;
                for(const auto &channel:snapshot.channels){channels.insert(channel.channelId,channel);
                    if(channel.enabled&&channel.role!=project::ChannelRole::Forward&&((channel.protocolId==u"iec104"&&channel.iec104Client)||channel.protocolId==u"iec61850")
                        &&project::isForwardingIdentifier(channel.nodeId)&&channel.nodeId!=u"unassigned")nodes.insert(channel.nodeId);}
                if(snapshot.forwarding)for(const auto &destination:snapshot.forwarding->destinations)if(project::isForwardingIdentifier(destination.nodeId)&&destination.nodeId!=u"unassigned")nodes.insert(destination.nodeId);
                QHash<QString,rules::CalculationDefinition> calculations;if(snapshot.calculations)for(const auto &d:snapshot.calculations->definitions)calculations.insert(d.pointId,d);
                auto nodeIds=nodes.values();std::sort(nodeIds.begin(),nodeIds.end());QJsonArray nodeRows;
                for(const auto &node:nodeIds)nodeRows.append(QJsonObject{{"nodeId",node}});
                std::sort(snapshot.points.begin(),snapshot.points.end(),[](const auto &a,const auto &b){return a.pointId<b.pointId;});
                QJsonArray rows;
                int sourceRow=0;
                for(const auto &point:snapshot.points){
                    if(!numbered&&(point.pointId<=query.afterPointId||(!query.search.isEmpty()&&!point.pointId.toCaseFolded().contains(query.search)&&!point.name.toCaseFolded().contains(query.search))))continue;
                    QJsonArray bindings;int enabled=0,usable=0;bool nodeMatches=query.nodeId.isEmpty();
                    for(const auto &input:point.iec104Inputs){const auto channel=channels.constFind(input.channelId);const auto node=channel==channels.cend()?QString{}:channel->nodeId;
                        nodeMatches=nodeMatches||node==query.nodeId;
                        if(input.enabled){++enabled;if(channel!=channels.cend()&&channel->enabled&&channel->role!=project::ChannelRole::Forward
                            &&channel->protocolId==u"iec104"&&channel->iec104Client&&nodes.contains(node))++usable;}
                        bindings.append(QJsonObject{{"bindingId",input.bindingId},{"channelId",input.channelId},{"nodeId",node},{"enabled",input.enabled},{"ioa",int(input.ioa)},{"typeId",int(input.typeId)}});}
                    const auto mms=snapshot.mmsPointOrigins.value(point.pointId).toObject();
                    if(!mms.isEmpty()){
                        const auto channel=channels.constFind(mms["channelId"].toString());
                        if(channel==channels.cend()||channel->protocolId!="iec61850")return unavailableResponse(context,false);
                        nodeMatches=nodeMatches||channel->nodeId==query.nodeId;
                        if(channel->enabled){++enabled;if(nodes.contains(channel->nodeId))++usable;}
                        bindings.append(QJsonObject{{"bindingId",project::sclBindingId(point.pointId)},{"channelId",channel->channelId},{"nodeId",channel->nodeId},
                            {"enabled",channel->enabled},{"protocol","iec61850"},{"reference",mms["sourcePointKey"]},{"mmsType",mms["mmsType"]}});
                    }
                    if(calculations.contains(point.pointId)&&point.iec104Inputs.isEmpty())nodeMatches=query.nodeId.isEmpty()||nodes.contains(query.nodeId);
                    if(!nodeMatches)continue;
                    QString status=bindings.isEmpty()?QStringLiteral("unbound"):enabled>1?QStringLiteral("ambiguous"):(enabled==1&&usable==1)?QStringLiteral("active"):QStringLiteral("disabled");
                    if(point.type!=project::LogicalPointType::SinglePoint&&point.type!=project::LogicalPointType::DoublePoint&&point.type!=project::LogicalPointType::Analog&&point.type!=project::LogicalPointType::Counter)status=QStringLiteral("unsupported");
                    QJsonObject row{{"pointId",point.pointId},{"name",point.name},{"type",project::logicalPointTypeName(point.type)},
                        {"unit",point.unit},{"sourceStatus",status},{"sources",bindings}};
                    if(calculations.contains(point.pointId)&&point.iec104Inputs.isEmpty()){
                        const auto &d=calculations[point.pointId];row["sourceKind"]="calculated";row["valueType"]=d.valueType==rules::CalculationValueType::Boolean?"boolean":d.valueType==rules::CalculationValueType::Int64?"int64":"float64";row["sourceStatus"]="active";
                    }
                    if(numbered&&query.sourcePage.selectedOnly){
                        if(sourceRow>=snapshot.sourceSelectionIndexes.size())return unavailableResponse(context,false);
                        const int index=snapshot.sourceSelectionIndexes[sourceRow];
                        if(index<0||index>=query.sourcePage.selectedPointIds.size()||query.sourcePage.selectedPointIds[index]!=point.pointId)return unavailableResponse(context,false);
                        row.insert("selectionIndex",index);
                    }
                    ++sourceRow;rows.append(row);
                    if(rows.size()>query.limit)break;
                }
                QString after;if(rows.size()>query.limit){rows.removeLast();after=rows.last().toObject().value("pointId").toString();}
                auto latestProject=backend->project(query.projectId);auto latestRevision=backend->revision(query.revisionId);
                if(!latestProject)return storageError(context,latestProject.error());if(!latestRevision)return storageError(context,latestRevision.error());
                if(!latestProject.value()||!latestRevision.value()||latestProject.value()->rowVersion!=project.value()->rowVersion
                    ||latestProject.value()->activeRevisionId!=project.value()->activeRevisionId||latestRevision.value()->rowVersion!=snapshot.revision.rowVersion
                    ||latestRevision.value()->status!=project::ProjectRevisionStatus::Draft)
                    return publicError(context,409,"FORWARDING_VERSION_CONFLICT",QStringLiteral("源点修订已变化"));
                authorization=current();if(!sessionValid(authorization))return authError(authorization);
                if(!allows(authorization,query,false,false,false)||deadline.hasExpired())return denied(context);
                QJsonObject result{{"schemaVersion",1},{"projectId",query.projectId},{"revisionId",query.revisionId},
                    {"revisionRowVersion",QString::number(snapshot.revision.rowVersion)},{"nodes",nodeRows},{"points",rows},{"nextAfterPointId",after}};
                if(numbered){
                    if(snapshot.sourcePageNumber<1||snapshot.sourceTotalPages<1||snapshot.sourcePageNumber>snapshot.sourceTotalPages||snapshot.sourceTotalCount>200000||snapshot.sourceTotalPages!=qMax(1,int((snapshot.sourceTotalCount+query.limit-1)/query.limit))||rows.size()!=qMin<quint64>(query.limit,snapshot.sourceTotalCount-quint64(snapshot.sourcePageNumber-1)*query.limit))return unavailableResponse(context,false);
                    QJsonArray channelRows;for(const auto &channel:snapshot.channels)if(channel.role!=project::ChannelRole::Forward&&channel.protocolId==u"iec104"&&channel.iec104Client&&(query.nodeId.isEmpty()||channel.nodeId==query.nodeId))channelRows.append(QJsonObject{{"channelId",channel.channelId},{"nodeId",channel.nodeId},{"name",snapshot.sourceChannelNames.value(channel.channelId,channel.channelId)}});
                    result.insert("channels",channelRows);result.insert("totalCount",double(snapshot.sourceTotalCount));result.insert("pageNumber",snapshot.sourcePageNumber);result.insert("pageSize",query.limit);result.insert("totalPages",snapshot.sourceTotalPages);
                    if(query.sourcePage.includeOriginalOrder)result.insert("originalOrder",snapshot.originalOrder);
                }
                return transport::HttpResponse::json(result);
            }
            auto found=backend->find(query.projectId,query.revisionId);if(!found)return storageError(context,found.error());
            project::ForwardingConfiguration configuration;configuration.projectId=query.projectId;quint64 row=0;
            if(found.value()){const auto&r=*found.value();if(r.configurationJson.size()>8*1024*1024)deadline.setRemainingTime(project::LargeForwardingBudgetMillis);if(r.projectId!=query.projectId||r.revisionId!=query.revisionId
                ||!project::validateForwardingConfigurationRecord(r)||!project::decodeForwardingConfiguration(r.configurationJson,&configuration))return unavailableResponse(context,false);row=r.rowVersion;}
            QJsonArray runtimeNodes;
            if(runtime) {
                QSet<QString> nodes;
                for(const auto &destination:configuration.destinations) nodes.insert(destination.nodeId);
                const auto channels=backend->channels(query.revisionId);
                if(!channels)return storageError(context,channels.error());
                for(const auto &channel:channels.value())
                    if(channel.projectId==query.projectId&&channel.revisionId==query.revisionId
                        &&channel.role!=project::ChannelRole::Forward&&project::isForwardingIdentifier(channel.nodeId)
                        &&channel.nodeId!=u"unassigned")nodes.insert(channel.nodeId);
                nodes.remove(QString{});
                if(nodes.size()>128)return unavailableResponse(context,true);
                auto orderedNodes=nodes.values();std::sort(orderedNodes.begin(),orderedNodes.end());
                for(const auto &node:orderedNodes) {
                    auto observation=m_runtime?m_runtime(node,query.projectId,query.revisionId):QJsonObject{{"status","unknown"},{"validForMillis",0},{"runtimeStatistics",QJsonArray{}}};
                    QJsonArray outputs;
                    for(const auto &destination:configuration.destinations) if(destination.nodeId==node) {
                        const auto bytes=QJsonDocument(QJsonArray{"channel",query.projectId,destination.destinationId,QString{}}).toJson(QJsonDocument::Compact);
                        outputs.append(QJsonObject{{"destinationId",destination.destinationId},{"channelId","fw-channel-"+QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex().left(40))}});
                    }
                    runtimeNodes.append(QJsonObject{{"nodeId",node},{"outputs",outputs},{"observation",observation}});
                }
            }
            auto latestProject=backend->project(query.projectId);auto latestRevision=backend->revision(query.revisionId);
            if(!latestProject)return storageError(context,latestProject.error());if(!latestRevision)return storageError(context,latestRevision.error());
            if(!latestProject.value()||!latestRevision.value()||latestProject.value()->activeRevisionId!=project.value()->activeRevisionId
                ||latestProject.value()->rowVersion!=project.value()->rowVersion||latestRevision.value()->rowVersion!=revision.value()->rowVersion
                ||latestRevision.value()->status!=revision.value()->status)return publicError(context,409,"FORWARDING_VERSION_CONFLICT",QStringLiteral("工程版本已变化"));
            authorization=current();if(!sessionValid(authorization))return authError(authorization);
            if(!allows(authorization,query,false,published,false)||deadline.hasExpired())return denied(context);
            if(runtime) return transport::HttpResponse::json({{"schemaVersion",1},{"projectId",query.projectId},{"revisionId",query.revisionId},{"nodes",runtimeNodes}});
            return transport::HttpResponse::json({{"schemaVersion",1},{"projectId",query.projectId},{"revisionId",query.revisionId},
                {"revisionRowVersion",QString::number(revision.value()->rowVersion)},{"configurationRowVersion",QString::number(row)},
                {"contentSha256",QString::fromLatin1(QCryptographicHash::hash(project::encodeForwardingConfiguration(configuration),QCryptographicHash::Sha256).toHex())},
                {"configuration",project::forwardingConfigurationToJson(configuration)}});
        };
        auto response=execute();disableCaching(&response);promise->addResult(std::move(response));promise->finish();
    }));
    return future;
}
} // namespace powercommscada::app
