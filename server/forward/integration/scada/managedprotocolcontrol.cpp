#include "managedscadatlsclient.h"
#include "controlsimulationguard.h"
#include <powercomm/controlwire/ProtocolContext.h>
#include <powercomm/controlwire/ProtocolRecovery.h>
#include <QRegularExpression>
namespace PowerCommForwarder::Scada {
namespace {
QJsonObject context(const PowerComm::ControlWire::Execution &e,const QString &instance){
    return {{"protocolVersion",1},{"messageType","ProtocolControlContextQuery"},{"requestId",QUuid::createUuid().toString(QUuid::WithoutBraces)},
        {"projectId",e.projectId},{"nodeId",e.nodeId},{"instanceId",instance},{"sessionEpoch",QString::number(e.sessionEpoch)},
        {"configRevision",e.configRevision},{"channelId",e.channelId},{"pointId",e.command["target"].toObject()["pointId"]},
        {"bindingId",e.bindingId},{"sourceGeneration",e.sourceGeneration},{"commonAddress",e.commonAddress}};
}
}
bool ManagedScadaTlsClient::setProtocolControlJournal(QString path){
    if(m_active||m_used||QThread::currentThread()!=thread())return false;
    m_protocolJournal=std::move(path);return true;
}
bool ManagedScadaTlsClient::setProtocolControlOptions(bool automaticProtocolEnabled,bool releaseEnabled){
    if(m_active||m_used||QThread::currentThread()!=thread())return false;
    m_automaticProtocolEnabled=automaticProtocolEnabled;m_protocolReleaseEnabled=releaseEnabled;return true;
}
bool ManagedScadaTlsClient::protocolRequestAllowed(const QJsonObject &request) const {
    using namespace PowerComm::ControlWire;
    if(!m_active||!m_socket.isEncrypted()||!m_welcome||!m_configService||m_controlStopping||dataSuspendedByActivation()
        ||m_protocolJournal.isEmpty()||!m_protocolReleaseRequest.isEmpty()||!m_welcome->negotiatedCapabilities.contains("controlProtocolV1")
        ||!m_welcome->negotiatedCapabilities.contains("controlContextV1")||request["nodeId"]!=QJsonValue(m_welcome->nodeId)
        ||request["instanceId"]!=QJsonValue(m_welcome->instanceId)||request["sessionEpoch"]!=QJsonValue(QString::number(m_welcome->sessionEpoch)))return false;
    const auto e=requestExecution(request);if(!e)return false;
    const auto now=QDateTime::currentDateTimeUtc();if(e->deadline<=now||e->deadline>now.addSecs(300))return false;
    auto normalized=e->command;auto target=normalized["target"].toObject();const auto actor=normalized["actor"].toObject(),approver=normalized["approver"].toObject();
    if(target.contains("feedback")&&QDateTime::fromString(normalized["feedbackEvidence"].toObject()["deadline"].toString(),Qt::ISODateWithMs)<=now)return false;
    // Reuse the existing strict command-shape parser, without changing the
    // immutable protocol payload or digest sent to the central authority.
    const bool scene=normalized["idempotencyKey"].toString().startsWith("s."),system=actor["subjectType"]==QJsonValue("system");
    static const QRegularExpression sceneId(QStringLiteral("\\As\\.[A-Za-z0-9][A-Za-z0-9_-]{0,23}\\.[a-f0-9]{32}\\.[0-7]\\z"));
    if((scene&&(!sceneId.match(normalized["idempotencyKey"].toString()).hasMatch()||normalized["commandId"]!=normalized["idempotencyKey"]
        ||!target.contains("feedback")||!m_welcome->negotiatedCapabilities.contains("controlProtocolSceneV1")))
        ||(system&&(!scene||!m_automaticProtocolEnabled||!m_welcome->negotiatedCapabilities.contains("controlAutomaticProtocolV1")))
        ||(actor.contains("subjectType")&&!system)
        ||(target.contains("feedback")&&!m_welcome->negotiatedCapabilities.contains("controlProtocolFeedbackV1"))
        ||target["action"]==QJsonValue("setpoint")||target["parameterType"]!=QJsonValue("none")
        ||!identifier(actor["actorId"].toString())||!generation(actor["authzVersion"].toString())
        ||(target["approvalRequired"].toBool()&&(!identifier(approver["actorId"].toString())||!generation(approver["authzVersion"].toString()))))return false;
    target.remove("protocolControl");target["executionMode"]="simulation";normalized["target"]=target;
    if(!validSimulationControlCommand(normalized))return false;
    return protocolContextGeneration(context(*e,m_welcome->instanceId))==e->channelGeneration;
}
bool ManagedScadaTlsClient::startProtocolControl(){
    if(!m_welcome||!m_welcome->negotiatedCapabilities.contains("controlProtocolV1"))return true;
    if(m_protocolJournal.isEmpty()||!m_configService||!m_welcome->negotiatedCapabilities.contains("controlContextV1")||m_protocolExecutor)return false;
    m_protocolExecutor=std::make_unique<ProtocolControlExecutor>(&m_configService->runtime(),m_protocolJournal,
        [this](const auto&r,auto phase,const auto&digest){return authorizeProtocolControl(r,phase,digest);},
        [this](const auto&r,const auto&grant){return m_protocolExecution&&r.sessionEpoch==m_protocolExecution->sessionEpoch
            &&grant.digest==m_protocolExecution->digest()&&protocolRequestAllowed(m_protocolRequest);},true);
    if(!m_configService->activeProjectId().isEmpty()&&!m_configService->actualRevision().isEmpty()
        &&!m_protocolExecutor->setJournalContext(m_configService->activeProjectId(),m_configService->actualRevision()))return false;
    connect(m_protocolExecutor.get(),&ProtocolControlExecutor::ready,this,[this](bool healthy){if(!healthy)QTimer::singleShot(0,this,&ManagedScadaTlsClient::close);});
    connect(m_protocolExecutor.get(),&ProtocolControlExecutor::finished,this,[this](QString commandId,QString state,QString reason,bool persisted){
        finishProtocolAuthorization();
        if(!m_active||!m_welcome||m_protocolRequest.isEmpty()||m_protocolRequest["commandId"]!=QJsonValue(commandId))return;
        if(!persisted||!QStringList{"protocol_completed","rejected","result_unknown"}.contains(state))state="result_unknown";
        if(state=="protocol_completed"&&m_protocolAuthorizedPhases!=2){state="result_unknown";reason="CONTROL_PRIOR_COMPLETION_REQUIRES_QUERY";}
        QJsonObject result{{"protocolVersion",1},{"messageType","ProtocolControlResult"},{"state",state},{"reasonCode",reason},{"persisted",persisted}};
        for(const auto key:{"projectId","commandId","nodeId","instanceId","sessionEpoch","executionSha256"})result[key]=m_protocolRequest[key];
        result["requestSha256"]=m_protocolRequest["command"].toObject()["requestSha256"];
        m_protocolRequest={};m_protocolExecution.reset();
        if(!send(QJsonDocument(result).toJson(QJsonDocument::Compact)))QTimer::singleShot(0,this,&ManagedScadaTlsClient::close);
    });
    return m_protocolExecutor->start();
}
void ManagedScadaTlsClient::receiveProtocolControl(const QJsonObject &request){
    if(!m_protocolRequest.isEmpty()||m_pendingControls||!m_protocolExecutor||!m_protocolExecutor->healthy()||!protocolRequestAllowed(request)){close();return;}
    const auto e=PowerComm::ControlWire::requestExecution(request);if(!e){close();return;}
    ProtocolExecutionRequest r;r.intent={e->projectId,e->commandId,{},e->deadline,e->command};r.nodeId=e->nodeId;r.configRevision=e->configRevision;
    r.bindingId=e->bindingId;r.sourceGeneration=e->sourceGeneration;r.channelId=e->channelId;r.sessionEpoch=e->sessionEpoch;r.channelGeneration=e->channelGeneration;r.ioa=e->ioa;r.close=e->close;
    if(e->command["schemaVersion"]==QJsonValue(2)){
        const auto wire=e->command["wireValue"].toObject();r.schemaVersion=2;r.typeId=quint8(wire["typeId"].toInt());
        r.encodedValue=QByteArray::fromHex(wire["encodedHex"].toString().toLatin1());
    }
    m_protocolRequest=request;m_protocolExecution=e;m_protocolAuthorizedPhases=0;
    if(!m_protocolExecutor->submit(std::move(r)))close();
}
QFuture<ProtocolExecutionGrant> ManagedScadaTlsClient::authorizeProtocolControl(const ProtocolExecutionRequest &r,ProtocolControlExecutor::Phase phase,const QByteArray &digest){
    auto promise=std::make_shared<QPromise<ProtocolExecutionGrant>>();promise->start();auto future=promise->future();
    if(m_protocolPromise||!m_protocolExecution||r.sessionEpoch!=m_protocolExecution->sessionEpoch||digest!=m_protocolExecution->digest()||!protocolRequestAllowed(m_protocolRequest)){
        promise->addResult({});promise->finish();return future;}
    const auto check=m_protocolExchange.begin(*m_protocolExecution,m_welcome->instanceId,phase==ProtocolControlExecutor::Phase::Select?"select":"execute",
        m_protocolRequest["command"].toObject()["requestSha256"].toString(),QDateTime::currentDateTimeUtc());
    if(check.isEmpty()){promise->addResult({});promise->finish();return future;}
    m_protocolPromise=promise;m_protocolCheck=check;const auto serial=++m_protocolAuthorizationSerial;
    if(!send(QJsonDocument(check).toJson(QJsonDocument::Compact))){finishProtocolAuthorization();return future;}
    QTimer::singleShot(1500,this,[this,serial]{if(m_protocolAuthorizationSerial==serial)finishProtocolAuthorization();});return future;
}
void ManagedScadaTlsClient::receiveProtocolAuthorization(const QJsonObject &result){
    if(!m_protocolPromise)return; // Late or duplicated grants never create work.
    const auto check=m_protocolCheck;ProtocolExecutionGrant grant;
    if(m_protocolExchange.finish(result,QDateTime::currentDateTimeUtc())&&m_protocolExecution&&protocolRequestAllowed(m_protocolRequest)){
        grant={m_protocolExecution->digest(),check["phase"]==QJsonValue("select")?ProtocolControlExecutor::Phase::Select:ProtocolControlExecutor::Phase::Execute,
            m_protocolExecution->sessionEpoch,QDateTime::fromString(result["grantUntil"].toString(),Qt::ISODateWithMs)};
        ++m_protocolAuthorizedPhases;
    }
    finishProtocolAuthorization(grant);
}
void ManagedScadaTlsClient::finishProtocolAuthorization(ProtocolExecutionGrant grant){
    auto promise=std::move(m_protocolPromise);++m_protocolAuthorizationSerial;m_protocolCheck={};m_protocolExchange.reset();
    if(promise){promise->addResult(std::move(grant));promise->finish();}
}
void ManagedScadaTlsClient::stopProtocolControl(){
    finishProtocolRelease();++m_protocolRecoverySerial;
    finishProtocolAuthorization();
    if(m_protocolExecutor){m_protocolExecutor->disconnect(this);m_protocolExecutor->stop();m_protocolExecutor.reset();}
    m_protocolRequest={};m_protocolExecution.reset();m_protocolAuthorizedPhases=0;
}
bool ManagedScadaTlsClient::protocolRecoveryContext(const QJsonObject &request)const{
    return m_active&&m_socket.isEncrypted()&&m_welcome&&m_protocolExecutor&&m_protocolExecutor->healthy()&&!m_controlStopping
        &&request["nodeId"]==QJsonValue(m_welcome->nodeId)&&request["instanceId"]==QJsonValue(m_welcome->instanceId)
        &&request["sessionEpoch"]==QJsonValue(QString::number(m_welcome->sessionEpoch))
        &&m_welcome->expectedConfigRevisions.contains(request["projectId"].toString());
}
void ManagedScadaTlsClient::receiveProtocolJournalQuery(const QJsonObject &query){
    using namespace PowerComm::ControlWire;
    if(!validJournalQuery(query)||!protocolRecoveryContext(query)||!m_welcome->negotiatedCapabilities.contains("controlProtocolJournalQueryV1")||m_protocolJournalQueries>=4){close();return;}
    ++m_protocolJournalQueries;const auto serial=m_protocolRecoverySerial;
    auto watcher=new QFutureWatcher<Infrastructure::ProtocolJournalResult>(this);
    connect(watcher,&QFutureWatcher<Infrastructure::ProtocolJournalResult>::finished,this,[this,watcher,query,serial]{
        --m_protocolJournalQueries;const auto result=watcher->result();watcher->deleteLater();if(serial!=m_protocolRecoverySerial||!protocolRecoveryContext(query))return;
        const bool available=result.outcome!=Infrastructure::ProtocolJournalOutcome::Unavailable;
        QJsonObject record;QString reason;
        if(result.record){const auto &r=*result.record;const auto command=r.intent.command["command"].toObject();
            if(command["requestSha256"]!=query["requestSha256"]){reason="CONTROL_JOURNAL_IDENTITY_MISMATCH";}
            else record=Infrastructure::protocolControlRecordToJson(r);
        }
        const auto response=journalResult(query,available&&reason.isEmpty(),record,reason.isEmpty()?(available?QString{}:QStringLiteral("CONTROL_STORAGE_UNAVAILABLE")):reason);
        if(!send(QJsonDocument(response).toJson(QJsonDocument::Compact)))close();
    });watcher->setFuture(m_protocolExecutor->queryJournal(query["projectId"].toString(),query["commandId"].toString()));
}
void ManagedScadaTlsClient::finishProtocolRelease(QString reason){
    using namespace PowerComm::ControlWire;
    if(m_protocolReleaseCurrent)m_protocolReleaseCurrent->store(false);
    if(!reason.isEmpty()&&!m_protocolReleaseRequest.isEmpty()&&protocolRecoveryContext(m_protocolReleaseRequest))
        send(QJsonDocument(releaseResult(m_protocolReleaseRequest,false,false,{},reason)).toJson(QJsonDocument::Compact));
    m_protocolReleaseCurrent.reset();m_protocolReleaseRequest={};m_protocolReleaseCheck={};
}
void ManagedScadaTlsClient::receiveProtocolRelease(const QJsonObject &request){
    using namespace PowerComm::ControlWire;
    const auto now=QDateTime::currentDateTimeUtc(),until=QDateTime::fromString(request["deadline"].toString(),Qt::ISODateWithMs);
    if(!validReleaseRequest(request)||!protocolRecoveryContext(request)||!m_protocolReleaseEnabled
        ||!m_welcome->negotiatedCapabilities.contains("controlProtocolReleaseV1")||!m_protocolReleaseRequest.isEmpty()
        ||!m_protocolRequest.isEmpty()||m_pendingControls||m_protocolExecutor->busy()||dataSuspendedByActivation()
        ||until<=now||until>now.addSecs(120)){close();return;}
    m_protocolReleaseRequest=request;m_protocolReleaseCurrent=std::make_shared<std::atomic_bool>(true);
    const auto current=m_protocolReleaseCurrent;auto watcher=new QFutureWatcher<Infrastructure::ProtocolJournalResult>(this);
    connect(watcher,&QFutureWatcher<Infrastructure::ProtocolJournalResult>::finished,this,[this,watcher,request,current]{
        const auto result=watcher->result();watcher->deleteLater();if(!current->load()||!protocolRecoveryContext(request)||m_protocolReleaseRequest!=request)return;
        if(!result.record){finishProtocolRelease("CONTROL_JOURNAL_NOT_FOUND");return;}
        const auto &r=*result.record;const auto record=Infrastructure::protocolControlRecordToJson(r);
        if(r.intent.command["command"].toObject()["requestSha256"]!=request["requestSha256"]){finishProtocolRelease("CONTROL_JOURNAL_IDENTITY_MISMATCH");return;}
        if(r.released){
            const bool same=r.releaseId==request["releaseId"].toString();
            const auto response=releaseResult(request,true,same,record,same?QStringLiteral("CONTROL_RELEASE_ALREADY_PERSISTED"):QStringLiteral("CONTROL_RELEASE_CONFLICT"));
            finishProtocolRelease();if(!send(QJsonDocument(response).toJson(QJsonDocument::Compact)))close();return;
        }
        if(r.version!=request["expectedJournalVersion"].toString().toULongLong()||journalRecordDigest(record)!=request["expectedJournalSha256"].toString().toLatin1()
            ||r.intent.deadline>QDateTime::currentDateTimeUtc()||(r.state!=Infrastructure::ProtocolControlState::ResultUnknown
                &&r.state!=Infrastructure::ProtocolControlState::ProtocolCompleted&&r.state!=Infrastructure::ProtocolControlState::Rejected)){
            finishProtocolRelease("CONTROL_RELEASE_PRECONDITION_CHANGED");return;}
        m_protocolReleaseCheck=releaseAuthorizationCheck(request);const auto check=m_protocolReleaseCheck;
        if(!send(QJsonDocument(check).toJson(QJsonDocument::Compact))){finishProtocolRelease();close();return;}
        QTimer::singleShot(1500,this,[this,current,check]{if(current->load()&&m_protocolReleaseCheck==check)finishProtocolRelease("CONTROL_RELEASE_AUTHORIZATION_TIMEOUT");});
    });watcher->setFuture(m_protocolExecutor->queryJournal(request["projectId"].toString(),request["commandId"].toString()));
}
void ManagedScadaTlsClient::receiveProtocolReleaseAuthorization(const QJsonObject &result){
    using namespace PowerComm::ControlWire;
    if(m_protocolReleaseCheck.isEmpty())return;
    const auto request=m_protocolReleaseRequest;const auto current=m_protocolReleaseCurrent;
    if(!current||!current->load()||!protocolRecoveryContext(request)||!releaseAuthorizationGranted(result,m_protocolReleaseCheck,QDateTime::currentDateTimeUtc())){
        finishProtocolRelease("CONTROL_RELEASE_AUTHORIZATION_REJECTED");return;}
    m_protocolReleaseCheck={};const auto until=QDateTime::fromString(result["grantUntil"].toString(),Qt::ISODateWithMs);
    auto watcher=new QFutureWatcher<Infrastructure::ProtocolJournalResult>(this);
    connect(watcher,&QFutureWatcher<Infrastructure::ProtocolJournalResult>::finished,this,[this,watcher,request,current]{
        const auto result=watcher->result();watcher->deleteLater();if(!current->load()||!protocolRecoveryContext(request)||m_protocolReleaseRequest!=request)return;
        const bool persisted=result.record&&result.record->released&&result.record->releaseId==request["releaseId"].toString()
            &&(result.outcome==Infrastructure::ProtocolJournalOutcome::Applied||result.outcome==Infrastructure::ProtocolJournalOutcome::Existing);
        const auto response=releaseResult(request,persisted,persisted,result.record?Infrastructure::protocolControlRecordToJson(*result.record):QJsonObject{},
            persisted?QStringLiteral("CONTROL_UNKNOWN_MANUALLY_RELEASED"):QStringLiteral("CONTROL_RELEASE_PERSISTENCE_UNKNOWN"));
        finishProtocolRelease();if(!send(QJsonDocument(response).toJson(QJsonDocument::Compact)))close();
    });watcher->setFuture(m_protocolExecutor->releaseJournal(request,until,current));
}
}
