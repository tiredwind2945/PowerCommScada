#include "powercommscada/app/EquipmentScopeHttpApi.h"
#include "powercommscada/app/SecretProvider.h"
#include "powercommscada/app/SessionHttpSecurity.h"
#include "powercommscada/persistence/mysql/MySqlEquipmentScopeRepository.h"
#include "powercommscada/persistence/mysql/MySqlStatisticsRepository.h"
#include "powercommscada/persistence/mysql/MySqlEquipmentRepository.h"
#include "powercommscada/persistence/mysql/MySqlProjectRepository.h"
#include "powercommscada/persistence/mysql/MySqlProjectRevisionRepository.h"
#include "powercommscada/persistence/mysql/MySqlLogicalPointRepository.h"
#include "powercommscada/persistence/mysql/MySqlCalculationRepository.h"
#include "powercommscada/persistence/mysql/MySqlPublicationTaskRepository.h"
#include <QDeadlineTimer>
#include <QJsonDocument>
#include <QJsonArray>
#include <QPromise>
#include <QMutexLocker>
#include <QUrlQuery>
#include <QThread>
#include <QCryptographicHash>
#include <QMessageAuthenticationCode>
#include <QRandomGenerator>
#include "powercommscada/persistence/mysql/MySqlEngineeringSetupRepository.h"
#include <algorithm>
#include <limits>
#include <optional>

