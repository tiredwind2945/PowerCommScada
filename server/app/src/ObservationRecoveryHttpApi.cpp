#include "powercommscada/app/ObservationRecoveryHttpApi.h"
#include "powercommscada/persistence/mysql/MySqlRecoveryObservationRepository.h"
#include "powercommscada/persistence/mysql/MySqlProjectRepository.h"
#include "powercommscada/identity/Authorization.h"
#include <powercomm/forwardwire/RecoveryObservation.h>
#include <QDeadlineTimer>
#include <QPromise>
#include <QThread>
#include <QUrlQuery>
namespace powercommscada::app {
namespace S=session_http;namespace W=PowerComm::ForwardWire;namespace R=PowerComm::ForwardWire::Recovery;
namespace {
using persistence::DbErrorCode;
transport::HttpResponse json(const QJsonObject &o){transport::HttpResponse r;r.status=200;r.body=QJsonDocument(o).toJson(QJsonDocument::Compact);r.headers.push_back({"Content-Type","application/json; charset=utf-8"});S::disableCaching(&r);return r;}
transport::HttpResponse denied(const transport::HttpRequest &r){return S::publicError(r,403,"ALARM_RECOVERY_ACCESS_DENIED",QStringLiteral("告警恢复需要同一条工程范围读取和恢复安装授权"));}
transport::HttpResponse storage(const transport::HttpRequest &r,const persistence::DbError &e){
    if(e.code==DbErrorCode::PermissionDenied)return denied(r);
    if(e.code==DbErrorCode::CommitResultUnknown)return S::publicError(r,503,"ALARM_RECOVERY_RESULT_UNKNOWN",QStringLiteral("提交结果未知，请查询原操作号；不得创建替代安装任务"));
    if(e.code==DbErrorCode::Conflict)return S::publicError(r,409,"ALARM_RECOVERY_CONFLICT",QStringLiteral("证据、消费者位置或当前告警状态已变化，请核验原操作"));
    if(e.code==DbErrorCode::InvalidData)return S::publicError(r,400,"ALARM_RECOVERY_EVIDENCE_INVALID",QStringLiteral("恢复输入、边界或规则证据不完整"));
    return S::unavailableResponse(r,false);
}
bool validSession(const identity::CurrentSessionResult &s){return s.succeeded()&&s.evaluatedAtUtc.isValid()&&s.evaluatedAtUtc.timeSpec()==Qt::UTC&&s.success->authorization.authzVersion==s.success->user.authzVersion&&s.success->user.authzVersion
    &&identity::SessionTokenService{}.evaluate(s.success->session,s.success->user,s.evaluatedAtUtc)==identity::SessionState::Active;}
bool allowed(const identity::CurrentSessionResult &s,const QString &project,bool write){
    if(!validSession(s))return false;identity::ResourceContext resource;resource.projectId=project;
    for(const auto &b:s.success->authorization.bindings){if(b.projectId!=project||b.scopeType!=identity::ScopeType::Project)continue;
        const auto permits=[&](QStringView key){return identity::AuthorizationEvaluator{}.allows(s.success->user.userId,{b},key,resource,s.evaluatedAtUtc);};
        if(permits(u"alarm.read")&&(!write||permits(u"alarm.recovery.install"))&&(permits(u"workspace.ops.enter")||permits(u"workspace.engineering.enter")))return true;}
    return false;
}
transport::HttpResponse afterEnqueue(transport::HttpResponse response,std::function<void()> callback){if(!callback)return response;const auto guard=response.outboundGuard;response.outboundGuard=[guard,callback=std::move(callback)](const std::function<void()> &enqueue){bool queued=false;const auto send=[&]{enqueue();queued=true;};const bool accepted=guard?guard(send):(send(),true);callback();return accepted&&queued;};return response;}
QJsonObject publicOperation(const alarm::ObservationRecoveryOperation &op){const auto &r=op.report;QJsonArray states,transitions,blockers;for(const auto &s:r.states)states.append(alarm::encodeAlarmStateJson(s));for(const auto &t:r.transitions)transitions.append(alarm::encodeAlarmTransitionJson(t));for(const auto &b:r.blockers)blockers.append(b);
    QJsonObject result{{"schemaVersion",r.monoCheckpoint?2:1},{"operationId",op.operationId},{"projectId",op.projectId},{"nodeId",op.nodeId},{"streamId",r.streamId},{"startBoundaryId",r.startBoundaryId},{"endBoundaryId",r.endBoundaryId},{"fromSequence",QString::number(r.fromSequence)},{"throughSequence",QString::number(r.throughSequence)},
        {"candidateComplete",r.rulesComplete},{"ruleCoverage","archivedOrdinaryRules"},{"rawInputComplete",r.rawInputComplete},{"installationRequiresCurrentFence",true},{"targetCommitted",false},{"liveCurrent",false},{"recoveryOnly",true},{"states",states},{"transitions",transitions},{"blockers",blockers}};
    if(r.monoCheckpoint){qsizetype unknown=0;for(const auto &s:r.states)if(s.state.indeterminate)++unknown;result["timingPolicy"]="observationMonoV1";result["knownRuleCount"]=int(r.states.size()-unknown);result["indeterminateRuleCount"]=int(unknown);result["ruleCoverage"]="completeSameNodeObservationMonoClosure";result["candidateComplete"]=r.rulesComplete&&unknown==0&&!r.states.isEmpty();}return result;
}
QJsonObject publicInstallation(const alarm::ObservationRecoveryInstallation &r,bool committed){QJsonArray states;for(const auto &s:r.states)states.append(alarm::encodeAlarmStateJson(s));
    QJsonObject result{{"schemaVersion",r.monoCheckpoint?2:1},{"installationId",r.installationId},{"operationId",r.operationId},{"projectId",r.projectId},{"nodeId",r.nodeId},{"streamId",r.streamId},{"consumerRetainedFrom",QString::number(r.consumerRetainedFrom)},{"consumerNextSequence",QString::number(r.consumerNextSequence)},{"consumerRowVersion",QString::number(r.consumerRowVersion)},
        {"sqlCommitted",true},{"targetCommitted",committed},{"liveCurrent",false},{"requiresFreshSnapshot",true},{"runtimeHandoffVerified",committed},{"recoveryOnly",true},{"states",states}};if(r.monoCheckpoint){result["installedThroughSequence"]=QString::number(r.monoCheckpoint->nextSequence);result["coveredTailInputCount"]=int(r.monoCheckpoint->nextSequence-r.catchUpFromSequence);}return result;
}
}
ObservationRecoveryHttpApi::ObservationRecoveryHttpApi(identity::BoundedAuthenticationWorker &a,AuthenticationHttpPolicy p,AppConfig::IdentitySettings s,std::shared_ptr<const ISecretProvider> secrets,ObservationRecoveryInstallDispatcher install)
    :m_auth(a),m_policy(std::move(p)),m_settings(std::move(s)),m_secrets(std::move(secrets)),m_install(std::move(install)){m_pool.setMaxThreadCount(2);m_pool.setExpiryTimeout(-1);}
ObservationRecoveryHttpApi::~ObservationRecoveryHttpApi(){stop();}
void ObservationRecoveryHttpApi::resume(){QMutexLocker lock(&m_mutex);if(m_inFlight)return;m_cancelled=std::make_shared<std::atomic_bool>(false);m_stopping=false;}
void ObservationRecoveryHttpApi::stop(){m_cancelled->store(true);{QMutexLocker lock(&m_mutex);m_stopping=true;}m_pool.waitForDone();}
QFuture<transport::HttpResponse> ObservationRecoveryHttpApi::prepare(const transport::HttpRequest &r){return handle(r,Action::Prepare);}
QFuture<transport::HttpResponse> ObservationRecoveryHttpApi::operation(const transport::HttpRequest &r){return handle(r,Action::Operation);}
QFuture<transport::HttpResponse> ObservationRecoveryHttpApi::install(const transport::HttpRequest &r){return handle(r,Action::Install);}
QFuture<transport::HttpResponse> ObservationRecoveryHttpApi::boundaries(const transport::HttpRequest &r){return handle(r,Action::Boundaries);}
QFuture<transport::HttpResponse> ObservationRecoveryHttpApi::installation(const transport::HttpRequest &r){return handle(r,Action::Installation);}
QFuture<transport::HttpResponse> ObservationRecoveryHttpApi::handle(const transport::HttpRequest &request,Action action){
    const auto context=S::responseContext(request);const bool write=action==Action::Prepare||action==Action::Install;
    if(request.method!=(write?QStringLiteral("POST"):QStringLiteral("GET")))return S::ready(S::publicError(context,400,"ALARM_RECOVERY_INVALID",QStringLiteral("请求方法无效")));
    if(write&&!S::originAllowed(request,m_policy))return S::ready(S::publicError(context,403,"AUTH_ORIGIN_REJECTED",QStringLiteral("请求来源不受信任")));
    auto session=S::cookie(request,S::kSessionCookieName);if(session.state!=S::CookieState::Found||!S::canonicalToken(session.value)){S::wipe(session.value);return S::ready(S::publicError(context,401,"AUTH_SESSION_INVALID",QStringLiteral("登录会话已失效")));}
    if(write){auto actual=request.headers.value("x-csrf-token").toLatin1(),expected=S::csrfToken(session.value);const bool okay=S::canonicalToken(actual)&&S::constantTimeEqual(actual,expected);S::wipe(actual);S::wipe(expected);if(!okay){S::wipe(session.value);return S::ready(S::publicError(context,403,"AUTH_CSRF_REJECTED",QStringLiteral("请求安全校验失败")));}}
    QJsonObject input;bool parsed=true;if(write){QJsonParseError e;const auto d=QJsonDocument::fromJson(request.body,&e);input=d.object();parsed=request.query.isEmpty()&&S::contentTypeIsJson(request)&&request.body.size()<=4096&&e.error==QJsonParseError::NoError&&d.isObject();
        parsed=parsed&&(action==Action::Prepare?R::keys(input,{"schemaVersion","projectId","nodeId","operationId","startBoundaryId","endBoundaryId"}):R::keys(input,{"schemaVersion","projectId","nodeId","operationId","installationId"}))&&input["schemaVersion"]==QJsonValue(1);
    }else{parsed=request.body.isEmpty()&&request.query.size()<=512;for(const auto &p:QUrlQuery(request.query).queryItems(QUrl::FullyDecoded)){if(input.contains(p.first))parsed=false;input[p.first]=p.second;}if(action==Action::Boundaries){if(!input.contains("afterBoundaryId"))input["afterBoundaryId"]="";if(!input.contains("limit"))input["limit"]="100";parsed=parsed&&R::keys(input,{"projectId","nodeId","afterBoundaryId","limit"})&&W::uint64(input["limit"])&&input["limit"].toString().toULongLong()<=100;}else parsed=parsed&&(action==Action::Operation?R::keys(input,{"projectId","operationId"}):R::keys(input,{"projectId","installationId"}));}
    for(auto it=input.begin();it!=input.end();++it)if(it.key()!="schemaVersion"&&it.key()!="limit"&&!(it.key()=="afterBoundaryId"&&it.value()==QJsonValue(""))&&!W::identifier(it.value().toString()))parsed=false;
    if(!parsed){S::wipe(session.value);return S::ready(S::publicError(context,400,"ALARM_RECOVERY_INVALID",QStringLiteral("恢复请求参数无效")));}
    {QMutexLocker lock(&m_mutex);if(m_stopping||m_inFlight>=16){S::wipe(session.value);return S::ready(S::unavailableResponse(context,!m_stopping));}++m_inFlight;}
    auto promise=std::make_shared<QPromise<transport::HttpResponse>>();promise->start();auto future=promise->future();QString token=QString::fromLatin1(session.value);S::wipe(session.value);auto totalDeadline=std::make_shared<QDeadlineTimer>(30000);
    m_pool.start([this,promise,context,input,action,write,totalDeadline,token=std::move(token)]()mutable{
        struct End{ObservationRecoveryHttpApi *self;QString &token;~End(){S::wipe(token);QMutexLocker lock(&self->m_mutex);--self->m_inFlight;}}end{this,token};
        const auto execute=[&]()->transport::HttpResponse{
            const auto current=[authWorker=&m_auth,token,cancelled=m_cancelled,totalDeadline]{if(cancelled->load()||totalDeadline->hasExpired())return identity::CurrentSessionResult{};auto call=authWorker->submit(identity::CurrentSessionRequest{token,{},false});if(!call.accepted())return identity::CurrentSessionResult{};QDeadlineTimer deadline(std::min<qint64>(20000,std::max<qint64>(0,totalDeadline->remainingTime())));while(!call.result.isFinished()&&!deadline.hasExpired()&&!totalDeadline->hasExpired())QThread::msleep(2);return call.result.isFinished()?call.result.result():identity::CurrentSessionResult{};};
            const auto project=input["projectId"].toString();auto auth=current();if(!validSession(auth)){if(auth.outcome==identity::CurrentSessionOutcome::InvalidSession)return S::publicError(context,401,"AUTH_SESSION_INVALID",QStringLiteral("登录会话已失效"));return S::unavailableResponse(context,false);}if(!allowed(auth,project,write))return denied(context);
            QVector<identity::ScopeGraphStamp> stamps;if(!m_scope.capture(project,stamps))return denied(context);
            const auto authorized=[scope=m_scope,current,project,stamps,write,cancelled=m_cancelled,totalDeadline]{return !cancelled->load()&&!totalDeadline->hasExpired()&&scope.current(stamps)&&allowed(current(),project,write);};
            if(!m_settings.enabled||!m_secrets)return S::unavailableResponse(context,false);persistence::mysql::MySqlProbeConfig c;c.host=m_settings.mysql.host;c.port=m_settings.mysql.port;c.databaseName=m_settings.mysql.databaseName;c.username=m_settings.mysql.username;c.connectOptions=m_settings.mysql.connectOptions;c.connectOptions+=";MYSQL_OPT_CONNECT_TIMEOUT=3;MYSQL_OPT_READ_TIMEOUT=5;MYSQL_OPT_WRITE_TIMEOUT=5;MYSQL_OPT_RECONNECT=FALSE";
            QString password;if(!m_settings.mysql.allowEmptyPassword){const auto secret=m_secrets->resolve(m_settings.mysql.passwordSecretRef);if(!secret.succeeded())return S::unavailableResponse(context,false);password=QString::fromUtf8(secret.value->bytes());}auto connected=persistence::mysql::MySqlRecoveryObservationRepository::connect(c,password);auto projects=persistence::mysql::MySqlProjectRepository::connect(c,password);S::wipe(password);if(!connected)return storage(context,connected.error());if(!projects)return storage(context,projects.error());const auto enabled=projects.value()->findById(project);if(!enabled)return storage(context,enabled.error());if(!enabled.value()||enabled.value()->status==project::ProjectStatus::Disabled)return S::publicError(context,404,"ALARM_RECOVERY_PROJECT_UNAVAILABLE",QStringLiteral("工程不存在或已停用"));auto &repo=*connected.value();QJsonObject output;std::function<void()> resync;
            identity::audit::AuditContext audit;audit.requestId=context.requestId;audit.sessionId=auth.success->session.sessionId;audit.sourceId="alarm.recovery.http";audit.authzVersion=auth.success->user.authzVersion;
            if(action==Action::Boundaries){const auto rows=repo.boundaries(project,input["nodeId"].toString(),input["afterBoundaryId"].toString(),input["limit"].toString().toInt());if(!rows)return storage(context,rows.error());output={{"schemaVersion",1},{"projectId",project},{"nodeId",input["nodeId"]},{"boundaries",rows.value()},{"nextAfterBoundaryId",rows.value().size()==input["limit"].toString().toInt()?rows.value().last().toObject()["boundaryId"]:QJsonValue(QJsonValue::Null)}};
            }else if(action==Action::Prepare){const auto start=repo.boundary(input["startBoundaryId"].toString()),finish=repo.boundary(input["endBoundaryId"].toString());if(!start||!finish)return S::unavailableResponse(context,false);if(!start.value()||!finish.value()||start.value()->boundary["projectId"]!=QJsonValue(project)||finish.value()->boundary["projectId"]!=QJsonValue(project)||start.value()->boundary["nodeId"]!=input["nodeId"]||finish.value()->boundary["nodeId"]!=input["nodeId"])return denied(context);
                if(!authorized())return denied(context);const auto old=repo.operation(input["operationId"].toString());if(!old)return storage(context,old.error());const auto now=QDateTime::currentDateTimeUtc();const auto time=old.value()?old.value()->processedTime:realtime::UtcInstant{now.toSecsSinceEpoch(),quint32(now.time().msec())*1000000U};auto result=repo.isolate(input["operationId"].toString(),input["startBoundaryId"].toString(),input["endBoundaryId"].toString(),time,authorized,auth.success->user.userId,audit);if(!result)return storage(context,result.error());if(result.value().projectId!=project||result.value().nodeId!=input["nodeId"].toString())return denied(context);output=publicOperation(result.value());
            }else if(action==Action::Operation){const auto op=repo.operation(input["operationId"].toString());if(!op)return storage(context,op.error());if(!op.value()||op.value()->projectId!=project)return denied(context);output=publicOperation(*op.value());
            }else if(action==Action::Installation){const auto receipt=repo.installation(input["installationId"].toString());if(!receipt)return storage(context,receipt.error());if(!receipt.value()||receipt.value()->projectId!=project)return denied(context);output=publicInstallation(*receipt.value(),false);
            }else{if(!m_install)return S::unavailableResponse(context,false);const auto op=repo.operation(input["operationId"].toString());if(!op)return storage(context,op.error());if(!op.value()||op.value()->projectId!=project||op.value()->nodeId!=input["nodeId"].toString()||op.value()->report.states.isEmpty())return denied(context);
                auto pending=m_install(project,op.value()->nodeId,op.value()->report.states.first().rule.configRevision,op.value()->operationId,input["installationId"].toString(),authorized,auth.success->user.userId,audit);QDeadlineTimer deadline(std::min<qint64>(25000,std::max<qint64>(0,totalDeadline->remainingTime())));while(pending.isValid()&&!pending.isFinished()&&!deadline.hasExpired()&&!totalDeadline->hasExpired())QThread::msleep(2);if(!pending.isValid()||!pending.isFinished())return S::publicError(context,503,"ALARM_RECOVERY_RESULT_UNKNOWN",QStringLiteral("安装尚未完成，请查询原安装操作号"));const auto installed=pending.result();if(!installed)return storage(context,installed.error());output=publicInstallation(installed.value().receipt,installed.value().targetCommitted);resync=installed.value().afterResponseEnqueued;
            }
            const auto remainsEnabled=projects.value()->findById(project);if(!remainsEnabled)return afterEnqueue(storage(context,remainsEnabled.error()),resync);if(!remainsEnabled.value()||remainsEnabled.value()->status==project::ProjectStatus::Disabled)return afterEnqueue(S::publicError(context,404,"ALARM_RECOVERY_PROJECT_UNAVAILABLE",QStringLiteral("工程不存在或已停用")),resync);
            auth=current();if(!allowed(auth,project,write)||!m_scope.current(stamps))return afterEnqueue(denied(context),resync);auto response=json(output);if(!m_scope.protect(response,auth,stamps))return afterEnqueue(denied(context),resync);return afterEnqueue(std::move(response),resync);
        };
        promise->addResult(execute());promise->finish();
    });return future;
}
}
