#include "managedscadatlsclient.h"
#include "controlsimulationguard.h"
#include <powercomm/controlwire/ProtocolContext.h>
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
bool ManagedScadaTlsClient::protocolRequestAllowed(const QJsonObject &request) const {
    using namespace PowerComm::ControlWire;
    if(!m_active||!m_socket.isEncrypted()||!m_welcome||!m_configService||m_controlStopping||m_dataSuspendedByActivation
        ||m_protocolJournal.isEmpty()||!m_welcome->negotiatedCapabilities.contains("controlProtocolV1")
        ||!m_welcome->negotiatedCapabilities.contains("controlContextV1")||request["nodeId"]!=QJsonValue(m_welcome->nodeId)
        ||request["instanceId"]!=QJsonValue(m_welcome->instanceId)||request["sessionEpoch"]!=QJsonValue(QString::number(m_welcome->sessionEpoch)))return false;
    const auto e=requestExecution(request);if(!e)return false;
    const auto now=QDateTime::currentDateTimeUtc();if(e->deadline<=now||e->deadline>now.addSecs(300))return false;
    auto normalized=e->command;auto target=normalized["target"].toObject();const auto actor=normalized["actor"].toObject(),approver=normalized["approver"].toObject();
    // Reuse the existing strict command-shape parser, without changing the
    // immutable protocol payload or digest sent to the central authority.
    if(target.contains("feedback")||normalized.contains("feedbackEvidence")||actor.contains("subjectType")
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
    finishProtocolAuthorization();
    if(m_protocolExecutor){m_protocolExecutor->disconnect(this);m_protocolExecutor->stop();m_protocolExecutor.reset();}
    m_protocolRequest={};m_protocolExecution.reset();m_protocolAuthorizedPhases=0;
}
}
