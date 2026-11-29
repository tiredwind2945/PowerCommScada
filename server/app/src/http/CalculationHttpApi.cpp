#include "powercommscada/app/CalculationHttpApi.h"
#include "powercommscada/identity/Authorization.h"
#include "powercommscada/persistence/mysql/MySqlCalculationRepository.h"
#include "powercommscada/persistence/mysql/MySqlProjectRepository.h"
#include "powercommscada/persistence/mysql/MySqlProjectRevisionRepository.h"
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
    project::CalculationConfiguration configuration;
    QString afterPointId, nodeId, search;
    int limit=64;
};
bool version(const QJsonValue &value, quint64 *out) {
    static const QRegularExpression pattern(QStringLiteral("\\A(0|[1-9][0-9]*)\\z"));
    if (!value.isString() || !pattern.match(value.toString()).hasMatch()) return false;
    bool valid = false; *out = value.toString().toULongLong(&valid);
    return valid && *out < std::numeric_limits<quint64>::max();
}
std::optional<Query> parse(const transport::HttpRequest &request, bool save, bool published, bool operation, bool sources) {
    Query query;
    if (save) {
        if (!request.query.isEmpty() || !contentTypeIsJson(request) || request.body.isEmpty()
            || request.body.size() > CalculationHttpApi::MaximumBodyBytes) return {};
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
            || !project::decodeCalculationConfiguration(QJsonDocument(body.value("configuration").toObject()).toJson(QJsonDocument::Compact), &query.configuration)
            || query.configuration.projectId != query.projectId) return {};
    } else {
        if (!request.body.isEmpty() || request.query.size() > (sources?2048:512)) return {};
        QSet<QString> fields;
        for (const auto &field : QUrlQuery(request.query).queryItems(QUrl::FullyDecoded)) {
            if (fields.contains(field.first)) return {};
            fields.insert(field.first);
            if(sources&&field.first=="q") {if(field.second.size()>128)return {};query.search=field.second.trimmed().toCaseFolded();continue;}
            if(sources&&field.first=="limit") {quint64 limit=0;if(!version(QJsonValue(field.second),&limit)||!limit||limit>128)return {};query.limit=int(limit);continue;}
            if(sources&&(field.first=="afterPointId"||field.first=="nodeId")) {
                if(!field.second.isEmpty()&&!project::isCalculationIdentifier(field.second))return {};
                if(field.first=="afterPointId")query.afterPointId=field.second;else query.nodeId=field.second;
                continue;
            }
            if(!project::isCalculationIdentifier(field.second))return {};
            if (field.first == "projectId") query.projectId = field.second;
            else if (!published && !operation && field.first == "revisionId") query.revisionId = field.second;
            else if (operation && field.first == "operationId") query.operationId = field.second;
            else return {};
        }
    }
    if (!project::isCalculationIdentifier(query.projectId)
        || (!published && !operation && !project::isCalculationIdentifier(query.revisionId))
        || ((operation || save) && !project::isCalculationIdentifier(query.operationId))) return {};
    return query;
}
bool sessionValid(const identity::CurrentSessionResult &result) {
    const auto now=QDateTime::currentDateTimeUtc();
    return result.succeeded() && result.evaluatedAtUtc.isValid()
        && result.evaluatedAtUtc.msecsTo(now)>=0 && result.evaluatedAtUtc.msecsTo(now)<=2000
        && result.evaluatedAtUtc.timeSpec() == Qt::UTC
        && result.success->authorization.authzVersion > 0
        && result.success->authorization.authzVersion == result.success->user.authzVersion
        && identity::SessionTokenService{}.evaluate(result.success->session, result.success->user,
            result.evaluatedAtUtc) == identity::SessionState::Active;
}
bool allows(const identity::CurrentSessionResult &session, const Query &query, bool save, bool published, bool operation) {
    if (!sessionValid(session)) return false;
    const QStringList required = save || operation
        ? QStringList{"rule.edit", "project.edit", "point.edit", "point.read"}
        : published ? QStringList{"point.read"}
                    : QStringList{"project.edit", "point.read"};
    identity::ResourceContext resource; resource.projectId = query.projectId;
    // Evaluate the complete set on each binding separately. A project-only
    // resource cannot match a station/area/calculation/point-scoped binding.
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
    return publicError(context, 403, "CALCULATION_ACCESS_DENIED", QStringLiteral("无权访问该工程计算配置或点位"));
}
transport::HttpResponse storageError(const transport::HttpRequest &context, const persistence::DbError &error) {
    using persistence::DbErrorCode;
    switch (error.code) {
    case DbErrorCode::NotFound: return publicError(context, 404, "CALCULATION_NOT_FOUND", QStringLiteral("计算配置或操作不存在"));
    case DbErrorCode::Conflict: return publicError(context, 409, "CALCULATION_VERSION_CONFLICT", QStringLiteral("配置、草稿或操作内容已变化，请重新核对"));
    case DbErrorCode::InvalidData: return publicError(context, 400, "CALCULATION_INVALID", QStringLiteral("配置或点位引用无效"));
    case DbErrorCode::PermissionDenied: return denied(context);
    case DbErrorCode::CommitResultUnknown: return publicError(context, 503, "CALCULATION_SAVE_RESULT_UNKNOWN", QStringLiteral("保存结果未知，请按原操作 ID 查询"));
    default: return unavailableResponse(context, error.code == DbErrorCode::CapacityExceeded);
    }
}
QJsonObject receipt(const project::CalculationSaveResult &result) {
    return {{"schemaVersion", 1}, {"projectId", result.projectId}, {"revisionId", result.revisionId},
        {"operationId", result.operationId}, {"configurationRowVersion", QString::number(result.configurationRowVersion)},
        {"revisionRowVersion", QString::number(result.revisionRowVersion)},
        {"contentSha256", QString::fromLatin1(result.contentSha256.toHex())}, {"replayed", result.replayed}};
}
class MySqlBackend final : public ICalculationHttpBackend {
public:
    std::unique_ptr<project::IProjectRepository> projects;
    std::unique_ptr<project::IProjectRevisionRepository> revisions;
    std::unique_ptr<project::ICalculationRepository> calculationRepository;
    DbResult<std::optional<project::Project>> project(QStringView id) override { return projects->findById(id); }
    DbResult<std::optional<project::ProjectRevision>> revision(QStringView id) override { return revisions->findById(id); }
    DbResult<std::optional<project::CalculationConfigurationRecord>> find(QStringView p, QStringView r) override { return calculationRepository->find(p,r); }
    DbResult<project::CalculationSaveResult> save(const project::CalculationConfigurationRecord &r, quint64 d, quint64 v,
        QStringView operation, QStringView actor, std::function<bool()> authorize) override {
        return calculationRepository->saveDraft(r,d,v,operation,actor,std::move(authorize));
    }
    DbResult<std::optional<project::CalculationOperationRecord>> operation(QStringView p, QStringView o) override { return calculationRepository->findOperation(p,o); }
    DbResult<project::DraftRuntimeModelSource> sources(QStringView revision) override {return revisions->loadDraftRuntimeModelSource(revision);}
};
} // namespace