namespace powercommscada::app {
using namespace session_http;
namespace {
bool number(const QJsonValue &value,quint64 *n){if(!value.isString())return false;bool ok=false;*n=value.toString().toULongLong(&ok);return ok&&QString::number(*n)==value.toString()&&*n<std::numeric_limits<quint64>::max();}
bool keys(const QJsonObject &value,const QStringList &allowed){for(auto it=value.begin();it!=value.end();++it)if(!allowed.contains(it.key()))return false;return true;}
transport::HttpResponse failure(const transport::HttpRequest&r,const persistence::DbError&e){
    using persistence::DbErrorCode;int status=503;QString code="EQUIPMENT_SCOPE_UNAVAILABLE";
    if(e.code==DbErrorCode::InvalidData){status=400;code="EQUIPMENT_SCOPE_INVALID";}else if(e.code==DbErrorCode::PermissionDenied){status=403;code="EQUIPMENT_SCOPE_ACCESS_DENIED";}
    else if(e.code==DbErrorCode::NotFound){status=404;code="EQUIPMENT_SCOPE_NOT_FOUND";}else if(e.code==DbErrorCode::Conflict){status=409;code="EQUIPMENT_SCOPE_CONFLICT";}
    else if(e.code==DbErrorCode::CommitResultUnknown)code="EQUIPMENT_SCOPE_RESULT_UNKNOWN";
    return publicError(r,status,code,status==409?QStringLiteral("版本或计划已变化，请重新核对"):status==503?QStringLiteral("范围操作不可用或结果未知，请按原操作ID查证"):QStringLiteral("设备范围请求无效或无权访问"));
}
bool valid(const identity::CurrentSessionResult&s){return s.succeeded()&&s.success->authorization.authzVersion&&s.success->authorization.authzVersion==s.success->user.authzVersion&&identity::SessionTokenService{}.evaluate(s.success->session,s.success->user,QDateTime::currentDateTimeUtc())==identity::SessionState::Active;}
bool canReadPumpDay(const identity::CurrentSessionResult &session,const identity::ResourceContext &equipment,
                    const identity::ResourceContext *feedback) {
    if(!valid(session))return false;
    const auto now=QDateTime::currentDateTimeUtc();
    const identity::AuthorizationEvaluator evaluator;
    const auto &user=session.success->user.userId;
    for(const auto &binding:session.success->authorization.bindings){
        const QVector<identity::RoleBinding> one{binding};
        if(!evaluator.allowsRead(user,one,u"workspace.ops.enter",equipment,now)
            ||!evaluator.allowsRead(user,one,u"equipment.read",equipment,now))continue;
        if(feedback){
            if(evaluator.allowsRead(user,one,u"workspace.ops.enter",*feedback,now)
                &&evaluator.allowsRead(user,one,u"point.read",*feedback,now)
                &&evaluator.allowsRead(user,one,u"history.read",*feedback,now))return true;
        }else if(binding.permissions.contains("point.read")&&binding.permissions.contains("history.read"))return true;
    }
    return false;
}
bool projectAllows(const identity::CurrentSessionResult&s,QStringView p,const QStringList&permissions){
    if(!valid(s))return false;identity::ResourceContext resource;resource.projectId=p.toString();
    const identity::AuthorizationEvaluator evaluator;const auto now=QDateTime::currentDateTimeUtc();
    for(const auto &binding:s.success->authorization.bindings){bool granted=evaluator.allows(s.success->user.userId,{binding},u"workspace.engineering.enter",resource,now);for(const auto &permission:permissions)granted=granted&&evaluator.allows(s.success->user.userId,{binding},permission,resource,now);if(granted)return true;}return false;
}
equipment::ScopeAuthorization authorization(const identity::CurrentSessionResult&s,QStringView p){
    equipment::ScopeAuthorization out;if(!valid(s))return out;out.actorUserId=s.success->user.userId;out.sessionId=s.success->session.sessionId;out.authzVersion=s.success->user.authzVersion;
    out.structureAllowed=projectAllows(s,p,{"project.edit","project.structure.edit","point.edit","equipment.edit"});
    identity::ResourceContext resource;resource.projectId=p.toString();
    for(const auto &binding:s.success->authorization.bindings)if(identity::AuthorizationEvaluator{}.allows(out.actorUserId,{binding},u"iam.role.manage",resource,QDateTime::currentDateTimeUtc())&&identity::AuthorizationEvaluator{}.allows(out.actorUserId,{binding},u"workspace.engineering.enter",resource,QDateTime::currentDateTimeUtc())){
        out.expansionAllowed=true;out.delegablePermissions=binding.delegablePermissions.values();break;
    }return out;
}
QString encodeCursor(const QJsonObject &value,const QByteArray &key){
    const auto payload=QJsonDocument(value).toJson(QJsonDocument::Compact);
    return QString::fromLatin1(payload.toBase64(QByteArray::Base64UrlEncoding|QByteArray::OmitTrailingEquals))+"."+QString::fromLatin1(QMessageAuthenticationCode::hash(payload,key,QCryptographicHash::Sha256).toHex());
}
std::optional<QJsonObject> decodeCursor(QStringView value,const QByteArray &key){
    if(value.size()>2048)return {};const auto pieces=value.toString().split('.');if(pieces.size()!=2)return {};
    const auto bytes=QByteArray::fromBase64(pieces[0].toLatin1(),QByteArray::Base64UrlEncoding|QByteArray::AbortOnBase64DecodingErrors);
    if(!constantTimeEqual(pieces[1].toLatin1(),QMessageAuthenticationCode::hash(bytes,key,QCryptographicHash::Sha256).toHex()))return {};
    const auto doc=QJsonDocument::fromJson(bytes);if(!doc.isObject())return {};return doc.object();
}

struct DirectoryProjection {
    QString version;
    QDateTime validUntil;
};

DirectoryProjection directoryProjection(const identity::CurrentSessionResult &session,
    const identity::ScopeGraphStamp &stamp, quint64 directoryRowVersion, const QByteArray &key)
{
    const auto &user=session.success->user;
    const auto &record=session.success->session;
    const auto now=session.evaluatedAtUtc;
    DirectoryProjection result;
    auto rememberBoundary=[&](const QDateTime &boundary){
        if(boundary.isValid() && boundary>now && (!result.validUntil.isValid() || boundary<result.validUntil))
            result.validUntil=boundary;
    };
    for(const auto &expiry:{record.idleExpiresAtUtc,record.absoluteExpiresAtUtc})
        if(expiry!=identity::SessionTokenService::noTimeoutMarker())rememberBoundary(expiry);

    bool equipmentGranted=false;
    QStringList effective;
    const identity::AuthorizationEvaluator evaluator;
    for(const auto &binding:session.success->authorization.bindings){
        if(binding.projectId!=stamp.projectId || binding.subjectId!=user.userId || !binding.enabled ||
           !binding.permissions.contains("workspace.ops.enter"))continue;
        const bool devices=binding.permissions.contains("equipment.read"), points=binding.permissions.contains("point.read");
        if(!devices && !points)continue;
        rememberBoundary(binding.validFrom);
        rememberBoundary(binding.validUntil);
        if(!evaluator.allowsInAnyScope(user.userId,{binding},u"workspace.ops.enter",now))continue;
        using identity::ScopeType;
        if(devices && (binding.scopeType==ScopeType::Project || binding.scopeType==ScopeType::Equipment ||
           ((binding.scopeType==ScopeType::Area || binding.scopeType==ScopeType::Station) &&
             binding.scopeMatchPolicy==identity::ScopeMatchPolicy::DescendantReadV1)))equipmentGranted=true;
        QJsonArray values{binding.roleId,int(binding.scopeType),binding.scopeId,int(binding.scopeMatchPolicy),devices,points};
        effective.append(QString::fromUtf8(QJsonDocument(values).toJson(QJsonDocument::Compact)));
    }
    if(!equipmentGranted)return result;
    effective.sort();
    QJsonArray fields{"equipment-directory-v1",stamp.projectId,stamp.revisionId,QString::number(stamp.graphVersion),
        QString::number(stamp.iamVersion),QString::number(directoryRowVersion),user.userId,record.sessionId,
        QString::number(user.authzVersion),QJsonArray::fromStringList(effective)};
    const auto bytes=QJsonDocument(fields).toJson(QJsonDocument::Compact);
    result.version=QString::fromLatin1(QMessageAuthenticationCode::hash(bytes,key,QCryptographicHash::Sha256).toHex());
    return result;
}

void fenceProjectionBoundary(transport::HttpResponse &response,const QDateTime &boundary)
{
    if(!boundary.isValid())return;
    auto guard=std::move(response.outboundGuard);
    response.outboundGuard=[guard=std::move(guard),boundary](const auto &enqueue){
        bool sent=false;
        return guard([&]{
            if(QDateTime::currentDateTimeUtc()<boundary){enqueue();sent=true;}
        }) && sent;
    };
}
}
EquipmentScopeHttpApi::EquipmentScopeHttpApi(identity::BoundedAuthenticationWorker&a,AuthenticationHttpPolicy policy,AppConfig::IdentitySettings settings,std::shared_ptr<const ISecretProvider>secrets,std::shared_ptr<ScopeRuntime>runtime,std::function<bool(const project::PublicationTask &)> recoverInstallation)
    :m_auth(a),m_policy(std::move(policy)),m_settings(std::move(settings)),m_secrets(std::move(secrets)),m_runtime(std::move(runtime)),m_recoverInstallation(std::move(recoverInstallation)){m_pool.setMaxThreadCount(2);m_cursorKey.resize(32);for(int i=0;i<32;i+=4){const quint32 random=QRandomGenerator::system()->generate();for(int j=0;j<4;++j)m_cursorKey[i+j]=char((random>>(8*j))&255U);}}
EquipmentScopeHttpApi::~EquipmentScopeHttpApi(){stop();}
void EquipmentScopeHttpApi::resume(){QMutexLocker lock(&m_mutex);m_stopping=false;}
void EquipmentScopeHttpApi::stop(){{QMutexLocker lock(&m_mutex);m_stopping=true;}m_pool.waitForDone();}
QFuture<transport::HttpResponse> EquipmentScopeHttpApi::handle(const transport::HttpRequest&request){
    const auto context=responseContext(request);const bool write=request.method!="GET";
    if(write&&!originAllowed(request,m_policy))return ready(publicError(context,403,"AUTH_ORIGIN_REJECTED",QStringLiteral("请求来源不受信任")));
    auto raw=cookie(request,kSessionCookieName);if(raw.state!=CookieState::Found||!canonicalToken(raw.value)){wipe(raw.value);return ready(publicError(context,401,"AUTH_SESSION_INVALID",QStringLiteral("登录会话无效")));}
    if(write){auto supplied=request.headers.value("x-csrf-token").toLatin1();auto expected=csrfToken(raw.value);const bool ok=canonicalToken(supplied)&&constantTimeEqual(supplied,expected);wipe(supplied);wipe(expected);if(!ok){wipe(raw.value);return ready(publicError(context,403,"AUTH_CSRF_REJECTED",QStringLiteral("请求安全校验失败")));}}
    QJsonObject input;QString project;bool parsed=true;
    if(write){QJsonParseError error;auto doc=QJsonDocument::fromJson(request.body,&error);parsed=request.query.isEmpty()&&contentTypeIsJson(request)&&!request.body.isEmpty()&&request.body.size()<=2*1024*1024&&error.error==QJsonParseError::NoError&&doc.isObject();input=doc.object();parsed=parsed&&input.value("schemaVersion")==2;project=input.value("projectId").toString();}
    else{parsed=request.body.isEmpty()&&request.query.size()<=4096;for(const auto &pair:QUrlQuery(request.query).queryItems(QUrl::FullyDecoded)){if(input.contains(pair.first))parsed=false;input.insert(pair.first,pair.second);}project=input.value("projectId").toString();}
    if(!parsed||!equipment::isEquipmentIdentifier(project)){wipe(raw.value);return ready(publicError(context,400,"EQUIPMENT_SCOPE_INVALID",QStringLiteral("设备范围请求字段无效")));}
    auto promise=std::make_shared<QPromise<transport::HttpResponse>>();promise->start();auto future=promise->future();
    {QMutexLocker lock(&m_mutex);if(m_stopping||m_inFlight>=16){wipe(raw.value);return ready(unavailableResponse(context,true));}++m_inFlight;}
    QString token=QString::fromLatin1(raw.value);wipe(raw.value);
    m_pool.start([this,context,input,project,path=request.path,method=request.method,token=std::move(token),promise]()mutable{
        struct End{EquipmentScopeHttpApi*self;QString&token;~End(){wipe(token);QMutexLocker lock(&self->m_mutex);--self->m_inFlight;}}end{this,token};
        QDeadlineTimer deadline(20000);
        auto current=[&]{auto sub=m_auth.submit(identity::CurrentSessionRequest{token,{},false});if(!sub.accepted())return identity::CurrentSessionResult{};while(!sub.result.isFinished()&&!deadline.hasExpired())QThread::msleep(2);return sub.result.isFinished()?sub.result.result():identity::CurrentSessionResult{};};
        auto execute=[&]()->transport::HttpResponse{
            auto session=current();if(!valid(session))return publicError(context,401,"AUTH_SESSION_INVALID",QStringLiteral("登录会话无效"));
            auto denied=[&]{return publicError(context,403,"EQUIPMENT_SCOPE_ACCESS_DENIED",QStringLiteral("无权访问设备或主归属"));};
            auto invalid=[&]{return publicError(context,400,"EQUIPMENT_SCOPE_INVALID",QStringLiteral("设备范围请求字段无效"));};
            auto unavailable=[&]{return unavailableResponse(context,false);};
            auto reauthorize=[&]{return authorization(current(),project);};
            if(path.endsWith("/scope-installation")&&method=="GET"){
                if(!keys(input,{"projectId"}))return invalid();bool allowed=projectAllows(session,project,{"project.edit"});
                for(const auto &binding:session.success->authorization.bindings)if(binding.projectId==project&&identity::AuthorizationEvaluator{}.allowsInAnyScope(session.success->user.userId,{binding},u"equipment.read",QDateTime::currentDateTimeUtc())&&identity::AuthorizationEvaluator{}.allowsInAnyScope(session.success->user.userId,{binding},u"workspace.ops.enter",QDateTime::currentDateTimeUtc()))allowed=true;
                return allowed?transport::HttpResponse::json(m_runtime->installation(project)):denied();
            }
            const bool pumpDay=path==u"/api/v1/equipment-statistics";
            const bool runtime=pumpDay||path.endsWith("/catalog")||path.endsWith("/detail");
            QDate day;
            identity::ResourceContext projectScope;projectScope.projectId=project;
            if(pumpDay){
                const auto date=input.value("date").toString();
                day=QDate::fromString(date,Qt::ISODate);
                if(!keys(input,{"projectId","equipmentId","date"})||!equipment::isEquipmentIdentifier(input["equipmentId"].toString())
                    ||!day.isValid()||day.toString(Qt::ISODate)!=date||day<QDate(1970,1,1)||day>QDate(2262,4,10))return invalid();
                const auto device=m_runtime->resolve(project,identity::ScopeType::Equipment,input["equipmentId"].toString());
                if(!canReadPumpDay(session,device.value_or(projectScope),nullptr))return denied();
            }
            const bool checkProjection=path.endsWith("/catalog") && input.contains("ifProjectionVersion");
            const bool equipmentProjection=path.endsWith("/catalog") && input.value("kind").toString("equipment")=="equipment" &&
                !input.contains("parentId") && !input.contains("q");
            if(checkProjection && (!keys(input,{"projectId","kind","ifProjectionVersion"}) ||
                input.value("kind").toString()!="equipment"))return invalid();
            quint64 directoryRowVersion=0;
            const auto stamp=runtime?m_runtime->currentEquipmentStamp(project,directoryRowVersion):std::nullopt;
            if(runtime && !stamp)return publicError(context,503,"EQUIPMENT_SCOPE_CLOSED",QStringLiteral("中心范围尚未就绪，请查看安装状态"));
            DirectoryProjection projectionProof;
            if(equipmentProjection){
                projectionProof=directoryProjection(session,*stamp,directoryRowVersion,m_cursorKey);
                if(projectionProof.version.isEmpty())return denied();
            }
            if(checkProjection){
                const auto expected=input.value("ifProjectionVersion").toString();
                if(expected.size()!=64 || !std::all_of(expected.cbegin(),expected.cend(),[](QChar c){
                    return (c>=u'0' && c<=u'9') || (c>=u'a' && c<=u'f');
                }))return invalid();
                auto response=transport::HttpResponse::json({{"schemaVersion",2},{"projectId",project},
                    {"unchanged",expected==projectionProof.version},
                    {"projectionValidUntil",projectionProof.validUntil.toUTC().toString(Qt::ISODateWithMs)}});
                if(!m_runtime->readAccess().protect(response,session,{*stamp}))return unavailable();
                fenceProjectionBoundary(response,projectionProof.validUntil);
                return response;
            }
            if(!runtime&&!projectAllows(session,project,{"project.edit","equipment.read","point.edit"})&&!path.endsWith("/scope-change-confirmations")&&!path.endsWith("/operations")&&!path.endsWith("/scope-installation")&&!(path.endsWith("/scope-change-plans")&&method=="GET"))return denied();
            QString password;if(!m_settings.mysql.allowEmptyPassword){auto secret=m_secrets->resolve(m_settings.mysql.passwordSecretRef);if(!secret.succeeded()||!secret.value)return unavailable();const auto b=secret.value->bytes();password=QString::fromUtf8(b.data(),b.size());}
            persistence::mysql::MySqlProbeConfig config;config.host=m_settings.mysql.host;config.port=m_settings.mysql.port;config.databaseName=m_settings.mysql.databaseName;config.username=m_settings.mysql.username;config.connectOptions=m_settings.mysql.connectOptions;
            if(pumpDay){
                auto repository=persistence::mysql::MySqlStatisticsRepository::connect(config,password);wipe(password);
                if(!repository)return unavailable();
                const auto published=repository.value()->publishedPumpPlan(project,stamp->revisionId);
                if(!published)return failure(context,published.error());
                const auto id=input.value("equipmentId").toString();
                if(!published.value()||!published.value()->plan.devices.contains(id)){
                    const auto latest=current();
                    if(!canReadPumpDay(latest,projectScope,&projectScope))return denied();
                    auto response=publicError(context,404,"PUMP_STATISTICS_NOT_CONFIGURED",QStringLiteral("当前修订未启用该泵的运行统计"));
                    if(!m_runtime->readAccess().protect(response,latest,{*stamp}))return unavailable();
                    return response;
                }
                const auto &config=*published.value();
                const auto &feedbackId=config.plan.devices.constFind(id)->runningPointId;
                const auto visible=[&](const identity::CurrentSessionResult &who){
                    const auto device=m_runtime->resolve(project,identity::ScopeType::Equipment,id);
                    const auto feedback=m_runtime->resolve(project,identity::ScopeType::Point,feedbackId);
                    return device&&feedback&&canReadPumpDay(who,*device,&*feedback);
                };
                if(!visible(session))return denied();
                const auto run=statistics::pumpRunId(config.plan,config.enabledFromNanos);
                const auto asOf=QDateTime::currentMSecsSinceEpoch()*1000000;
                const auto result=repository.value()->pumpDay(config.plan,run,id,config.enabledFromNanos,day,asOf);
                if(!result)return failure(context,result.error());
                const auto latest=current();
                if(!visible(latest))return denied();
                const auto &value=result.value();
                auto response=transport::HttpResponse::json({{"schemaVersion",1},{"projectId",project},{"equipmentId",id},
                    {"revisionId",stamp->revisionId},{"date",day.toString(Qt::ISODate)},{"timeZone","Asia/Shanghai"},
                    {"runId",run},{"feedbackPointId",feedbackId},
                    {"resultVersion",QString::number(value.resultVersion)},{"enabledFromNanos",QString::number(config.enabledFromNanos)},
                    {"fromNanos",QString::number(value.fromNanos)},{"throughNanos",QString::number(value.throughNanos)},
                    {"evidenceThroughNanos",value.evidenceThroughNanos?QJsonValue(QString::number(*value.evidenceThroughNanos)):QJsonValue(QJsonValue::Null)},
                    {"running",value.running.toJson()}});
                if(!m_runtime->readAccess().protect(response,latest,{*stamp}))return unavailable();
                return response;
            }
            auto scope = runtime ? std::nullopt : std::optional{persistence::mysql::MySqlEquipmentScopeRepository::connect(config,password)};
            auto directories=persistence::mysql::MySqlEquipmentRepository::connect(config,password);
            auto projects = runtime ? std::nullopt : std::optional{persistence::mysql::MySqlProjectRepository::connect(config,password)};
            auto revisions=persistence::mysql::MySqlProjectRevisionRepository::connect(config,password);
            auto points = runtime ? std::nullopt : std::optional{persistence::mysql::MySqlLogicalPointRepository::connect(config,password)};
            auto engineering=persistence::mysql::MySqlEngineeringSetupRepository::connect(config,password);
            auto calculations=persistence::mysql::MySqlCalculationRepository::connect(config,password);wipe(password);
            if(!directories||!revisions||deadline.hasExpired()||(!runtime&&(!*scope||!*projects||!*points)))return unavailable();
            if(path.endsWith("/scope-installation")){
                if(!keys(input,{"schemaVersion","projectId","publicationId"})||!equipment::isEquipmentIdentifier(input.value("publicationId").toString()))return invalid();
                if(!projectAllows(session,project,{"project.publish"})||!m_recoverInstallation)return denied();
                QString recoveryPassword;
                if(!m_settings.mysql.allowEmptyPassword){auto secret=m_secrets->resolve(m_settings.mysql.passwordSecretRef);if(!secret.succeeded()||!secret.value)return unavailable();const auto b=secret.value->bytes();recoveryPassword=QString::fromUtf8(b.data(),b.size());}
                auto publications=persistence::mysql::MySqlPublicationTaskRepository::connect(config,recoveryPassword);wipe(recoveryPassword);if(!publications)return unavailable();
                auto task=publications.value()->find(input.value("publicationId").toString());if(!task)return failure(context,task.error());
                auto head=scope->value()->loadCurrent(project);if(!head)return failure(context,head.error());
                auto active=projects->value()->findById(project);if(!active)return failure(context,active.error());
                if(!task.value()||task.value()->projectId!=project||task.value()->status!=project::PublicationTaskStatus::Completed
                    ||!head.value()||head.value()->revisionId!=task.value()->revisionId||!head.value()->pendingPublicationId.isEmpty()
                    ||!active.value()||active.value()->activeRevisionId!=task.value()->revisionId)
                    return publicError(context,409,"EQUIPMENT_SCOPE_RECOVERY_NOT_COMMITTED",QStringLiteral("原发布尚未持久完成，请核查原任务"));
                auto latest=current();if(!projectAllows(latest,project,{"project.publish"}))return denied();
                auto result=std::make_shared<QPromise<bool>>();result->start();auto done=result->future();
                auto guard=m_runtime->readAccess().guardFactory(latest,{});
                QMetaObject::invokeMethod(m_runtime.get(),[this,result,guard,task=*task.value()]{
                    bool accepted=false;const bool allowed=guard([&]{m_runtime->closeProject(task.projectId);accepted=m_recoverInstallation(task);});
                    result->addResult(allowed&&accepted);result->finish();
                },Qt::QueuedConnection);
                while(!done.isFinished()&&!deadline.hasExpired())QThread::msleep(2);
                if(!done.isFinished()||!done.result())return unavailable();
                auto status=m_runtime->installation(project);status.insert("publicationId",task.value()->publicationId);status.insert("accepted",true);return transport::HttpResponse::json(status,202);
            }
            if(path.endsWith("/operations")){
                if(!keys(input,{"projectId","operationId"})||!equipment::isEquipmentIdentifier(input.value("operationId").toString()))return invalid();
                auto result=scope->value()->operation(project,input.value("operationId").toString());if(!result)return failure(context,result.error());
                if(!result.value())return publicError(context,404,"EQUIPMENT_SCOPE_NOT_FOUND",QStringLiteral("尚无已提交操作凭证"));
                if(result.value()->actorUserId!=session.success->user.userId||(!projectAllows(current(),project,{"project.edit"})&&!projectAllows(current(),project,{"iam.role.manage"})))return denied();
                return transport::HttpResponse::json(equipment::scopeOperationToJson(*result.value()));
            }
            if(path.endsWith("/scope-change-plans")){
                if(method=="GET"){
                    if(!keys(input,{"projectId","planId"})||!equipment::isEquipmentIdentifier(input.value("planId").toString()))return invalid();
                    const bool engineer=projectAllows(session,project,{"project.edit","equipment.read","point.edit"});
                    if(!engineer&&!projectAllows(session,project,{"iam.role.manage"}))return denied();
                    auto plan=scope->value()->plan(project,input.value("planId").toString());if(!plan)return failure(context,plan.error());if(!plan.value())return publicError(context,404,"EQUIPMENT_SCOPE_NOT_FOUND",QStringLiteral("范围计划不存在"));
                    auto json=equipment::scopePlanToJson(*plan.value());if(!engineer)json.remove("graph");json.remove("confirmedSessionId");
                    if(!projectAllows(current(),project,engineer?QStringList{"project.edit","equipment.read","point.edit"}:QStringList{"iam.role.manage"}))return denied();return transport::HttpResponse::json(json);
                }

                quint64 expected=0;if(!keys(input,{"schemaVersion","projectId","revisionId","expectedRevisionRowVersion","operationId"})||!number(input.value("expectedRevisionRowVersion"),&expected)||!expected||!equipment::isEquipmentIdentifier(input.value("operationId").toString())||!equipment::isEquipmentIdentifier(input.value("revisionId").toString()))return invalid();
                equipment::ScopeVersionStamp versions;versions.revisionRowVersion=expected;
                auto result=scope->value()->preparePlan(project,input.value("revisionId").toString(),input.value("operationId").toString(),versions,reauthorize);
                if(!result)return failure(context,result.error());auto json=equipment::scopePlanToJson(result.value());json.insert("schemaVersion",2);return transport::HttpResponse::json(json);
            }
            if(path.endsWith("/scope-change-confirmations")){
                quint64 expected=0;const auto sha=input.value("contentSha256").toString().toLatin1();
                if(!keys(input,{"schemaVersion","projectId","planId","expectedPlanRowVersion","contentSha256","operationId"})||!number(input.value("expectedPlanRowVersion"),&expected)||!expected||sha.size()!=64||QByteArray::fromHex(sha).toHex()!=sha||!equipment::isEquipmentIdentifier(input.value("operationId").toString())||!equipment::isEquipmentIdentifier(input.value("planId").toString()))return invalid();
                auto result=scope->value()->confirmPlan(project,input.value("planId").toString(),expected,QByteArray::fromHex(sha),input.value("operationId").toString(),reauthorize);
                if(!result)return failure(context,result.error());auto json=equipment::scopePlanToJson(result.value());json.insert("schemaVersion",2);if(!projectAllows(current(),project,{"project.edit","equipment.read","point.edit"}))json.remove("graph");json.remove("confirmedSessionId");return transport::HttpResponse::json(json);
            }
            if(path.endsWith("/point-assignments")){
                const auto revision=input.value("revisionId").toString();if(!equipment::isEquipmentIdentifier(revision))return invalid();
                if(method=="PUT"){
                    quint64 expected=0;if(!keys(input,{"schemaVersion","projectId","revisionId","expectedRevisionRowVersion","operationId","changes"})||!number(input.value("expectedRevisionRowVersion"),&expected)||!expected||!equipment::isEquipmentIdentifier(input.value("operationId").toString())||!input.value("changes").isArray())return invalid();
                    const auto changes=input.value("changes").toArray();if(changes.isEmpty()||changes.size()>100)return invalid();QVector<equipment::PointAssignmentChange> parsed;QSet<QString> seen;
                    for(const auto &value:changes){if(!value.isObject())return invalid();const auto c=value.toObject();quint64 version=0;const auto id=c.value("pointId").toString(),owner=c.value("ownerType").toString(),ownerId=c.value("ownerId").toString();
                        if(c.size()!=4||!keys(c,{"pointId","ownerType","ownerId","expectedRowVersion"})||!equipment::isEquipmentIdentifier(id)||seen.contains(id)||!number(c.value("expectedRowVersion"),&version)||!QStringList{"unassigned","station","area","equipment"}.contains(owner)||(owner=="unassigned"?!ownerId.isEmpty():!equipment::isEquipmentIdentifier(ownerId)))return invalid();seen.insert(id);parsed.append({id,owner,ownerId,version});}
                    auto result=scope->value()->saveAssignmentChanges(project,revision,parsed,expected,input.value("operationId").toString(),reauthorize);if(!result)return failure(context,result.error());auto json=equipment::scopeOperationToJson(result.value());json.insert("schemaVersion",2);return transport::HttpResponse::json(json);
                }
                if(!keys(input,{"projectId","revisionId","pointId","cursor","limit"}))return invalid();
                auto rows=scope->value()->assignments(project,revision);if(!rows)return failure(context,rows.error());
                auto rev=revisions.value()->findById(revision);if(!rev)return failure(context,rev.error());if(!rev.value()||rev.value()->projectId!=project)return publicError(context,404,"EQUIPMENT_SCOPE_NOT_FOUND",QStringLiteral("工程修订不存在"));
                const auto exact=input.value("pointId").toString();QString after;const auto assignmentCursor=input.value("cursor").toString();
                const QJsonObject assignmentBase{{"v",1},{"projectId",project},{"revisionId",revision},{"purpose","equipment.assignments"},{"subject",session.success->user.userId},{"revisionRowVersion",QString::number(rev.value()->rowVersion)},{"assignmentRowVersion",QString::number(rows.value().rowVersion)},{"authzVersion",QString::number(session.success->user.authzVersion)}};
                if(!assignmentCursor.isEmpty()){auto decoded=decodeCursor(assignmentCursor,m_cursorKey);if(!decoded)return invalid();after=decoded->take("after").toString();if(*decoded!=assignmentBase||!equipment::isEquipmentIdentifier(after))return publicError(context,409,"EQUIPMENT_SCOPE_CURSOR_CHANGED",QStringLiteral("草稿或授权已变化，请重新加载"));}
                int limit=50;if(input.contains("limit")){bool ok=false;limit=input.value("limit").toString().toInt(&ok);if(!ok||limit<1||limit>100)return invalid();}
                auto list=points->value()->list(revision,after,{},limit+1);if(!list)return failure(context,list.error());QJsonArray output;QString next;
                auto append=[&](const project::LogicalPoint &point){equipment::PointAssignment assignment{point.pointId,"unassigned",{}};for(const auto &a:rows.value().assignments)if(a.pointId==point.pointId){assignment=a;break;}output.append(QJsonObject{{"pointId",point.pointId},{"name",point.name},{"ownerType",assignment.ownerType},{"ownerId",assignment.ownerId},{"rowVersion",QString::number(assignment.rowVersion)}});};
                if(!exact.isEmpty()){if(!equipment::isEquipmentIdentifier(exact))return invalid();auto found=points->value()->find(revision,exact);if(!found)return failure(context,found.error());if(found.value())append(*found.value());}
                else for(const auto &point:list.value()){if(output.size()==limit){auto token=assignmentBase;token.insert("after",output.last().toObject().value("pointId"));next=encodeCursor(token,m_cursorKey);break;}append(point);}
                if(!projectAllows(current(),project,{"project.edit","equipment.read","point.edit"}))return denied();
                return transport::HttpResponse::json({{"schemaVersion",2},{"projectId",project},{"revisionId",revision},{"revisionRowVersion",QString::number(rev.value()->rowVersion)},{"assignmentRowVersion",QString::number(rows.value().rowVersion)},{"assignments",output},{"nextCursor",next}});
            }
            if(!runtime)return invalid();
            if(!keys(input,path.endsWith("/detail")?QStringList{"projectId","equipmentId"}:QStringList{"projectId","kind","parentId","q","cursor","limit"}))return invalid();
            auto directory=directories.value()->find(project,stamp->revisionId);if(!directory)return failure(context,directory.error());equipment::EquipmentDirectory model;model.projectId=project;
            if(equipmentProjection && ((directory.value()?directory.value()->rowVersion:0)!=directoryRowVersion || !engineering))
                return unavailable();
            if(directory.value()&&!equipment::decodeEquipmentDirectory(directory.value()->directoryJson,&model))return unavailable();
            if(!calculations)return unavailable();
            const auto calculationRecord=calculations.value()->find(project,stamp->revisionId);if(!calculationRecord)return failure(context,calculationRecord.error());
            QHash<QString,QStringList> calculationDependencies;
            if(calculationRecord.value()){project::CalculationConfiguration configuration;if(!project::decodeCalculationConfiguration(calculationRecord.value()->configurationJson,&configuration))return unavailable();
                const auto plan=rules::Calculations::prepare(configuration);if(!plan)return unavailable();
                for(const auto &definition:configuration.definitions)calculationDependencies.insert(definition.pointId,plan->dependencyClosure(definition.pointId));}
            auto allowed=[&](identity::ScopeType type,const QString&id,QStringView permission){
                const auto resource=m_runtime->resolve(project,type,id);if(!resource)return false;
                const identity::AuthorizationEvaluator evaluator;const auto now=equipmentProjection?session.evaluatedAtUtc:QDateTime::currentDateTimeUtc();
                for(const auto &binding:session.success->authorization.bindings){
                    bool dependencies=true;
                    if(type==identity::ScopeType::Point&&calculationDependencies.contains(id))for(const auto &dependency:calculationDependencies[id]){
                        const auto resolved=m_runtime->resolve(project,identity::ScopeType::Point,dependency);
                        dependencies=dependencies&&resolved&&evaluator.allowsRead(session.success->user.userId,{binding},u"point.read",*resolved,now);
                    }
                    if(dependencies&&evaluator.allowsRead(session.success->user.userId,{binding},permission,*resource,now)
                        &&evaluator.allowsRead(session.success->user.userId,{binding},u"workspace.ops.enter",*resource,now))return true;
                }
                return false;
            };
            auto data=equipment::equipmentDirectoryToJson(model);QJsonArray devices,stations,areas;QSet<QString> visibleStations,visibleAreas;
            const auto q=input.value("q").toString();if(q.size()>128)return invalid();
            const auto chosen=input.value("equipmentId").toString();const auto parent=input.value("parentId").toString();
            for(const auto &value:data.value("equipment").toArray()){
                auto device=value.toObject();device.remove("projectTemplate");const auto id=device.value("equipmentId").toString();if(!allowed(identity::ScopeType::Equipment,id,u"equipment.read"))continue;
                if(!chosen.isEmpty()&&id!=chosen)continue;
                if(!parent.isEmpty()){
                    const auto location=m_runtime->resolve(project,identity::ScopeType::Equipment,id);
                    if(!location||(!location->trustedAncestorIds.value(identity::ScopeType::Area).contains(parent)
                        &&!location->trustedAncestorIds.value(identity::ScopeType::Station).contains(parent)))continue;
                }
                if(!q.isEmpty()&&!device.value("name").toString().contains(q,Qt::CaseInsensitive)&&!device.value("code").toString().contains(q,Qt::CaseInsensitive)&&!id.contains(q,Qt::CaseInsensitive))continue;
                QJsonArray bindings;for(const auto &b:device.value("pointBindings").toArray())if(allowed(identity::ScopeType::Point,b.toObject().value("pointId").toString(),u"point.read"))bindings.append(b);
                device.insert("pointBindings",bindings);
                // Auxiliary profile references may contain point/equipment IDs
                // beyond the visible projection; the per-device UI reads only
                // the filtered slots and never receives those hidden relations.
                if(device.value("auxiliaryMonitoring").isObject()){
                    auto monitoring=device.value("auxiliaryMonitoring").toObject();
                    QJsonArray related;for(const auto &other:monitoring.value("relatedEquipmentIds").toArray())if(allowed(identity::ScopeType::Equipment,other.toString(),u"equipment.read"))related.append(other);
                    monitoring.insert("relatedEquipmentIds",related);
                    const auto controller=monitoring.value("controllerEquipmentId").toString();if(!controller.isEmpty()&&!allowed(identity::ScopeType::Equipment,controller,u"equipment.read"))monitoring.insert("controllerEquipmentId",QString{});
                    const auto zone=monitoring.value("zoneAreaId").toString();if(!zone.isEmpty()&&!allowed(identity::ScopeType::Area,zone,u"equipment.read"))monitoring.insert("zoneAreaId",QString{});
                    device.insert("auxiliaryMonitoring",monitoring);
                }
                devices.append(device);visibleStations.insert(device.value("stationId").toString());QString area=device.value("areaId").toString();int depth=0;
                while(!area.isEmpty()&&depth++<8){visibleAreas.insert(area);QString parentArea;for(const auto&a:model.areas)if(a.areaId==area){parentArea=a.parentAreaId;break;}area=parentArea;}
            }
            for(const auto&value:data.value("stations").toArray())if(visibleStations.contains(value.toObject().value("stationId").toString()))stations.append(value);
            for(const auto&value:data.value("areas").toArray())if(visibleAreas.contains(value.toObject().value("areaId").toString()))areas.append(value);
            const auto kind=input.value("kind").toString("equipment");if(!QStringList{"equipment","stations","areas"}.contains(kind))return invalid();QJsonArray selected=kind=="stations"?stations:kind=="areas"?areas:devices;
            const auto key=kind=="stations"?QStringLiteral("stationId"):kind=="areas"?QStringLiteral("areaId"):QStringLiteral("equipmentId");
            QVector<QJsonObject> sorted;for(const auto &v:selected)sorted.append(v.toObject());std::sort(sorted.begin(),sorted.end(),[&](const auto&a,const auto&b){return a.value(key).toString()<b.value(key).toString();});
            QString after;const auto cursor=input.value("cursor").toString();auto cursorBase=QJsonObject{{"v",1},{"projectId",project},{"subject",session.success->user.userId},{"purpose","equipment.runtime"},{"kind",kind},{"parentId",parent},{"q",q},{"revisionId",stamp->revisionId},{"authzVersion",QString::number(session.success->user.authzVersion)},{"scopeGraphVersion",QString::number(stamp->graphVersion)},{"iamVersion",QString::number(stamp->iamVersion)}};
            if(equipmentProjection)cursorBase.insert("projectionVersion",projectionProof.version);
            if(!cursor.isEmpty()){auto decoded=decodeCursor(cursor,m_cursorKey);if(!decoded)return invalid();after=decoded->take("after").toString();if(*decoded!=cursorBase||!equipment::isEquipmentIdentifier(after))return publicError(context,409,"EQUIPMENT_SCOPE_CURSOR_CHANGED",QStringLiteral("目录或授权已变化，请重新加载"));}
            const int maximumPageSize = kind == "equipment" ? 200 : 100;
            int limit=50;if(input.contains("limit")){bool ok=false;limit=input.value("limit").toString().toInt(&ok);if(!ok||limit<1||limit>maximumPageSize)return invalid();}
            QJsonArray page;bool more=false;for(const auto&v:sorted){if(v.value(key).toString()<=after)continue;if(page.size()>=limit){more=true;break;}page.append(v);}
            QString next;if(more){auto c=cursorBase;c.insert("after",page.last().toObject().value(key));next=encodeCursor(c,m_cursorKey);}
            if(!chosen.isEmpty()&&devices.isEmpty())return publicError(context,404,"EQUIPMENT_SCOPE_NOT_FOUND",QStringLiteral("设备不存在或不可见"));
            auto latest=current();if(!valid(latest)||latest.success->user.authzVersion!=session.success->user.authzVersion||!m_runtime->stillCurrent(*stamp))return denied();
            QJsonObject projection{{"schemaVersion",1},{"projectId",project},{"stations",stations},{"areas",areas},{"equipment",kind=="equipment"&&!path.endsWith("/detail")?page:path.endsWith("/detail")?devices:QJsonArray{}}};
            if(data.contains("auxiliaryPresentation"))projection.insert("auxiliaryPresentation",data.value("auxiliaryPresentation"));
            QString scheme="custom";if(engineering){auto resolved=engineering.value()->projectScheme(project,stamp->revisionId);if(!resolved)return failure(context,resolved.error());scheme=resolved.value();}
            auto revisionRecord=revisions.value()->findById(stamp->revisionId);if(!revisionRecord||!revisionRecord.value())return unavailable();
            QJsonArray calculatedPoints;QSet<QString> disclosed;
            for(const auto &device:projection["equipment"].toArray())for(const auto &binding:device.toObject()["pointBindings"].toArray()){
                const auto id=binding.toObject()["pointId"].toString();if(calculationDependencies.contains(id)&&!disclosed.contains(id)){disclosed.insert(id);calculatedPoints.append(id);}}
            QJsonObject body{{"schemaVersion",2},{"projectId",project},{"revisionId",stamp->revisionId},{"scopeGraphVersion",QString::number(stamp->graphVersion)},{"rowVersion",QString::number(directory.value()?directory.value()->rowVersion:0)},{"items",page},{"directory",projection},{"nextCursor",next},{"projectionOnly",true},{"calculatedPoints",calculatedPoints},{"projectScheme",scheme},{"revisionRowVersion",QString::number(revisionRecord.value()->rowVersion)}};
            if(equipmentProjection){
                const auto fresh=directoryProjection(latest,*stamp,directoryRowVersion,m_cursorKey);
                if(fresh.version!=projectionProof.version)return denied();
                body.insert("projectionVersion",fresh.version);
                body.insert("projectionValidUntil",fresh.validUntil.toUTC().toString(Qt::ISODateWithMs));
                projectionProof=fresh;
            }
            auto response=transport::HttpResponse::json(body);
            if(!m_runtime->readAccess().protect(response,latest,{*stamp}))return unavailable();
            if(equipmentProjection)fenceProjectionBoundary(response,projectionProof.validUntil);
            return response;
        };
        try{auto response=execute();disableCaching(&response);promise->addResult(std::move(response));}catch(...){promise->addResult(unavailableResponse(context,false));}promise->finish();
    });return future;
}
}
