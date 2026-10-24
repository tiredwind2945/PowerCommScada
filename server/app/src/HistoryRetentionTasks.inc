QFuture<transport::HttpResponse> HistoryQueryHttpApi::retentionTasks(const transport::HttpRequest &request){return retentionTaskRequest(request,false);}
QFuture<transport::HttpResponse> HistoryQueryHttpApi::retentionTaskRequest(const transport::HttpRequest &request,bool internal,quint64 generation){
 const auto context=session_http::responseContext(request);const auto invalid=[&]{return QtFuture::makeReadyValueFuture(error(context,400,"RETENTION_TASK_INVALID","保留任务字段无效"));};const bool write=request.method==u"POST";QJsonObject body;QString action;history::RetentionTarget target;QString project,id;quint64 expected=0;bool valid=true;
 if(write){if(!request.query.isEmpty()||request.body.size()>8192||!session_http::contentTypeIsJson(request)||!session_http::originAllowed(request,m_retentionPolicy))return QtFuture::makeReadyValueFuture(error(context,403,"RETENTION_ORIGIN_REJECTED","保留任务来源无效"));auto raw=sessionCookie(request);auto token=session_http::csrfToken(raw);auto supplied=request.headers.value("x-csrf-token").toLatin1();const bool csrf=!raw.isEmpty()&&session_http::constantTimeEqual(token,supplied);session_http::wipe(raw);session_http::wipe(token);session_http::wipe(supplied);if(!csrf)return QtFuture::makeReadyValueFuture(error(context,403,"AUTH_CSRF_REJECTED","请求校验失败"));const auto doc=QJsonDocument::fromJson(request.body);if(!doc.isObject())return invalid();body=doc.object();action=body["action"].toString();}
 else{if(request.method!=u"GET"||!request.body.isEmpty()||request.query.size()>1024)return invalid();for(const auto &field:request.query.split('&')){const auto pair=field.split('=');if(pair.size()!=2||body.contains(pair[0]))return invalid();body[pair[0]]=QUrl::fromPercentEncoding(pair[1].toLatin1());}action=body.contains("operationId")?"command":body.contains("taskId")?"query":"inspect";}
 QSet<QString> fields;const auto numeric=[&](const char *key){bool ok=false;const auto str=body[key].toString();const auto n=str.toULongLong(&ok);valid=valid&&ok&&QString::number(n)==str;return n;};
 if(action==u"inspect"){fields={"projectId","kind","pointId","nodeId","streamId"};target={body["kind"].toString(),body["projectId"].toString(),body["pointId"].toString(),body["nodeId"].toString(),body["streamId"].toString()};project=target.projectId;valid=!write&&history::validateRetentionTarget(target)&&target.kind!=u"producer";}
 else if(action==u"query"||action==u"command"){fields={"projectId",action==u"command"?"operationId":"taskId"};project=body["projectId"].toString();id=body[action==u"command"?"operationId":"taskId"].toString();valid=!write;}
 else if(action==u"configure"||action==u"create"){fields={"schemaVersion","action","target"};valid=history::readRetentionTarget(body["target"].toObject(),&target)&&target.kind!=u"producer";project=target.projectId;if(action==u"configure"){fields.unite({"expectedRowVersion","enabled","retentionDays","rowsPerSecond","operationId"});expected=numeric("expectedRowVersion");valid=valid&&body["enabled"].isBool()&&body["retentionDays"].isDouble()&&body["retentionDays"].toDouble()==body["retentionDays"].toInt()&&body["retentionDays"].toInt()>=1&&body["retentionDays"].toInt()<=36500&&body["rowsPerSecond"].isDouble()&&body["rowsPerSecond"].toDouble()==body["rowsPerSecond"].toInt()&&body["rowsPerSecond"].toInt()>=1&&body["rowsPerSecond"].toInt()<=1000;}else{fields.unite({"projectId","taskId","expectedPolicyRowVersion"});id=body["taskId"].toString();valid=valid&&body["projectId"]==QJsonValue(project);expected=numeric("expectedPolicyRowVersion");}}
 else if(action==u"start"||action==u"resume"||action==u"cancel"||(internal&&action==u"step")){fields={"schemaVersion","action","projectId","taskId","expectedRowVersion"};if(action!=u"step")fields.insert("operationId");project=body["projectId"].toString();id=body["taskId"].toString();expected=numeric("expectedRowVersion");}else return invalid();
 static const QRegularExpression stable(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9._:-]{0,63}\\z"));const auto names=body.keys();if((action==u"configure"||action==u"start"||action==u"resume"||action==u"cancel")&&!stable.match(body["operationId"].toString()).hasMatch())return invalid();if(!valid||QSet<QString>(names.begin(),names.end())!=fields||!stable.match(project).hasMatch()||(!id.isEmpty()&&!stable.match(id).hasMatch())||((action!=u"inspect"&&action!=u"configure")&&id.isEmpty())||(write&&body["schemaVersion"]!=QJsonValue(1)))return invalid();
 const bool execute=action==u"start"||action==u"resume"||action==u"step";auto session=std::make_shared<identity::CurrentSessionResult>();return readAuthorized(request,project,{},false,[this,context,target,project,id,action,expected,body,request,session,generation,internal](const Reauthorize &reauthorize){
  const auto affectedGeneration=[&]{if(internal)return generation;QMutexLocker lock(&m_mutex);return m_retentionSlots.value(project+"/"+id);}();
  if(!m_retentionTasks)return error(context,503,"RETENTION_TASK_UNAVAILABLE","持久保留仓储未装配");auto repository=m_retentionTasks();if(!repository)return error(context,503,"RETENTION_TASK_UNAVAILABLE","持久保留仓储不可用");const history::HistoryRetentionAuthorizer authorize=[session,reauthorize]{history::HistoryRetentionAuthorization result;if(reauthorize()||!session->succeeded())return result;result={session->success->user.userId,session->success->session.sessionId,session->success->user.authzVersion,true};return result;};
  auto result=action==u"inspect"?repository.value()->inspect(target):action==u"configure"?repository.value()->configure(target,expected,body["enabled"].toBool(),quint32(body["retentionDays"].toInt()),quint32(body["rowsPerSecond"].toInt()),authorize,body["operationId"].toString()):action==u"create"?repository.value()->create(id,target,expected,authorize):action==u"command"?repository.value()->command(project,id):repository.value()->task(project,id);
  bool commandReplayed=false;
  if(result&&(action==u"start"||action==u"resume"||action==u"cancel")){
    auto changed=repository.value()->transitionCommand(project,id,action,expected,authorize,body["operationId"].toString());
    if(!changed)result=persistence::DbResult<QJsonObject>::failure(changed.error());
    else{commandReplayed=changed.value().replayed;result=persistence::DbResult<QJsonObject>::success(changed.takeValue().response);}
  }
  if(result&&action==u"step"){const auto task=result.value()["record"].toObject();if(task["payload"].toObject()["state"]==QJsonValue("running")){const auto active=task["payload"].toObject()["activeChunkId"].toString();if(active.isEmpty())result=repository.value()->prepareChunk(project,id,task["rowVersion"].toString().toULongLong(),authorize);if(result){const auto current=result.value()["record"].toObject()["payload"].toObject();if(current["state"]==QJsonValue("running")&&!current["activeChunkId"].toString().isEmpty())result=repository.value()->commitChunk(project,id,current["activeChunkId"].toString(),authorize);}}}
  if(!result){const auto &e=result.error();if(e.code==persistence::DbErrorCode::CommitResultUnknown&&!id.isEmpty()){
    {QMutexLocker lock(&m_mutex);if(affectedGeneration&&m_retentionSlots.value(project+"/"+id)==affectedGeneration)m_retentionSlots.remove(project+"/"+id);}
    QMetaObject::invokeMethod(this,[this,project,id,affectedGeneration]{releaseRetentionRun(project+"/"+id,affectedGeneration);},Qt::QueuedConnection);
  }return error(context,e.code==persistence::DbErrorCode::PermissionDenied?403:e.code==persistence::DbErrorCode::Conflict?409:e.code==persistence::DbErrorCode::NotFound?404:503,e.diagnosticCode,e.userMessage);}
  if(!commandReplayed&&(action==u"start"||action==u"resume")){
    const auto key=project+"/"+id;quint64 admittedGeneration=0;
    {
      QMutexLocker lock(&m_mutex);
      if(m_stopping||(!m_retentionSlots.contains(key)&&m_retentionSlots.size()>=history::RetentionTaskBudget::MaximumRunningTasks))
        return error(context,503,"RETENTION_DRIVER_CAPACITY","原任务及命令已保存，当前驱动未接纳；请查询原任务和原命令后显式恢复");
      if(m_retentionSlotSequence==std::numeric_limits<quint64>::max())return error(context,503,"RETENTION_DRIVER_CAPACITY","任务已保存，驱动代次已用尽；请查询原任务");
      admittedGeneration=++m_retentionSlotSequence;m_retentionSlots.insert(key,admittedGeneration);
    }
    QMetaObject::invokeMethod(this,[this,request,id,project,admittedGeneration,resuming=action==u"resume"]{
    {QMutexLocker lock(&m_mutex);if(m_stopping||m_retentionSlots.value(project+"/"+id)!=admittedGeneration)return;}
    auto next=request;next.body=QJsonDocument(QJsonObject{{"schemaVersion",1},{"action","step"},{"projectId",project},{"taskId",id},{"expectedRowVersion","0"}}).toJson(QJsonDocument::Compact);
    const auto key=project+"/"+id;auto existing=m_retentionRuns.find(key);
    if(existing!=m_retentionRuns.end()&&existing->generation==admittedGeneration){
        // Re-reading an original command never resets a busy request or its
        // post-completion monotonic interval. Only refresh the current token.
        existing->request=next;return;
    }
    RetentionRun run;run.request=next;run.generation=admittedGeneration;
    if(resuming)run.nextStep=QDeadlineTimer(history::RetentionTaskBudget::MinimumChunkIntervalMilliseconds,Qt::PreciseTimer);
    m_retentionRuns.insert(key,std::move(run));runRetentionTasks();
  },Qt::QueuedConnection);}
  if(!commandReplayed&&action==u"cancel")QMetaObject::invokeMethod(this,[this,project,id,affectedGeneration]{releaseRetentionRun(project+"/"+id,affectedGeneration);},Qt::QueuedConnection);return response(result.value());
 },execute?QStringLiteral("history.retention.execute"):QStringLiteral("history.retention.manage"),session);
}
void HistoryQueryHttpApi::runRetentionTasks(){
 if(m_stopping)return;for(auto it=m_retentionRuns.begin();it!=m_retentionRuns.end();++it){if(it->busy||!it->nextStep.hasExpired())continue;it->busy=true;const auto key=it.key();const auto generation=it->generation;auto *watcher=new QFutureWatcher<transport::HttpResponse>(this);connect(watcher,&QFutureWatcher<transport::HttpResponse>::finished,this,[this,watcher,key,generation]{const auto result=watcher->result();watcher->deleteLater();auto it=m_retentionRuns.find(key);if(it==m_retentionRuns.end()||it->generation!=generation)return;const auto body=QJsonDocument::fromJson(result.body).object();const auto code=body["code"].toString();const auto state=body["record"].toObject()["payload"].toObject()["state"].toString();if((result.status!=200&&code!=u"RETENTION_RATE_LIMIT")||(result.status==200&&state!=u"running")){releaseRetentionRun(key,generation);return;}// Count from the acknowledgement/failure completion, not the timer's
    // previous tick or a pre-COMMIT wall clock. A slow commit and a small
    // byte-limited chunk cannot make the next larger chunk run early.
    it->nextStep=QDeadlineTimer(history::RetentionTaskBudget::MinimumChunkIntervalMilliseconds,Qt::PreciseTimer);
    it->busy=false;});watcher->setFuture(retentionTaskRequest(it->request,true,generation));}
}

void HistoryQueryHttpApi::releaseRetentionRun(const QString &key,quint64 generation){
 if(!generation)return; // no original slot never grants authority over a later one
 auto run=m_retentionRuns.find(key);
 if(run!=m_retentionRuns.end()&&run->generation==generation)m_retentionRuns.erase(run);
 QMutexLocker lock(&m_mutex);
 if(m_retentionSlots.value(key)==generation)m_retentionSlots.remove(key);
}
