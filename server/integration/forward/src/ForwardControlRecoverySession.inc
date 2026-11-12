bool ForwardTlsSession::queryProtocolControlJournal(const QJsonObject &query){
    using namespace PowerComm::ControlWire;
    const auto *w=welcome();
    if(QThread::currentThread()!=thread()||publicationQuiesceActive()||!w||m_stage!=Stage::Ready||!w->negotiatedCapabilities.contains("controlProtocolJournalQueryV1")
        ||!validJournalQuery(query)||!m_journalQuery.isEmpty()||!m_releasePending.isEmpty()||!m_protocolPending.isEmpty()
        ||query["nodeId"]!=w->nodeId||query["instanceId"]!=w->instanceId||query["sessionEpoch"]!=QString::number(w->sessionEpoch))return false;
    if(!sendTrusted(QJsonDocument(query).toJson(QJsonDocument::Compact)))return false;
    m_journalQuery=query;m_recoveryElapsed.start();const auto id=query["requestId"];
    QTimer::singleShot(4000,this,[this,id]{if(m_journalQuery.value("requestId")==id)closeWithReason(ForwardSessionCloseReason::SessionTimeout);});return true;
}
bool ForwardTlsSession::sendProtocolControlRelease(const QJsonObject &request){
    using namespace PowerComm::ControlWire;const auto *w=welcome();const auto now=QDateTime::currentDateTimeUtc();
    const auto deadline=QDateTime::fromString(request["deadline"].toString(),Qt::ISODateWithMs);
    if(QThread::currentThread()!=thread()||publicationQuiesceActive()||!w||m_stage!=Stage::Ready||!w->negotiatedCapabilities.contains("controlProtocolReleaseV1")
        ||!validReleaseRequest(request)||!m_journalQuery.isEmpty()||!m_releasePending.isEmpty()||!m_protocolPending.isEmpty()||!m_controlPending.isEmpty()
        ||request["nodeId"]!=w->nodeId||request["instanceId"]!=w->instanceId||request["sessionEpoch"]!=QString::number(w->sessionEpoch)
        ||deadline<=now||deadline>now.addSecs(120))return false;
    if(!sendTrusted(QJsonDocument(request).toJson(QJsonDocument::Compact)))return false;
    m_releasePending=request;m_releaseCheck={};m_recoveryElapsed.start();const auto id=request["requestId"];
    QTimer::singleShot(6000,this,[this,id]{if(m_releasePending.value("requestId")==id)closeWithReason(ForwardSessionCloseReason::SessionTimeout);});return true;
}
bool ForwardTlsSession::sendProtocolControlReleaseAuthorization(const QJsonObject &result){
    using namespace PowerComm::ControlWire;
    if(QThread::currentThread()!=thread()||m_releasePending.isEmpty()||m_releaseCheck.isEmpty()||!m_releaseCheckElapsed.isValid()||m_releaseCheckElapsed.elapsed()>=1500)return false;
    auto echo=result;echo.remove("authorized");echo.remove("grantUntil");echo["messageType"]="ProtocolControlReleaseAuthorizationCheck";
    if(echo!=m_releaseCheck||!result["authorized"].isBool()||result.size()!=m_releaseCheck.size()+2)return false;
    if(result["authorized"].toBool()&&!releaseAuthorizationGranted(result,m_releaseCheck,QDateTime::currentDateTimeUtc()))return false;
    if(!sendTrusted(QJsonDocument(result).toJson(QJsonDocument::Compact)))return false;
    m_releaseCheck={};m_releaseCheckElapsed.invalidate();return true;
}