CalculationHttpBackendFactory createMySqlCalculationHttpBackendFactory(AppConfig::IdentitySettings settings,
    std::shared_ptr<const ISecretProvider> secrets) {
    return [settings = std::move(settings), secrets = std::move(secrets)]() -> std::unique_ptr<ICalculationHttpBackend> {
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
        auto calculation=persistence::mysql::MySqlCalculationRepository::connect(config,password);
        if (!calculation) return {};
        auto result=std::make_unique<MySqlBackend>();
        result->projects=projects.takeValue(); result->revisions=revisions.takeValue();
        result->calculationRepository=calculation.takeValue(); return result;
    };
}
CalculationHttpApi::CalculationHttpApi(identity::BoundedAuthenticationWorker &auth, AuthenticationHttpPolicy policy,
    CalculationHttpBackendFactory backend):m_auth(auth),m_policy(std::move(policy)),m_backend(std::move(backend)) {
    m_pool.setMaxThreadCount(2); m_pool.setExpiryTimeout(-1);
}
CalculationHttpApi::~CalculationHttpApi(){stop();}
void CalculationHttpApi::resume(){QMutexLocker lock(&m_mutex);m_stopping=false;}
void CalculationHttpApi::stop(){ {QMutexLocker lock(&m_mutex);m_stopping=true;} m_pool.waitForDone(); }
qsizetype CalculationHttpApi::inFlight()const{QMutexLocker lock(&m_mutex);return m_inFlight;}
quint64 CalculationHttpApi::rejectedCount()const{QMutexLocker lock(&m_mutex);return m_rejected;}
QFuture<transport::HttpResponse> CalculationHttpApi::draft(const transport::HttpRequest&r){return handle(r,Mode::Draft);}
QFuture<transport::HttpResponse> CalculationHttpApi::published(const transport::HttpRequest&r){return handle(r,Mode::Published);}
QFuture<transport::HttpResponse> CalculationHttpApi::saveDraft(const transport::HttpRequest&r){return handle(r,Mode::Save);}
QFuture<transport::HttpResponse> CalculationHttpApi::operation(const transport::HttpRequest&r){return handle(r,Mode::Operation);}
QFuture<transport::HttpResponse> CalculationHttpApi::sources(const transport::HttpRequest&r){return handle(r,Mode::Sources);}
QFuture<transport::HttpResponse> CalculationHttpApi::preview(const transport::HttpRequest &request) {
    const auto context=responseContext(request);
    if(!originAllowed(request,m_policy))return ready(publicError(context,403,"AUTH_ORIGIN_REJECTED",QStringLiteral("请求来源不受信任")));
    auto raw=cookie(request,kSessionCookieName);
    if(raw.state!=CookieState::Found||!canonicalToken(raw.value)){wipe(raw.value);return ready(publicError(context,401,"AUTH_SESSION_INVALID",QStringLiteral("登录会话无效")));}
    auto supplied=request.headers.value("x-csrf-token").toLatin1(),expected=csrfToken(raw.value);const bool csrf=canonicalToken(supplied)&&constantTimeEqual(supplied,expected);wipe(supplied);wipe(expected);
    if(!csrf){wipe(raw.value);return ready(publicError(context,403,"AUTH_CSRF_REJECTED",QStringLiteral("请求安全校验失败")));}
    const auto body=QJsonDocument::fromJson(request.body).object();rules::CalculationConfiguration configuration;
    if(request.body.size()>MaximumBodyBytes||!contentTypeIsJson(request)||!request.query.isEmpty()||body.size()!=4||body["schemaVersion"]!=QJsonValue(1)
        ||!rules::Calculations::decode(QJsonDocument(body["configuration"].toObject()).toJson(QJsonDocument::Compact),&configuration)
        ||body["projectId"]!=QJsonValue(configuration.projectId)||body["revisionId"]!=QJsonValue(configuration.revisionId)){
        wipe(raw.value);return ready(publicError(context,400,"CALCULATION_INVALID",QStringLiteral("计算预览配置无效")));}
    auto submitted=m_auth.submit(identity::CurrentSessionRequest{QString::fromLatin1(raw.value),{},false});wipe(raw.value);
    if(!submitted.accepted())return ready(unavailableResponse(context,false));
    return submitted.result.then(this,[this,context,configuration](identity::CurrentSessionResult session){
        const auto deny=[&]{return publicError(context,403,"CALCULATION_ACCESS_DENIED",QStringLiteral("计算预览范围无权读取"));};
        if(!sessionValid(session))return publicError(context,401,"AUTH_SESSION_INVALID",QStringLiteral("登录会话无效"));
        {QMutexLocker lock(&m_mutex);if(m_stopping)return unavailableResponse(context,false);}
        QVector<identity::ScopeGraphStamp> stamps;if(!m_scopeAccess.capture(configuration.projectId,stamps))return deny();
        bool granted=false;identity::ResourceContext project;project.projectId=configuration.projectId;
        for(const auto &binding:session.success->authorization.bindings){
            if(!identity::AuthorizationEvaluator{}.allows(session.success->user.userId,{binding},u"workspace.engineering.enter",project,session.evaluatedAtUtc)
                ||!identity::AuthorizationEvaluator{}.allows(session.success->user.userId,{binding},u"rule.edit",project,session.evaluatedAtUtc))continue;
            const auto plan=rules::Calculations::prepare(configuration);if(!plan)continue;
            bool all=true;for(const auto &definition:configuration.definitions)for(const auto &point:plan->dependencyClosure(definition.pointId))
                all=all&&m_scopeAccess.allows(session.success->user.userId,{binding},u"point.read",configuration.projectId,point,session.evaluatedAtUtc);
            if(all){granted=true;break;}
        }
        if(!granted)return deny();const auto views=m_preview?m_preview(configuration):QVector<CalculatedPointView>{};
        if(views.size()!=configuration.definitions.size())return unavailableResponse(context,false);
        QJsonArray results;for(const auto &view:views)results.append(calculatedPointJson(view));
        auto response=transport::HttpResponse::json({{"schemaVersion",1},{"preview",true},{"projectId",configuration.projectId},
            {"draftRevisionId",configuration.revisionId},{"inputBasis","currentAuthenticatedSnapshots"},{"results",results}});
        disableCaching(&response);if(!m_scopeAccess.protect(response,session,stamps))return deny();return response;
    });
}

