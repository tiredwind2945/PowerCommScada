#include "managedscadatlsclient.h"
#include "controlsimulationguard.h"
#include <powercomm/controlwire/ProtocolContext.h>
#include <powercomm/controlwire/ProtocolRecovery.h>
#include <QRegularExpression>
#include <algorithm>
#include <powercomm/controlwire/ExactDecimal.h>
#include <powercomm/app/runtime/channelmanager.h>
namespace PowerCommForwarder::Scada {
namespace {
QJsonObject context(const PowerComm::ControlWire::Execution &e,const QString &instance){
    return {{"protocolVersion",1},{"messageType","ProtocolControlContextQuery"},{"requestId",QUuid::createUuid().toString(QUuid::WithoutBraces)},
        {"projectId",e.projectId},{"nodeId",e.nodeId},{"instanceId",instance},{"sessionEpoch",QString::number(e.sessionEpoch)},
        {"configRevision",e.configRevision},{"channelId",e.channelId},{"pointId",e.command["target"].toObject()["pointId"]},
        {"bindingId",e.bindingId},{"sourceGeneration",e.sourceGeneration},{"commonAddress",e.commonAddress}};
}
bool managedApprovedFloatSetpoint(const QJsonObject &c,QDateTime now,bool direct)
{
    using namespace PowerComm::ControlWire;
    const auto target=c["target"].toObject(), protocol=target["protocolControl"].toObject();
    const auto operation=target["operation"].toObject(), parameter=c["parameter"].toObject();
    const auto actor=c["actor"].toObject(), approver=c["approver"].toObject(), feedback=target["feedback"].toObject();
    const auto predicate=feedback["predicate"].toObject();
    const auto identity=[](const QJsonObject &a){
        const auto session=a["sessionId"].toString();
        return a.size()==3&&identifier(a["actorId"].toString())&&generation(a["authzVersion"].toString())
            &&!QUuid(session).isNull()&&QUuid(session).toString(QUuid::WithoutBraces)==session;
    };
    const auto canonicalTime=[](const QJsonValue &text){
        const auto t=QDateTime::fromString(text.toString(),Qt::ISODateWithMs);
        return t.isValid()&&t.toUTC().toString(Qt::ISODateWithMs)==text.toString()?t:QDateTime{};
    };
    const auto created=canonicalTime(c["createdAt"]),approved=canonicalTime(c["approvedAt"]),deadline=canonicalTime(c["deadline"]);
    const auto armed=canonicalTime(c["feedbackEvidence"].toObject()["armedAt"]);
    if(c["schemaVersion"]!=QJsonValue(2)||!identity(actor)||!identity(approver)||actor["actorId"]==approver["actorId"]
        ||!identifier(c["idempotencyKey"].toString())||c["idempotencyKey"].toString().startsWith("s.")||c["idempotencyKey"].toString().startsWith("f.")
        ||!created.isValid()||!approved.isValid()||!armed.isValid()||!deadline.isValid()
        ||created>approved||approved>armed||armed>now||deadline<=now||deadline>created.addSecs(300)
        ||target["approvalRequired"]!=QJsonValue(true)||target["action"]!=QJsonValue("setpoint")
        ||target["parameterType"]!=QJsonValue("decimal")||parameter.size()!=2||parameter["type"]!=QJsonValue("decimal")
        ||protocol["typeId"]!=QJsonValue(50)||protocol["valueSource"]!=QJsonValue("parameter")
        ||protocol["selectBeforeExecute"]!=QJsonValue(!direct)
        ||feedback["expectedSource"]!=QJsonValue("parameter")||predicate["kind"]!=QJsonValue("range")
        ||!operation["unit"].isString()||operation["unit"].toString().isEmpty()||operation["unit"].toString().size()>32
        ||!operation["step"].isString()||!operation["choices"].isArray()||!operation["choices"].toArray().isEmpty()
        ||!operation["maximumAgeMillis"].isDouble()||operation["maximumAgeMillis"].toDouble()!=operation["maximumAgeMillis"].toInt(-1)
        ||(operation["maximumAgeMillis"].toInt()!=0
            &&(operation["maximumAgeMillis"].toInt()<100||operation["maximumAgeMillis"].toInt()>3600000)))return false;
    const auto exact=[](const QJsonValue &text){
        return text.isString()&&text.toString().size()<=64?ExactDecimal::parse(text.toString()):std::nullopt;
    };
    const auto value=exact(parameter["value"]), minimum=exact(target["minimum"]), maximum=exact(target["maximum"]);
    const auto low=exact(predicate["minimum"]),high=exact(predicate["maximum"]);
    const auto zero=ExactDecimal::parse(u"0");
    if(!value||!minimum||!maximum||value->compare(*minimum)<0||value->compare(*maximum)>0
        ||!low||!high||low->compare(*zero)<0||high->compare(*zero)<0||predicate["value"]!=QJsonValue(""))return false;
    if(operation["step"].toString().isEmpty())return true;
    const auto step=exact(operation["step"]),delta=value->subtract(*minimum);
    return step&&step->compare(*zero)>0&&delta&&delta->multipleOf(*step);
}
}
bool ManagedScadaTlsClient::setProtocolControlJournal(QString path){
    if(m_active||m_used||QThread::currentThread()!=thread())return false;
    m_protocolJournal=std::move(path);return true;
}
bool ManagedScadaTlsClient::setProtocolControlOptions(bool automaticProtocolEnabled,bool releaseEnabled,bool typedProtocolEnabled,bool managedDirectEnabled){
    if(m_active||m_used||QThread::currentThread()!=thread())return false;
#if !defined(POWERCOMM_APP_IEC104_CHECKED_SERVER_SETUP_V1)
    if(typedProtocolEnabled||managedDirectEnabled)return false;
#endif
#if !defined(POWERCOMM_APP_IEC104_DIRECT_EXECUTE_V1)
    if(managedDirectEnabled)return false;
#endif
    m_automaticProtocolEnabled=automaticProtocolEnabled;m_protocolReleaseEnabled=releaseEnabled;
    m_typedProtocolEnabled=typedProtocolEnabled;m_managedDirectEnabled=managedDirectEnabled;return true;
}
bool ManagedScadaTlsClient::protocolRequestAllowed(const QJsonObject &request) const {
    using namespace PowerComm::ControlWire;
    if(!m_active||!m_socket.isEncrypted()||!m_welcome||!m_configService||m_controlStopping||dataSuspendedByActivation()
        ||m_protocolJournal.isEmpty()||!m_protocolReleaseRequest.isEmpty()||!m_welcome->negotiatedCapabilities.contains("controlProtocolV1")
        ||!m_welcome->negotiatedCapabilities.contains("controlContextV1")||request["nodeId"]!=QJsonValue(m_welcome->nodeId)
        ||request["instanceId"]!=QJsonValue(m_welcome->instanceId)||request["sessionEpoch"]!=QJsonValue(QString::number(m_welcome->sessionEpoch)))return false;
    const bool allowDirect=m_managedDirectEnabled&&m_welcome->negotiatedCapabilities.contains("controlManagedDirectV1")
        &&m_welcome->negotiatedCapabilities.contains("controlProtocolFeedbackV1");
    const auto e=requestExecution(request,false,allowDirect);if(!e)return false;
    const auto now=QDateTime::currentDateTimeUtc();if(e->deadline<=now||e->deadline>now.addSecs(300))return false;
    auto normalized=e->command;auto target=normalized["target"].toObject();const auto actor=normalized["actor"].toObject(),approver=normalized["approver"].toObject();
    if(target.contains("feedback")&&QDateTime::fromString(normalized["feedbackEvidence"].toObject()["deadline"].toString(),Qt::ISODateWithMs)<=now)return false;
    const bool managedDirect=e->managedDirect();
    const auto distinctInputAddresses=[&](QString anchor,QString feedback){
        using namespace PowerComm::App;
        const auto &bindings=m_pointSource->bindings();
        const auto a=bindings.constFind(anchor),b=bindings.constFind(feedback);
        if(a==bindings.cend()||b==bindings.cend())return false;
        const auto *aa=std::get_if<Iec104Address>(&a->address),*ba=std::get_if<Iec104Address>(&b->address);
        return aa&&ba&&aa->ioa!=ba->ioa;
    };
    if(managedDirect){
        const auto armed=QDateTime::fromString(normalized["feedbackEvidence"].toObject()["armedAt"].toString(),Qt::ISODateWithMs);
        const auto created=QDateTime::fromString(normalized["createdAt"].toString(),Qt::ISODateWithMs);
        if(armed>now||e->deadline>created.addSecs(300)||!m_pointSource
            ||!distinctInputAddresses(target["pointId"].toString(),target["feedback"].toObject()["pointId"].toString()))return false;
    }
    if(e->command["schemaVersion"]==QJsonValue(2)){
        if(!m_typedProtocolEnabled||!m_welcome->negotiatedCapabilities.contains("controlTypedDeviceV2")
            ||!m_welcome->negotiatedCapabilities.contains("controlProtocolFeedbackV1")
            ||!managedApprovedFloatSetpoint(e->command,now,managedDirect)
            ||!m_pointSource)return false;
        auto check=context(*e,m_welcome->instanceId);
        const int configuredAge=target["operation"].toObject()["maximumAgeMillis"].toInt();
        const auto fresh=[&](const QString &point){
            const auto value=m_pointSource->latest().constFind(point);
            if(value==m_pointSource->latest().cend())return false;
            const auto received=value->current.receiveTimestamp.absoluteUtc;
            const auto age=received.msecsTo(now);
            return received.isValid()&&age>=0&&age<=(configuredAge?configuredAge:30000);
        };
        if(protocolContextGeneration(check)!=e->channelGeneration||!fresh(target["pointId"].toString()))return false;
        const auto feedback=target["feedback"].toObject();
        const auto unit=target["operation"].toObject()["unit"].toString();
        const auto &project=m_configService->runtime().project();
        const auto analogOnCommandChannel=[&](const QString &pointId){
            using namespace PowerComm::App;
            const auto binding=m_pointSource->bindings().constFind(pointId);
            if(binding==m_pointSource->bindings().cend()||binding->channelId.value!=e->channelId
                ||binding->mode!=BindingMode::DataInput||!binding->enabled)return false;
            const auto *address=std::get_if<Iec104Address>(&binding->address);
            if(!address||(address->typeId!=9&&address->typeId!=11&&address->typeId!=13
                &&address->typeId!=34&&address->typeId!=35&&address->typeId!=36))return false;
            return std::any_of(project.points.cbegin(),project.points.cend(),[&](const PointDefinition &point){
                return point.id.value==pointId&&point.kind==PointKind::Measurement&&point.valueType==ValueType::Real
                    &&point.unit==unit;
            });
        };
        // First lane: same-channel observations independently bound and
        // confirmed as compatible engineering-unit analogs in the live model.
        if(!analogOnCommandChannel(target["pointId"].toString())
            ||!analogOnCommandChannel(feedback["pointId"].toString()))return false;
        check["pointId"]=feedback["pointId"];check["bindingId"]=feedback["bindingId"];
        check["sourceGeneration"]=feedback["sourceGeneration"];
        return protocolContextGeneration(check)==e->channelGeneration&&fresh(feedback["pointId"].toString());
    }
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
    if(managedDirect){
        // A TI45 direct route requires separate fresh single-point readback,
        // bound to the active input generation (not the command receipt).
        using namespace PowerComm::App;
        const auto feedback=target["feedback"].toObject();
        const auto confirmed=[&](QJsonObject query) {
            const auto pointId=query["pointId"].toString();
            const auto b=m_pointSource->bindings().constFind(pointId);
            const auto o=m_pointSource->latest().constFind(pointId);
            if(b==m_pointSource->bindings().cend()||o==m_pointSource->latest().cend()||!b->enabled||b->mode!=BindingMode::DataInput)return false;
            const auto *address=std::get_if<Iec104Address>(&b->address);
            if(!address||(address->typeId!=1&&address->typeId!=2&&address->typeId!=30))return false;
            const auto received=o->current.receiveTimestamp.absoluteUtc;
            const auto age=received.msecsTo(now);
            if(!received.isValid()||age<0||age>30000||protocolContextGeneration(query)!=e->channelGeneration)return false;
            const auto &points=m_configService->runtime().project().points;
            return std::any_of(points.cbegin(),points.cend(),[&](const PointDefinition &point){
                return point.id.value==pointId&&point.kind==PointKind::Status&&point.valueType==ValueType::Boolean;
            });
        };
        auto check=context(*e,m_welcome->instanceId);
        if(!confirmed(check))return false;
        check["pointId"]=feedback["pointId"];check["bindingId"]=feedback["bindingId"];
        check["sourceGeneration"]=feedback["sourceGeneration"];
        if(!confirmed(check))return false;
    }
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
        if(m_typedProtocolCurrent)m_typedProtocolCurrent->store(false,std::memory_order_release);
        m_typedProtocolCurrent.reset();
        if(!m_active||!m_welcome||m_protocolRequest.isEmpty()||m_protocolRequest["commandId"]!=QJsonValue(commandId))return;
        if(!persisted||!QStringList{"protocol_completed","rejected","result_unknown"}.contains(state))state="result_unknown";
        if(state=="protocol_completed"&&m_protocolAuthorizedPhases!=(m_protocolExecution&&m_protocolExecution->managedDirect()?1:2)){state="result_unknown";reason="CONTROL_PRIOR_COMPLETION_REQUIRES_QUERY";}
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
    const auto e=PowerComm::ControlWire::requestExecution(request,false,
        m_managedDirectEnabled&&m_welcome->negotiatedCapabilities.contains("controlManagedDirectV1"));
    if(!e){close();return;}
    ProtocolExecutionRequest r;r.intent={e->projectId,e->commandId,{},e->deadline,e->command};r.nodeId=e->nodeId;r.configRevision=e->configRevision;
    r.bindingId=e->bindingId;r.sourceGeneration=e->sourceGeneration;r.channelId=e->channelId;r.sessionEpoch=e->sessionEpoch;r.channelGeneration=e->channelGeneration;r.ioa=e->ioa;r.close=e->close;
    if(e->command["schemaVersion"]==QJsonValue(2)){
        const auto wire=e->command["wireValue"].toObject();r.schemaVersion=2;r.typeId=quint8(wire["typeId"].toInt());
        r.encodedValue=QByteArray::fromHex(wire["encodedHex"].toString().toLatin1());
    }
    r.managedDirect=e->managedDirect();r.directExecute=r.managedDirect;
    m_protocolRequest=request;m_protocolExecution=e;m_protocolAuthorizedPhases=0;
    std::function<bool()> fence;
    if(r.schemaVersion==2||r.managedDirect){
        m_typedProtocolCurrent=std::make_shared<std::atomic_bool>(true);
        fence=[current=m_typedProtocolCurrent]{return current->load(std::memory_order_acquire);};
    }
    if(!m_protocolExecutor->submit(std::move(r),std::move(fence)))close();
}
QFuture<ProtocolExecutionGrant> ManagedScadaTlsClient::authorizeProtocolControl(const ProtocolExecutionRequest &r,ProtocolControlExecutor::Phase phase,const QByteArray &digest){
    auto promise=std::make_shared<QPromise<ProtocolExecutionGrant>>();promise->start();auto future=promise->future();
    if(m_protocolPromise||!m_protocolExecution||r.sessionEpoch!=m_protocolExecution->sessionEpoch||digest!=m_protocolExecution->digest()||!protocolRequestAllowed(m_protocolRequest)){
        promise->addResult({});promise->finish();return future;}
#if defined(POWERCOMM_APP_IEC104_DIRECT_EXECUTE_V1)
    if(r.managedDirect&&(phase!=ProtocolControlExecutor::Phase::DirectExecute||m_protocolAuthorizedPhases!=0)){
        promise->addResult({});promise->finish();return future;
    }
#endif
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
        auto phase=check["phase"]==QJsonValue("select")?ProtocolControlExecutor::Phase::Select:ProtocolControlExecutor::Phase::Execute;
#if defined(POWERCOMM_APP_IEC104_DIRECT_EXECUTE_V1)
        if(m_protocolExecution->managedDirect()&&phase==ProtocolControlExecutor::Phase::Execute)
            phase=ProtocolControlExecutor::Phase::DirectExecute;
#endif
        grant={m_protocolExecution->digest(),phase,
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
    if(m_typedProtocolCurrent)m_typedProtocolCurrent->store(false,std::memory_order_release);
    m_typedProtocolCurrent.reset();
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
