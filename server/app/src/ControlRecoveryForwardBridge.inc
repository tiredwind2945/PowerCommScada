QJsonObject exchangeControlRecovery(ForwardIngress *ingress,const control::ControlCommand &command,const QJsonObject &releaseFields,std::function<bool()> authorize,transport::OutboundGuard outboundGuard){
    using Session=integration::forward_::ForwardTlsSession;
    const bool release=!releaseFields.isEmpty();
    const auto unavailable=[release](const char *reason){return release?QJsonObject{}:QJsonObject{{"available",false},{"found",false},{"reasonCode",QString::fromLatin1(reason)}};};
    if(!ingress||QThread::currentThread()==ingress->thread())return unavailable("CONTROL_JOURNAL_BRIDGE_UNAVAILABLE");
    if(!authorize||!authorize())return unavailable("CONTROL_JOURNAL_AUTHORIZATION_REJECTED");
    auto promise=std::make_shared<QPromise<QJsonObject>>();promise->start();auto future=promise->future();
    const QPointer<ForwardIngress> owner(ingress);auto cancelled=std::make_shared<std::atomic_bool>(false);
    struct Challenges{QMutex mutex;QJsonObject value;bool received=false;};auto challenges=std::make_shared<Challenges>();
    QMetaObject::invokeMethod(ingress,[=]{
        auto session=owner?owner->activeSession(command.target.nodeId):nullptr;
        if(*cancelled||!session||!session->welcome()){promise->addResult(unavailable("CONTROL_JOURNAL_SESSION_UNAVAILABLE"));promise->finish();return;}
        const auto *w=session->welcome();
        QJsonObject request{{"protocolVersion",1},{"messageType",release?"ProtocolControlReleaseRequest":"ProtocolControlJournalQuery"},
            {"requestId",QUuid::createUuid().toString(QUuid::WithoutBraces)},{"projectId",command.projectId},{"commandId",command.commandId},
            {"nodeId",w->nodeId},{"instanceId",w->instanceId},{"sessionEpoch",QString::number(w->sessionEpoch)},{"requestSha256",QString::fromLatin1(command.requestSha256)}};
        for(auto it=releaseFields.begin();it!=releaseFields.end();++it)request.insert(it.key(),it.value());
        auto scope=new QObject(owner);auto done=std::make_shared<bool>(false);
        auto finish=[=](QJsonObject result){if(*done)return;*done=true;*cancelled=true;promise->addResult(std::move(result));promise->finish();scope->deleteLater();};
        QObject::connect(session,&Session::closed,scope,[=]{finish(unavailable("CONTROL_JOURNAL_SESSION_CLOSED"));});
        QObject::connect(session,&QObject::destroyed,scope,[=]{finish(unavailable("CONTROL_JOURNAL_SESSION_CLOSED"));});
        if(release){
            QObject::connect(session,&Session::protocolControlReleaseReceived,scope,[=](const QJsonObject&r){if(r["requestId"]==request["requestId"])finish(r);});
            QObject::connect(session,&Session::protocolControlReleaseAuthorizationRequested,scope,[=](const QJsonObject &check){
                if(check["requestId"]!=request["requestId"]||*cancelled)return;QMutexLocker lock(&challenges->mutex);
                if(challenges->received){session->revoke();return;}challenges->received=true;challenges->value=check;
            });
            if(!guardedEnqueue(outboundGuard,[&]{return session->sendProtocolControlRelease(request);})){finish({});return;}
        }else{
            QObject::connect(session,&Session::protocolControlJournalReceived,scope,[=](const QJsonObject&r){if(r["requestId"]==request["requestId"]){
                auto result=r;result["releaseSupported"]=session->welcome()&&session->welcome()->negotiatedCapabilities.contains("controlProtocolReleaseV1");finish(result);
            }});
            if(!guardedEnqueue(outboundGuard,[&]{return session->queryProtocolControlJournal(request);})){finish(unavailable("CONTROL_JOURNAL_QUERY_REJECTED"));return;}
        }
        QTimer::singleShot(release?6500:4500,scope,[=]{finish(unavailable("CONTROL_JOURNAL_QUERY_TIMEOUT"));});
    },Qt::QueuedConnection);
    QDeadlineTimer deadline(7000);
    while(!future.isFinished()&&!deadline.hasExpired()){
        QJsonObject check;{QMutexLocker lock(&challenges->mutex);check=challenges->value;challenges->value={};}
        if(check.isEmpty()){QThread::msleep(2);continue;}
        const auto now=QDateTime::currentDateTimeUtc();const auto end=QDateTime::fromString(check["deadline"].toString(),Qt::ISODateWithMs);
        auto grant=check;grant["messageType"]="ProtocolControlReleaseAuthorizationResult";grant["authorized"]=!*cancelled&&end>now&&authorize();
        grant["grantUntil"]=std::min(now.addSecs(2),end).toString(Qt::ISODateWithMs);
        QMetaObject::invokeMethod(ingress,[=]{if(*cancelled||!owner)return;auto s=owner->activeSession(command.target.nodeId);
            if(!s||!s->welcome()||QString::number(s->welcome()->sessionEpoch)!=grant["sessionEpoch"].toString())return;
            if(!guardedEnqueue(outboundGuard,[&]{return s->sendProtocolControlReleaseAuthorization(grant);}))s->revoke();},Qt::QueuedConnection);
    }
    if(!future.isFinished()){*cancelled=true;return unavailable("CONTROL_JOURNAL_QUERY_TIMEOUT");}return future.result();
}