QFuture<transport::HttpResponse> CalculationHttpApi::latest(const transport::HttpRequest &request) {
    const auto context=responseContext(request);
    QString projectId,pointId;QSet<QString> seen;
    if(!request.body.isEmpty()||request.query.size()>256)return ready(publicError(context,400,"CALCULATION_INVALID",QStringLiteral("计算点查询无效")));
    for(const auto &field:QUrlQuery(request.query).queryItems(QUrl::FullyDecoded)){
        if(seen.contains(field.first)||!project::isCalculationIdentifier(field.second))return ready(publicError(context,400,"CALCULATION_INVALID",QStringLiteral("计算点查询无效")));
        seen.insert(field.first);if(field.first==u"projectId")projectId=field.second;
        else if(field.first==u"pointId")pointId=field.second;
        else return ready(publicError(context,400,"CALCULATION_INVALID",QStringLiteral("计算点查询无效")));
    }
    if(projectId.isEmpty()||pointId.isEmpty())return ready(publicError(context,400,"CALCULATION_INVALID",QStringLiteral("计算点查询无效")));
    auto raw=cookie(request,kSessionCookieName);
    if(raw.state!=CookieState::Found||!canonicalToken(raw.value)){wipe(raw.value);return ready(publicError(context,401,"AUTH_SESSION_INVALID",QStringLiteral("登录会话无效")));}
    auto submitted=m_auth.submit(identity::CurrentSessionRequest{QString::fromLatin1(raw.value),{},false});wipe(raw.value);
    if(!submitted.accepted())return ready(unavailableResponse(context,false));
    return submitted.result.then(this,[this,context,projectId,pointId](identity::CurrentSessionResult session){
        {QMutexLocker lock(&m_mutex);if(m_stopping)return unavailableResponse(context,false);}
        const auto deny=[&]{return publicError(context,403,"CALCULATION_ACCESS_DENIED",QStringLiteral("计算点或其依赖无权读取"));};
        if(!sessionValid(session))return publicError(context,401,"AUTH_SESSION_INVALID",QStringLiteral("登录会话无效"));
        QVector<identity::ScopeGraphStamp> stamps;
        if(!m_scopeAccess.capture(projectId,stamps))return deny();
        // Authorize the requested output before consulting its private graph.
        if(!m_scopeAccess.allows(session.success->user.userId,session.success->authorization.bindings,
            u"point.read",projectId,pointId,session.evaluatedAtUtc))return deny();
        const auto view=m_runtime?m_runtime(projectId,pointId):std::nullopt;
        if(!view)return publicError(context,503,"CALCULATION_NOT_READY",QStringLiteral("计算配置或输入尚未就绪"));
        bool allowed=false;
        for(const auto &binding:session.success->authorization.bindings){
            bool complete=true;
            for(const auto &dependency:view->result.dependencies)
                complete=complete&&m_scopeAccess.allows(session.success->user.userId,{binding},u"point.read",projectId,dependency,session.evaluatedAtUtc);
            identity::ResourceContext projectResource;projectResource.projectId=projectId;
            const auto entry=[&](QStringView permission){return identity::AuthorizationEvaluator{}.allows(
                session.success->user.userId,{binding},permission,projectResource,session.evaluatedAtUtc);};
            if(complete&&(entry(u"workspace.ops.enter")||entry(u"workspace.engineering.enter"))){allowed=true;break;}
        }
        if(!allowed)return deny();
        auto response=transport::HttpResponse::json(calculatedPointJson(*view));disableCaching(&response);
        if(!m_scopeAccess.protect(response,session,stamps))return deny();return response;
    });
}

