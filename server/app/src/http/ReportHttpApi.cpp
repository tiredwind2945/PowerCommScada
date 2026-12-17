#include "powercommscada/app/ReportHttpApi.h"
#include "powercommscada/app/HistoryReadComposition.h"
#include <algorithm>
#include "powercommscada/persistence/mysql/MySqlHistoryRetentionRepository.h"
#include "powercommscada/identity/Authorization.h"
#include <QJsonDocument>
#include <QPromise>
#include <QUrlQuery>
#include <QDeadlineTimer>
#include <QThread>
#include <QUuid>
#include <QSet>
namespace powercommscada::app {
namespace S=session_http;using namespace persistence;
namespace {
using Repo=mysql::MySqlReportRepository;
bool active(const identity::CurrentSessionResult &s){return s.succeeded()&&s.evaluatedAtUtc.isValid()&&s.evaluatedAtUtc.timeSpec()==Qt::UTC&&s.evaluatedAtUtc.msecsTo(QDateTime::currentDateTimeUtc())>=0&&s.evaluatedAtUtc.msecsTo(QDateTime::currentDateTimeUtc())<=2000&&s.success->user.authzVersion>0&&s.success->authorization.authzVersion==s.success->user.authzVersion&&identity::SessionTokenService{}.evaluate(s.success->session,s.success->user,s.evaluatedAtUtc)==identity::SessionState::Active;}
transport::HttpResponse error(const transport::HttpRequest &r,int status,QString code,QString message){return S::publicError(r,status,code,message);}
transport::HttpResponse storage(const transport::HttpRequest &r,DbError e){int status=e.code==DbErrorCode::NotFound?404:e.code==DbErrorCode::Conflict?409:e.code==DbErrorCode::PermissionDenied?403:e.code==DbErrorCode::InvalidData?400:503;return error(r,status,e.diagnosticCode,QStringLiteral("报表操作未完成，请查询原任务；必要时缩小点位或日期范围"));}
void collect(QJsonValue v,QSet<QString> &ids){if(v.isArray()){for(auto a:v.toArray())collect(a,ids);}else if(v.isObject()){auto o=v.toObject();for(auto it=o.begin();it!=o.end();++it){if(it.key()=="pointId"&&it.value().isString())ids.insert(it.value().toString());else if(it.key()=="dependencies"&&it.value().isArray()){for(auto p:it.value().toArray())if(p.isString())ids.insert(p.toString());else collect(p,ids);}else collect(it.value(),ids);}}}
}
ReportHttpApi::ReportHttpApi(identity::BoundedAuthenticationWorker &a,AuthenticationHttpPolicy p,AppConfig::IdentitySettings s,std::shared_ptr<const ISecretProvider> secrets):m_auth(a),m_policy(std::move(p)),m_settings(std::move(s)),m_secrets(std::move(secrets)){m_http.setMaxThreadCount(2);m_jobs.setMaxThreadCount(1);}
ReportHttpApi::~ReportHttpApi(){stop();}void ReportHttpApi::stop(){m_stopping=true;m_http.waitForDone();m_jobs.waitForDone();}void ReportHttpApi::resume(){m_stopping=false;}
DbResult<std::unique_ptr<Repo>> ReportHttpApi::repository(){using R=DbResult<std::unique_ptr<Repo>>;if(!m_settings.enabled||!m_secrets)return R::failure({DbErrorCode::Unavailable,{},"REPORT_UNAVAILABLE",false});mysql::MySqlProbeConfig c;c.host=m_settings.mysql.host;c.port=m_settings.mysql.port;c.databaseName=m_settings.mysql.databaseName;c.username=m_settings.mysql.username;c.connectOptions=m_settings.mysql.connectOptions+";MYSQL_OPT_CONNECT_TIMEOUT=3;MYSQL_OPT_READ_TIMEOUT=5;MYSQL_OPT_WRITE_TIMEOUT=5;MYSQL_OPT_RECONNECT=FALSE";QString password;if(!m_settings.mysql.allowEmptyPassword){auto secret=m_secrets->resolve(m_settings.mysql.passwordSecretRef);if(!secret.succeeded())return R::failure({DbErrorCode::Unavailable,{},"REPORT_UNAVAILABLE",false});password=QString::fromUtf8(secret.value->bytes());}auto r=Repo::connect(c,password);S::wipe(password);return r;}
identity::CurrentSessionResult ReportHttpApi::current(const QString &token){if(m_stopping)return {};auto call=m_auth.submit(identity::CurrentSessionRequest{token,{},false});if(!call.accepted())return {};QDeadlineTimer deadline(5000);while(!call.result.isFinished()&&!deadline.hasExpired()&&!m_stopping)QThread::msleep(2);return call.result.isFinished()?call.result.result():identity::CurrentSessionResult{};}
bool ReportHttpApi::allowed(const identity::CurrentSessionResult &s,const QJsonObject &t,bool exporting)const{
 if(!active(s)||(!t["actorUserId"].toString().isEmpty()&&t["actorUserId"]!=s.success->user.userId))return false;
 const QString project=t["projectId"].toString(),kind=t["kind"].toString(),prefix=kind=="alarms"?"alarm":kind=="soe"?"event":"history";auto closures=t["closures"].toObject();auto points=t["pointIds"].toArray();if(points.isEmpty())return false;
 for(auto p:points){QStringList ids{p.toString()};for(auto v:closures[p.toString()].toArray())if(!ids.contains(v.toString()))ids.append(v.toString());bool granted=false;
  for(const auto &binding:s.success->authorization.bindings){bool covers=true;for(const auto &id:ids){auto resource=m_scope.point(project,id);if(!resource){covers=false;break;}identity::AuthorizationEvaluator ev;const QVector<identity::RoleBinding> one{binding};if(!ev.allowsRead(s.success->user.userId,one,prefix+".read",*resource,s.evaluatedAtUtc)||!ev.allowsRead(s.success->user.userId,one,u"workspace.ops.enter",*resource,s.evaluatedAtUtc)||(exporting&&!ev.allows(s.success->user.userId,one,prefix+".export",*resource,s.evaluatedAtUtc))){covers=false;break;}}if(covers){granted=true;break;}}
  if(!granted)return false;
 }return true;
}
QFuture<transport::HttpResponse> ReportHttpApi::handle(const transport::HttpRequest &request){const auto context=S::responseContext(request);const bool write=request.method=="POST";
 if((request.method!="GET"&&!write)||(write&&request.path!="/api/v1/reports"))return S::ready(error(context,400,"REPORT_INVALID",QStringLiteral("请求方法无效")));
 if(write&&!S::originAllowed(request,m_policy))return S::ready(error(context,403,"AUTH_ORIGIN_REJECTED",QStringLiteral("请求来源不受信任")));
 auto cookie=S::cookie(request,S::kSessionCookieName);if(cookie.state!=S::CookieState::Found||!S::canonicalToken(cookie.value))return S::ready(error(context,401,"AUTH_SESSION_INVALID",QStringLiteral("登录会话已失效")));
 if(write){auto token=request.headers.value("x-csrf-token").toLatin1(),expected=S::csrfToken(cookie.value);bool okay=S::canonicalToken(token)&&S::constantTimeEqual(token,expected);S::wipe(token);S::wipe(expected);if(!okay){S::wipe(cookie.value);return S::ready(error(context,403,"AUTH_CSRF_REJECTED",QStringLiteral("安全校验失败")));}}
 QJsonObject input;bool parsed=true;if(write){QJsonParseError e;auto d=QJsonDocument::fromJson(request.body,&e);input=d.object();parsed=S::contentTypeIsJson(request)&&request.query.isEmpty()&&request.body.size()<=16384&&e.error==QJsonParseError::NoError&&d.isObject();}else{parsed=request.body.isEmpty()&&request.query.size()<=1024;for(auto pair:QUrlQuery(request.query).queryItems(QUrl::FullyDecoded)){if(input.contains(pair.first))parsed=false;input[pair.first]=pair.second;}}
 const auto path=request.path;const QString action=input.value("action").toString();report::Request spec;
 QString inputError=QStringLiteral("报表参数无效");
 if(write&&action=="create")parsed=parsed&&report::parseRequest(input,&spec,&inputError);else{QSet<QString> allowedKeys=write?QSet<QString>{"schemaVersion","action","projectId","operationId"}:path=="/api/v1/reports/catalog/projects"?QSet<QString>{"kind"}:path=="/api/v1/reports/catalog"?QSet<QString>{"projectId","kind","after","q","selected"}:path=="/api/v1/reports"?QSet<QString>{"projectId","after"}:path.endsWith("/rows")?QSet<QString>{"projectId","operationId","offset"}:QSet<QString>{"projectId","operationId"};for(auto it=input.begin();it!=input.end();++it)if(!allowedKeys.contains(it.key()))parsed=false;if(write)parsed=parsed&&input["schemaVersion"]==1&&(action=="cancel"||action=="delete");}
 if(!parsed||(path!="/api/v1/reports/catalog/projects"&&input.value("projectId").toString().isEmpty())){S::wipe(cookie.value);return S::ready(error(context,400,"REPORT_INVALID",inputError));}
 {QMutexLocker lock(&m_mutex);if(m_stopping||m_inFlight>=16){S::wipe(cookie.value);return S::ready(S::unavailableResponse(context,true));}++m_inFlight;}
 QString token=QString::fromLatin1(cookie.value);S::wipe(cookie.value);auto promise=std::make_shared<QPromise<transport::HttpResponse>>();promise->start();auto future=promise->future();
 m_http.start([this,promise,context,input,path,write,action,spec,token=std::move(token)]()mutable{struct End{ReportHttpApi *self;QString &token;~End(){S::wipe(token);QMutexLocker l(&self->m_mutex);--self->m_inFlight;}}end{this,token};
 auto run=[&]()->transport::HttpResponse{
  auto auth=current(token);if(!active(auth))return error(context,401,"AUTH_SESSION_INVALID",QStringLiteral("请重新登录后查询原任务"));auto connected=repository();if(!connected)return storage(context,connected.error());auto &repo=*connected.value();
  {QMutexLocker init(&m_initialize);if(!m_initialized){auto r=repo.interrupt();if(!r)return storage(context,r.error());m_initialized=true;}}
  const auto project=input["projectId"].toString(),op=input["operationId"].toString(),actor=auth.success->user.userId;QVector<identity::ScopeGraphStamp> stamps;if(path!="/api/v1/reports/catalog/projects"&&!m_scope.capture(project,stamps))return error(context,403,"REPORT_DENIED",QStringLiteral("当前工程范围不可用"));
  QJsonObject output,task;QVector<QJsonObject> catalogProofs;const bool exporting=path.endsWith("/download")||path.endsWith("/print");QByteArray attachment;
  if(path.startsWith("/api/v1/reports/catalog")){
   const auto kind=input.value("kind").toString();if(!QSet<QString>{"hourly","statistics","alarms","soe"}.contains(kind)||input.value("q").toString().size()>128||(input.contains("selected")&&input.value("selected").toString()!="1"))return error(context,400,"REPORT_INVALID",QStringLiteral("目录参数无效"));
   if(path.endsWith("/projects")){auto projects=repo.catalogProjects();if(!projects)return storage(context,projects.error());QJsonArray visible;const auto prefix=kind=="alarms"?"alarm":kind=="soe"?"event":"history";for(auto v:projects.value()){const auto p=v.toObject()["projectId"].toString();bool granted=false;for(const auto &binding:auth.success->authorization.bindings){identity::AuthorizationEvaluator ev;const QVector<identity::RoleBinding> one{binding};if(binding.projectId==p&&ev.allowsInAnyScope(actor,one,QString::fromLatin1(prefix)+".read",auth.evaluatedAtUtc)&&ev.allowsInAnyScope(actor,one,u"workspace.ops.enter",auth.evaluatedAtUtc)){granted=true;break;}}if(granted){if(!m_scope.capture(p,stamps))return error(context,403,"REPORT_DENIED",QStringLiteral("目录范围不可用"));visible.append(v);}}output={{"schemaVersion",1},{"projects",visible},{"nextAfterProjectId",projects.value().size()==2?QJsonValue("multiple"):QJsonValue(QJsonValue::Null)}};
   }else{auto begun=repo.beginSnapshot();if(!begun)return storage(context,begun.error());auto page=repo.catalog(project,input.value("after").toString(),input.value("q").toString(),input.value("selected").toString()=="1");if(!page)return storage(context,page.error());QJsonArray points;auto candidates=page.value()["points"].toArray();QString after;int scanned=0;for(auto v:candidates){++scanned;auto p=v.toObject();after=p["pointId"].toString();QJsonObject proof{{"projectId",project},{"kind",kind},{"pointIds",QJsonArray{after}},{"closures",QJsonObject{{after,p["dependencies"]}}}};if(allowed(auth,proof,false)){points.append(p);catalogProofs.append(proof);if(points.size()==100)break;}}output={{"schemaVersion",1},{"projectId",project},{"activeRevisionId",page.value()["revisionId"]},{"points",points},{"nextAfterPointId",(scanned<candidates.size()||page.value()["more"].toBool())?QJsonValue(after):QJsonValue(QJsonValue::Null)}};}
  }else if(write&&action=="create"){
   task=report::requestJson(spec);task["actorUserId"]=actor;if(!allowed(auth,task,false))return error(context,403,"REPORT_DENIED",QStringLiteral("缺少所选点位读取权限"));
   auto existing=repo.task(project,op,actor);if(existing){task=existing.value();if(!allowed(auth,task,false))return error(context,403,"REPORT_DENIED",QStringLiteral("原报表授权已变化"));auto replay=repo.create(spec,actor,{});if(!replay)return storage(context,replay.error());output=replay.value();}
   else{if(existing.error().code!=DbErrorCode::NotFound)return storage(context,existing.error());
   auto snapshot=repository();if(!snapshot)return storage(context,snapshot.error());auto begun=snapshot.value()->beginSnapshot();if(!begun)return storage(context,begun.error());auto frozen=snapshot.value()->freeze(spec);if(!frozen)return storage(context,frozen.error());task["closures"]=frozen.value()["closures"];if(!allowed(current(token),task,false)||!m_scope.current(stamps))return error(context,403,"REPORT_DENIED",QStringLiteral("授权或工程范围已变化"));auto created=repo.create(spec,actor,frozen.value());if(!created)return storage(context,created.error());output=created.value();task=output;}
   if(output["state"]=="queued"){QMutexLocker lock(&m_mutex);auto key=project+"/"+op;if(!m_scheduled.contains(key)){m_scheduled.insert(key);auto queued=output;auto jobToken=token;m_jobs.start([this,queued,jobToken]()mutable{generate(queued,jobToken);S::wipe(jobToken);});}}
  }else if(path=="/api/v1/reports"&&!write){auto tasks=repo.list(project,actor,input["after"].toString());if(!tasks)return storage(context,tasks.error());QJsonArray visible;for(auto v:tasks.value())if(allowed(auth,v.toObject(),false))visible.append(v);output={{"schemaVersion",1},{"tasks",visible},{"nextAfter",tasks.value().size()==20?tasks.value().last().toObject()["operationId"]:QJsonValue(QJsonValue::Null)}};
  }else{
   auto loaded=repo.task(project,op,actor);if(!loaded)return storage(context,loaded.error());task=loaded.value();if(!allowed(auth,task,exporting))return error(context,403,"REPORT_DENIED",QStringLiteral("缺少报表及其依赖的当前授权"));
   if(write){auto changed=repo.transition(project,op,actor,action=="cancel"?"cancelled":"deleted");if(!changed)return storage(context,changed.error());auto after=repo.task(project,op,actor);if(!after)return storage(context,after.error());output=after.value();}
   else if(path.endsWith("/rows")||exporting){bool numeric=true;int offset=0;if(input.contains("offset")){offset=input["offset"].toString().toInt(&numeric);numeric=numeric&&QString::number(offset)==input["offset"].toString();}if(!numeric||offset<0||offset%100)return error(context,400,"REPORT_OFFSET_INVALID",QStringLiteral("结果分页位置无效"));if(path.endsWith("/print")&&task["rowCount"].toInt()>2000)return error(context,409,"REPORT_PRINT_LIMIT",QStringLiteral("超过2000行，请下载Excel打印"));auto rows=repo.rows(project,op,actor,offset,exporting?report::MaximumRows:100);if(!rows)return storage(context,rows.error());output={{"schemaVersion",1},{"task",task},{"rows",rows.value()},{"offset",offset},{"nextOffset",offset+rows.value().size()<task["rowCount"].toInt()?QJsonValue(offset+rows.value().size()):QJsonValue(QJsonValue::Null)}};
    if(path.endsWith("/download")){attachment=report::workbook(task,rows.value());if(attachment.isEmpty())return error(context,409,"REPORT_FILE_BUDGET",QStringLiteral("Excel超过32MiB，请缩小报表范围"));}
    if(exporting){auto a=repo.audit(project,op,actor,path.endsWith("/print")?"print":"export");if(!a)return storage(context,a.error());}
   }else if(path.endsWith("/task"))output=task;else return error(context,404,"REPORT_NOT_FOUND",QStringLiteral("报表接口不存在"));
  }
  auth=current(token);for(const auto &proof:catalogProofs)if(!allowed(auth,proof,false))return error(context,403,"REPORT_DENIED",QStringLiteral("点位目录授权已变化"));if(!active(auth)||(!task.isEmpty()&&!allowed(auth,task,exporting))||!m_scope.current(stamps))return error(context,403,"REPORT_DENIED",QStringLiteral("授权或工程范围已变化"));if(output.contains("projects")){QJsonArray visible;const auto kind=input.value("kind").toString();const QString action=(kind=="alarms"?QString("alarm"):kind=="soe"?QString("event"):QString("history"))+".read";for(auto v:output["projects"].toArray()){bool granted=false;for(const auto &binding:auth.success->authorization.bindings){identity::AuthorizationEvaluator ev;QVector<identity::RoleBinding> one{binding};if(binding.projectId==v.toObject()["projectId"]&&ev.allowsInAnyScope(actor,one,action,auth.evaluatedAtUtc)&&ev.allowsInAnyScope(actor,one,u"workspace.ops.enter",auth.evaluatedAtUtc)){granted=true;break;}}if(granted)visible.append(v);}output["projects"]=visible;}
  if(output.contains("tasks")){QJsonArray filtered;for(auto v:output["tasks"].toArray())if(allowed(auth,v.toObject(),false))filtered.append(v);output["tasks"]=filtered;}
  auto response=transport::HttpResponse::json(output);if(!attachment.isEmpty()){response.body=attachment;response.contentType="application/vnd.openxmlformats-officedocument.spreadsheetml.sheet";response.headers={{"Content-Disposition","attachment; filename=\"central-report.xlsx\""}};}S::disableCaching(&response);if(!m_scope.protect(response,auth,stamps))return error(context,403,"REPORT_DENIED",QStringLiteral("出站权限已变化"));return response;
 };try{promise->addResult(run());}catch(...){promise->addResult(error(context,503,"REPORT_UNAVAILABLE",QStringLiteral("报表操作中断，请查询原任务")));}promise->finish();});return future;
}
void ReportHttpApi::generate(QJsonObject task,QString token){
 QDeadlineTimer deadline(120000);
 const auto project=task["projectId"].toString(),op=task["operationId"].toString(),actor=task["actorUserId"].toString();
 struct End{ReportHttpApi *self;QString key;QString &token;~End(){S::wipe(token);QMutexLocker l(&self->m_mutex);self->m_scheduled.remove(key);}}end{this,project+"/"+op,token};
 auto target=repository();if(!target)return;auto &out=*target.value();auto old=out.task(project,op,actor);if(!old||old.value()["state"]!="queued")return;
 auto fail=[&](QString code){(void)out.transition(project,op,actor,m_stopping?"interrupted":"failed",{{"errorCode",code}});};
 try{
 auto auth=current(token);if(!allowed(auth,task,false)){fail("REPORT_PERMISSION_CHANGED");return;}
 QJsonObject request;for(auto k:{"schemaVersion","projectId","operationId","kind","fromDate","throughDate","pointIds","toleranceMinutes"})request[k]=task[k];report::Request spec;if(!report::parseRequest(request,&spec)){fail("REPORT_INVALID");return;}
 QVector<identity::ScopeGraphStamp> stamps;if(!m_scope.capture(project,stamps)){fail("REPORT_SCOPE_UNAVAILABLE");return;}
 auto source=repository();if(!source||!source.value()->beginSnapshot()){fail("REPORT_SNAPSHOT_UNAVAILABLE");return;}auto frozen=source.value()->freeze(spec);if(!frozen){fail("REPORT_SOURCE_UNAVAILABLE");return;}if(frozen.value()["revisionId"]!=task["frozen"].toObject()["revisionId"]){fail("REPORT_REVISION_CHANGED");return;}
 const auto generated=QDateTime::currentDateTimeUtc();task["frozen"]=frozen.value();task["generatedAt"]=generated.toString(Qt::ISODateWithMs);task["partialPeriod"]=generated.toSecsSinceEpoch()<report::midnight(spec.throughDate.addDays(1));
 // Queued records from an older binary (if admitted before execution)
 // must be stamped with the algorithm that actually calculates the result.
 task["algorithmVersion"]=spec.kind=="alarms"?"central-report-v1":"central-report-v3";
 QJsonObject details{{"algorithmVersion",task["algorithmVersion"]},{"frozen",frozen.value()},{"generatedAt",task["generatedAt"]},{"partialPeriod",task["partialPeriod"]}};
 if(!out.transition(project,op,actor,"running",details))return;QJsonArray chunk,all;int chunkIndex=0,total=0;qint64 resultBytes=0;QJsonObject closures=frozen.value()["closures"].toObject();
 auto checkpoint=[&]{if(m_stopping||deadline.hasExpired()||!m_scope.current(stamps))return false;auto t=out.task(project,op,actor);if(!t||t.value()["state"]!="running")return false;task["closures"]=closures;return allowed(current(token),task,false);};
 auto closure=[&](QString point,QJsonObject evidence){QSet<QString> ids;collect(evidence,ids);for(auto v:closures[point].toArray())ids.insert(v.toString());if(ids.size()>256)return false;auto list=ids.values();std::sort(list.begin(),list.end());closures[point]=QJsonArray::fromStringList(list);return true;};
 auto flush=[&]{if(chunk.isEmpty())return true;if(!checkpoint())return false;auto result=out.append(project,op,actor,chunkIndex++,chunk);chunk={};return bool(result);};
 auto writeRow=[&](QJsonObject row){if(++total>report::MaximumRows||deadline.hasExpired())return false;resultBytes+=QJsonDocument(row).toJson(QJsonDocument::Compact).size();if(resultBytes>128*1024*1024)return false;chunk.append(row);all.append(row);return chunk.size()<100||flush();};
 for(auto v:frozen.value()["points"].toArray()){
  auto point=v.toObject();auto id=point["pointId"].toString();report::Reducer reducer(spec,point,generated,writeRow);
  bool acquiredPointIncluded=false;
  auto consumeSample=[&](const report::Sample &sample){
   if(sample.makeAcquiredEvidence){
    // An acquired sample contains exactly its indexed point. Its validated
    // source cannot contribute another point to the authorization closure.
    if(!acquiredPointIncluded && !closure(id,QJsonObject{{"pointId",id}}))return false;
    acquiredPointIncluded=true;
   }else if(!closure(id,sample.evidence))return false;
   return reducer.consume(sample);
  };
  // SOE has its own retention policy. Emit a coverage marker, not a
  // fabricated event, even if every requested event has been removed.
  if(spec.kind=="soe"&&point.contains("retainedFrom")){
   const auto start=report::midnight(spec.fromDate);
   const auto through=std::min(std::pair{point["retainedFrom"].toString().toLongLong(),quint32(point["retainedNanos"].toInt())},
    std::min(std::pair{report::midnight(spec.throughDate.addDays(1)),quint32(0)},
             std::pair{generated.toSecsSinceEpoch(),quint32(generated.time().msec()*1000000+1)}));
   if(through>std::pair{start,quint32(0)}&&
      !writeRow({{"type","soe"},{"pointId",id},{"name",point["name"]},{"unit",point["unit"]},
                 {"time",report::localTime(start)},{"status","retainedGap"},
                 {"retainedFrom",report::localTime(point["retainedFrom"].toString().toLongLong(),point["retainedNanos"].toInt())},
                 {"evidence",QJsonObject{{"gapFrom",report::localTime(start)},
                                         {"gapThrough",report::localTime(through.first,through.second)}}}})){
    fail(deadline.hasExpired()?"REPORT_TIME_BUDGET":"REPORT_RESULT_BUDGET");return;
   }
  }
  auto result=source.value()->scan(spec,id,generated.toSecsSinceEpoch(),consumeSample,[&](const QJsonObject &event){auto row=event;row["name"]=point["name"];row["unit"]=point["unit"];return closure(id,row["evidence"].toObject())&&writeRow(row);},checkpoint,quint32(generated.time().msec())*1000000+1,Repo::EvidenceMode::Deferred);
  if(!result){fail(deadline.hasExpired()?"REPORT_TIME_BUDGET":result.error().diagnosticCode);return;}if((spec.kind=="hourly"||spec.kind=="statistics")&&!reducer.finish()){fail("REPORT_RESULT_BUDGET");return;}
 }
 if(!flush()||!checkpoint()){fail(deadline.hasExpired()?"REPORT_TIME_BUDGET":"REPORT_CANCELLED_OR_REVOKED");return;}task["closures"]=closures;task["rowCount"]=total;
 const auto scannedRows=source.value()->scannedRows(),readBytes=source.value()->scannedBytes();
 // The rows and authorization closure are frozen. Release the MySQL
 // snapshot/retention pin before compressing the workbook.
 source.takeValue().reset();
 const auto checkedWorkbook=report::workbook(task,all);
 if(deadline.hasExpired()){fail("REPORT_TIME_BUDGET");return;}
 if(checkedWorkbook.isEmpty()||checkedWorkbook.size()>report::MaximumFileBytes-4096){fail("REPORT_FILE_BUDGET");return;}
 if(!checkpoint()){fail(deadline.hasExpired()?"REPORT_TIME_BUDGET":"REPORT_CANCELLED_OR_REVOKED");return;}
 (void)out.transition(project,op,actor,"completed",{{"rowCount",total},{"closures",closures},{"scannedRows",QString::number(scannedRows)},{"readBytes",QString::number(readBytes)},{"elapsedMillis",QString::number(120000-deadline.remainingTime())}});
 }catch(...){fail("REPORT_EXECUTION_INTERRUPTED");}
}
}