QFuture<transport::HttpResponse> CalculationHttpApi::availability(const transport::HttpRequest &request) {
    const auto invalid = [&] {
        return ready(publicError(responseContext(request), 400, "CALCULATION_INVALID", QStringLiteral("计算点集查询无效")));
    };
    if (!request.body.isEmpty() || request.query.size() > 16384) return invalid();
    const auto fields = QUrlQuery(request.query).queryItems(QUrl::FullyDecoded);
    if (fields.size() != 3) return invalid();
    QHash<QString, QString> arguments;
    for (const auto &field : fields) {
        if (arguments.contains(field.first)) return invalid();
        arguments.insert(field.first, field.second);
    }
    const auto projectId = arguments.value("projectId");
    const auto revisionId = arguments.value("revisionId");
    if (!project::isCalculationIdentifier(projectId) || !project::isCalculationIdentifier(revisionId)) return invalid();
    QJsonParseError parseError;
    const auto document = QJsonDocument::fromJson(arguments.value("pointIds").toUtf8(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isArray()) return invalid();
    const auto array = document.array();
    if (array.isEmpty() || array.size() > 100) return invalid();
    QStringList points;
    for (const auto &entry : array) {
        if (!entry.isString()) return invalid();
        points.append(entry.toString());
    }
    return latestSet(request, projectId, points, revisionId);
}

QFuture<transport::HttpResponse> CalculationHttpApi::latestSet(const transport::HttpRequest &request,
                                                               const QString &projectId, const QStringList &points,
                                                               const QString &expectedRevision) {
    const auto context=responseContext(request);
    QSet<QString> unique;
    if(!project::isCalculationIdentifier(projectId)||points.isEmpty()||points.size()>100)
        return ready(publicError(context,400,"CALCULATION_INVALID",QStringLiteral("计算点集无效")));
    for(const auto &point:points) {
        if(!project::isCalculationIdentifier(point)||unique.contains(point))
            return ready(publicError(context,400,"CALCULATION_INVALID",QStringLiteral("计算点集无效")));
        unique.insert(point);
    }
    auto raw=cookie(request,kSessionCookieName);
    if(raw.state!=CookieState::Found||!canonicalToken(raw.value)){wipe(raw.value);return ready(publicError(context,401,"AUTH_SESSION_INVALID",QStringLiteral("登录会话无效")));}
    auto submitted=m_auth.submit(identity::CurrentSessionRequest{QString::fromLatin1(raw.value),{},false});wipe(raw.value);
    if(!submitted.accepted())return ready(unavailableResponse(context,false));
    return submitted.result.then(this,[this,context,projectId,points,expectedRevision](identity::CurrentSessionResult session){
        {QMutexLocker lock(&m_mutex);if(m_stopping)return unavailableResponse(context,false);}
        const auto deny=[&]{return publicError(context,403,"CALCULATION_ACCESS_DENIED",QStringLiteral("计算点或其依赖无权读取"));};
        if(!sessionValid(session))return publicError(context,401,"AUTH_SESSION_INVALID",QStringLiteral("登录会话无效"));
        QVector<identity::ScopeGraphStamp> stamps;if(!m_scopeAccess.capture(projectId,stamps))return deny();
        // Do not consult any private calculation graph until all outputs are authorized.
        for(const auto &point:points)
            if(!m_scopeAccess.allows(session.success->user.userId,session.success->authorization.bindings,
                                     u"point.read",projectId,point,session.evaluatedAtUtc))return deny();
        const auto revisionChanged = [&] {
            return publicError(context, 409, "REALTIME_ROUTE_CHANGED", QStringLiteral("计算运行版本已变化，请重新读取"));
        };
        const bool availabilityOnly = !expectedRevision.isEmpty();
        if (availabilityOnly && (stamps.size() != 1 || stamps.first().revisionId != expectedRevision))
            return revisionChanged();
        QJsonArray result;
        for(const auto &point:points) {
            const auto view=m_runtime?m_runtime(projectId,point):std::nullopt;
            bool allowed=false;
            for(const auto &binding:session.success->authorization.bindings) {
                if (availabilityOnly && !view && !m_scopeAccess.allows(session.success->user.userId, {binding},
                        u"point.read", projectId, point, session.evaluatedAtUtc)) continue;
                bool complete=true;
                if(view) for(const auto &dependency:view->result.dependencies)
                    complete=complete&&m_scopeAccess.allows(session.success->user.userId,{binding},u"point.read",projectId,dependency,session.evaluatedAtUtc);
                identity::ResourceContext projectResource;projectResource.projectId=projectId;
                const auto entry=[&](QStringView permission){return identity::AuthorizationEvaluator{}.allows(
                    session.success->user.userId,{binding},permission,projectResource,session.evaluatedAtUtc);};
                if(complete&&(entry(u"workspace.ops.enter")||entry(u"workspace.engineering.enter"))){allowed=true;break;}
            }
            if(!allowed)return deny();
            if(view && (view->projectId!=projectId || view->result.pointId!=point))
                return unavailableResponse(context,false);
            if (availabilityOnly) {
                if (view && view->revisionId != expectedRevision) return revisionChanged();
                bool current = false;
                if (view) {
                    const auto &quality = view->result.quality;
                    current = view->result.succeeded() && quality.validity == realtime::Validity::Good
                        && quality.freshness == realtime::Freshness::Fresh && !quality.test && !quality.substituted;
                }
                QJsonObject entry{{"pointId", point}, {"current", current}};
                if (current) entry.insert("kind", calculatedPointSummaryJson(*view)["value"].toObject()["kind"]);
                result.append(entry);
            } else {
                result.append(QJsonObject{{"pointId",point},{"point",view?QJsonValue(calculatedPointSummaryJson(*view)):QJsonValue(QJsonValue::Null)}});
            }
        }
        QJsonObject body{{"schemaVersion", 1}, {"projectId", projectId}, {"points", result}};
        if (availabilityOnly) body.insert("configRevision", expectedRevision);
        auto response=transport::HttpResponse::json(body);
        if(response.body.size()>512*1024)return publicError(context,503,"CALCULATION_RESPONSE_LIMIT",QStringLiteral("计算点集响应超出上限"));
        disableCaching(&response);if(!m_scopeAccess.protect(response,session,stamps))return deny();return response;
    });
}

QFuture<transport::HttpResponse> CalculationHttpApi::handle(const transport::HttpRequest &request, Mode mode) {
    const bool save=mode==Mode::Save, published=mode==Mode::Published, operation=mode==Mode::Operation, sources=mode==Mode::Sources;
    const auto context=responseContext(request);
    if (save && !originAllowed(request,m_policy)) return ready(publicError(context,403,"AUTH_ORIGIN_REJECTED",QStringLiteral("请求来源不受信任")));
    auto raw=cookie(request,kSessionCookieName);
    if(raw.state!=CookieState::Found || !canonicalToken(raw.value)){wipe(raw.value);auto r=publicError(context,401,"AUTH_SESSION_INVALID",QStringLiteral("登录会话无效"));addClearedCookies(&r);return ready(r);}
    if(save){auto supplied=request.headers.value("x-csrf-token").toLatin1();auto expected=csrfToken(raw.value);
        bool valid=canonicalToken(supplied)&&constantTimeEqual(supplied,expected);wipe(supplied);wipe(expected);
        if(!valid){wipe(raw.value);return ready(publicError(context,403,"AUTH_CSRF_REJECTED",QStringLiteral("请求安全校验失败")));}}
    auto parsed=parse(request,save,published,operation,sources);
    if(!parsed){wipe(raw.value);return ready(publicError(context,400,"CALCULATION_INVALID",QStringLiteral("计算配置请求无效")));}
    auto promise=std::make_shared<QPromise<transport::HttpResponse>>();promise->start();auto future=promise->future();
    {QMutexLocker lock(&m_mutex);if(m_stopping||m_inFlight>=MaximumInFlight){++m_rejected;wipe(raw.value);return ready(unavailableResponse(context,!m_stopping));}++m_inFlight;}
    QString token=QString::fromLatin1(raw.value);wipe(raw.value);
    m_pool.start(QRunnable::create([this,promise,context,query=*parsed,save,published,operation,sources,token=std::move(token),deadline=QDeadlineTimer(20000)]()mutable{
        struct End {CalculationHttpApi*self;QString&token;~End(){wipe(token);QMutexLocker lock(&self->m_mutex);--self->m_inFlight;}} guard{this,token};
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
                if(!found.value())return publicError(context,404,"CALCULATION_NOT_FOUND",QStringLiteral("该操作尚无已提交凭证"));
                const auto&r=*found.value();if(!project::validateCalculationOperationRecord(r)||r.projectId!=query.projectId||r.operationId!=query.operationId)return unavailableResponse(context,false);
                authorization=current();if(!sessionValid(authorization))return authError(authorization);
                if(!allows(authorization,query,false,false,true)||authorization.success->user.userId!=r.actorUserId)return denied(context);
                return transport::HttpResponse::json(receipt({r.projectId,r.revisionId,r.operationId,r.configurationRowVersion,r.revisionRowVersion,r.contentSha256,true}));}
            if(save){project::CalculationConfigurationRecord record;record.projectId=query.projectId;record.revisionId=query.revisionId;
                record.rowVersion=query.expectedConfiguration+1;record.configurationJson=project::encodeCalculationConfiguration(query.configuration);
                record.sha256=QCryptographicHash::hash(record.configurationJson,QCryptographicHash::Sha256);
                record.auditContext.requestId=context.requestId;record.auditContext.sourceId=QStringLiteral("web");
                record.auditContext.sessionId=authorization.success->session.sessionId;
                record.auditContext.authzVersion=authorization.success->user.authzVersion;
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
                    return publicError(context,503,"CALCULATION_SAVE_RESULT_UNKNOWN",
                        QStringLiteral("保存后授权状态已变化，请重新登录并按原操作 ID 查证"));
                return transport::HttpResponse::json(receipt(result.value()));}
            auto project=backend->project(query.projectId);if(!project)return storageError(context,project.error());
            if(!project.value()||project.value()->projectId!=query.projectId||project.value()->status==project::ProjectStatus::Disabled)return publicError(context,404,"CALCULATION_NOT_FOUND",QStringLiteral("工程不存在"));
            if(published){if(project.value()->status!=project::ProjectStatus::Active||project.value()->activeRevisionId.isEmpty())return publicError(context,404,"CALCULATION_NOT_PUBLISHED",QStringLiteral("工程尚未发布"));query.revisionId=project.value()->activeRevisionId;}
            auto revision=backend->revision(query.revisionId);if(!revision)return storageError(context,revision.error());
            if(!revision.value()||revision.value()->projectId!=query.projectId||revision.value()->revisionId!=query.revisionId)return publicError(context,404,"CALCULATION_NOT_FOUND",QStringLiteral("修订不存在"));
            if(revision.value()->status!=(published?project::ProjectRevisionStatus::Published:project::ProjectRevisionStatus::Draft)
                ||(!published&&revision.value()->basedOnRevisionId!=project.value()->activeRevisionId))return publicError(context,409,"CALCULATION_VERSION_CONFLICT",QStringLiteral("修订基线已变化"));
            if(sources){
                auto loaded=backend->sources(query.revisionId);if(!loaded)return storageError(context,loaded.error());
                auto snapshot=loaded.takeValue();
                if(snapshot.revision.projectId!=query.projectId||snapshot.revision.revisionId!=query.revisionId
                    ||snapshot.revision.rowVersion!=revision.value()->rowVersion||snapshot.revision.status!=project::ProjectRevisionStatus::Draft)
                    return publicError(context,409,"CALCULATION_VERSION_CONFLICT",QStringLiteral("源点修订已变化"));
                QHash<QString,project::Channel> channels;QSet<QString> nodes;
                for(const auto &channel:snapshot.channels){channels.insert(channel.channelId,channel);
                    if(channel.enabled&&channel.role!=project::ChannelRole::Forward&&channel.protocolId==u"iec104"&&channel.iec104Client
                        &&project::isCalculationIdentifier(channel.nodeId)&&channel.nodeId!=u"unassigned")nodes.insert(channel.nodeId);}
                auto nodeIds=nodes.values();std::sort(nodeIds.begin(),nodeIds.end());QJsonArray nodeRows;
                for(const auto &node:nodeIds)nodeRows.append(QJsonObject{{"nodeId",node}});
                std::sort(snapshot.points.begin(),snapshot.points.end(),[](const auto &a,const auto &b){return a.pointId<b.pointId;});
                QJsonArray rows;
                for(const auto &point:snapshot.points){
                    if(point.pointId<=query.afterPointId||(!query.search.isEmpty()&&!point.pointId.toCaseFolded().contains(query.search)&&!point.name.toCaseFolded().contains(query.search)))continue;
                    QJsonArray bindings;int enabled=0,usable=0;bool nodeMatches=query.nodeId.isEmpty();
                    for(const auto &input:point.iec104Inputs){const auto channel=channels.constFind(input.channelId);const auto node=channel==channels.cend()?QString{}:channel->nodeId;
                        nodeMatches=nodeMatches||node==query.nodeId;
                        if(input.enabled){++enabled;if(channel!=channels.cend()&&channel->enabled&&channel->role!=project::ChannelRole::Forward
                            &&channel->protocolId==u"iec104"&&channel->iec104Client&&nodes.contains(node))++usable;}
                        bindings.append(QJsonObject{{"bindingId",input.bindingId},{"channelId",input.channelId},{"nodeId",node},{"enabled",input.enabled},{"ioa",int(input.ioa)},{"typeId",int(input.typeId)}});}
                    if(!nodeMatches)continue;
                    QString status=point.iec104Inputs.isEmpty()?QStringLiteral("unbound"):enabled>1?QStringLiteral("ambiguous"):(enabled==1&&usable==1)?QStringLiteral("active"):QStringLiteral("disabled");
                    if(point.type!=project::LogicalPointType::SinglePoint&&point.type!=project::LogicalPointType::DoublePoint&&point.type!=project::LogicalPointType::Analog)status=QStringLiteral("unsupported");
                    rows.append(QJsonObject{{"pointId",point.pointId},{"name",point.name},{"type",project::logicalPointTypeName(point.type)},
                        {"unit",point.unit},{"sourceStatus",status},{"sources",bindings}});
                    if(rows.size()>query.limit)break;
                }
                QString after;if(rows.size()>query.limit){rows.removeLast();after=rows.last().toObject().value("pointId").toString();}
                auto latestProject=backend->project(query.projectId);auto latestRevision=backend->revision(query.revisionId);
                if(!latestProject)return storageError(context,latestProject.error());if(!latestRevision)return storageError(context,latestRevision.error());
                if(!latestProject.value()||!latestRevision.value()||latestProject.value()->rowVersion!=project.value()->rowVersion
                    ||latestProject.value()->activeRevisionId!=project.value()->activeRevisionId||latestRevision.value()->rowVersion!=snapshot.revision.rowVersion
                    ||latestRevision.value()->status!=project::ProjectRevisionStatus::Draft)
                    return publicError(context,409,"CALCULATION_VERSION_CONFLICT",QStringLiteral("源点修订已变化"));
                authorization=current();if(!sessionValid(authorization))return authError(authorization);
                if(!allows(authorization,query,false,false,false)||deadline.hasExpired())return denied(context);
                return transport::HttpResponse::json({{"schemaVersion",1},{"projectId",query.projectId},{"revisionId",query.revisionId},
                    {"revisionRowVersion",QString::number(snapshot.revision.rowVersion)},{"nodes",nodeRows},{"points",rows},{"nextAfterPointId",after}});
            }
            auto found=backend->find(query.projectId,query.revisionId);if(!found)return storageError(context,found.error());
            project::CalculationConfiguration configuration;configuration.projectId=query.projectId;configuration.revisionId=query.revisionId;quint64 row=0;
            if(found.value()){const auto&r=*found.value();if(r.projectId!=query.projectId||r.revisionId!=query.revisionId
                ||!project::validateCalculationConfigurationRecord(r)||!project::decodeCalculationConfiguration(r.configurationJson,&configuration))return unavailableResponse(context,false);row=r.rowVersion;}
            auto latestProject=backend->project(query.projectId);auto latestRevision=backend->revision(query.revisionId);
            if(!latestProject)return storageError(context,latestProject.error());if(!latestRevision)return storageError(context,latestRevision.error());
            if(!latestProject.value()||!latestRevision.value()||latestProject.value()->activeRevisionId!=project.value()->activeRevisionId
                ||latestProject.value()->rowVersion!=project.value()->rowVersion||latestRevision.value()->rowVersion!=revision.value()->rowVersion
                ||latestRevision.value()->status!=revision.value()->status)return publicError(context,409,"CALCULATION_VERSION_CONFLICT",QStringLiteral("工程版本已变化"));
            authorization=current();if(!sessionValid(authorization))return authError(authorization);
            if(!allows(authorization,query,false,published,false)||deadline.hasExpired())return denied(context);
            QJsonObject responseBody{{"schemaVersion",1},{"projectId",query.projectId},{"revisionId",query.revisionId},
                {"revisionRowVersion",QString::number(revision.value()->rowVersion)},{"configurationRowVersion",QString::number(row)},
                {"contentSha256",QString::fromLatin1(QCryptographicHash::hash(project::encodeCalculationConfiguration(configuration),QCryptographicHash::Sha256).toHex())},
                {"configuration",project::calculationConfigurationToJson(configuration)}};
            if(!published){
                // Pure definition proof. No runtime lookup, fabricated source
                // identity, input value, execution or output lease is involved.
                const auto results=rules::Calculations::evaluate(configuration,{},0,{});QJsonArray metadata;
                if(results.size()!=configuration.definitions.size())return unavailableResponse(context,false);
                for(const auto &definition:configuration.definitions){const auto result=results.value(definition.pointId);QJsonArray dependencies;
                    for(const auto &dependency:result.dependencies)if(dependency!=definition.pointId)dependencies.append(dependency);
                    metadata.append(QJsonObject{{"sourceKind","calculated"},{"projectId",query.projectId},{"configRevision",query.revisionId},
                        {"pointId",definition.pointId},{"definitionSha256",result.definitionSha256},{"dependencies",dependencies}});
                }
                responseBody["metadataBasis"]="savedDraftDefinition";responseBody["definitionMetadata"]=metadata;
            }
            return transport::HttpResponse::json(responseBody);
        };
        auto response=execute();disableCaching(&response);promise->addResult(std::move(response));promise->finish();
    }));
    return future;
}
} // namespace powercommscada::app
