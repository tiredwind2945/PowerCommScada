#include "protocolcontrolexecutor.h"
#include <powercomm/controlwire/ProtocolAuthorization.h>
#include <powercomm/controlwire/ProtocolCommand.h>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QHostAddress>
#include <QPromise>
#include <powercomm/controlwire/ProtocolRecovery.h>
namespace PowerCommForwarder::Scada {
using namespace Infrastructure;
using namespace PowerComm::App;
#ifndef POWERCOMM_APP_TYPED_CONTROL_V2
#error "Typed control requires POWERCOMM_APP_TYPED_CONTROL_V2"
#endif
namespace {
QString stateName(ProtocolControlState state){
    switch(state){case ProtocolControlState::SelectIntent:return "select_intent";case ProtocolControlState::Selected:return "selected";
    case ProtocolControlState::ExecuteIntent:return "execute_intent";case ProtocolControlState::ProtocolCompleted:return "protocol_completed";
    case ProtocolControlState::Rejected:return "rejected";case ProtocolControlState::ResultUnknown:return "result_unknown";}return "result_unknown";
}
bool identifier(const QString &s){static const QRegularExpression re("\\A[A-Za-z0-9][A-Za-z0-9_.:-]{0,63}\\z");return re.match(s).hasMatch();}
}
struct ProtocolControlExecutor::Worker:QObject {std::unique_ptr<ProtocolControlRepository> repository;};
ProtocolControlExecutor::ProtocolControlExecutor(ProjectRuntime *runtime,QString journal,Authorizer authorize,FinalGuard guard,bool enabled,QObject *parent)
    :QObject(parent),m_runtime(runtime),m_journal(std::move(journal)),m_authorize(std::move(authorize)),m_guard(std::move(guard)),m_enabled(enabled){
    m_timer.setInterval(50);connect(&m_timer,&QTimer::timeout,this,&ProtocolControlExecutor::check);
    if(runtime)connect(runtime->channelManager(),&ChannelManager::requestCompleted,this,&ProtocolControlExecutor::outcome);
}
ProtocolControlExecutor::~ProtocolControlExecutor(){stop();}
bool ProtocolControlExecutor::setJournalContext(QString project,QString revision){
    if(QThread::currentThread()!=thread()||m_started||!identifier(project)||!identifier(revision))return false;
    m_journalProject=std::move(project);m_journalRevision=std::move(revision);return true;
}
bool ProtocolControlExecutor::start(){
    if(QThread::currentThread()!=thread()||m_started||!m_enabled||!m_runtime||m_runtime->thread()!=thread()||!m_authorize||!m_guard)return false;
    m_started=true;m_worker=new Worker;m_worker->moveToThread(&m_thread);
    connect(&m_thread,&QThread::finished,m_worker,&QObject::deleteLater);m_thread.start();
    QJsonObject channels;
    for(const auto &channel:m_runtime->project().channels)if(channel.protocol==ProtocolKind::Iec104&&channel.role==ChannelRole::Client){
        const auto &config=std::get<Iec104ClientConfig>(channel.config);QHostAddress ip(config.remoteAddress);if(ip.isNull())continue;
        bool ipv4=false;const auto v4=ip.toIPv4Address(&ipv4);if(ipv4)ip=QHostAddress(v4);
        channels[channel.id.value]=QJsonObject{{"canonicalIp",ip.toString()},{"port",int(config.port)},{"commonAddress",int(config.commonAddress)}};
    }
    const QJsonObject legacyContext{{"projectId",m_journalProject},{"configRevision",m_journalRevision},{"channels",channels}};
    const auto serial=++m_serial;QPointer<ProtocolControlExecutor> self(this);auto worker=m_worker;const auto path=m_journal;
    QMetaObject::invokeMethod(worker,[self,worker,path,serial,legacyContext]{
        bool okay=false;try{worker->repository=std::make_unique<ProtocolControlRepository>(path);okay=worker->repository->initializeAndRecover(legacyContext);}catch(...){okay=false;}
        if(self)QMetaObject::invokeMethod(self,[self,okay,serial]{if(!self||self->m_serial!=serial||!self->m_started)return;self->m_healthy=okay;if(okay)self->m_timer.start();emit self->ready(okay);},Qt::QueuedConnection);
    },Qt::QueuedConnection);return true;
}
void ProtocolControlExecutor::stop(){
    if(QThread::currentThread()!=thread()||!m_started)return;
    m_timer.stop();m_started=false;m_healthy=false;++m_serial;m_transportFence={};
    if(m_watcher){m_watcher->disconnect(this);m_watcher->deleteLater();m_watcher=nullptr;}
    // Worker never waits for this thread. Draining only finishes persistence; no new sends.
    QMetaObject::invokeMethod(m_worker,[worker=m_worker]{worker->repository.reset();},Qt::BlockingQueuedConnection);
    m_thread.quit();m_thread.wait();m_worker=nullptr;
    if(m_active){m_active=false;emit finished(m_request.intent.commandId,"result_unknown","CONTROL_EXECUTOR_STOPPED",false);}
    m_storageBusy=false;
}
bool ProtocolControlExecutor::current() const {
    if(!m_started||!m_healthy||!m_runtime||m_request.intent.deadline<=QDateTime::currentDateTimeUtc())return false;
    const auto stats=m_runtime->channelManager()->statistics({m_request.channelId});
    return stats&&stats.value().state==ChannelState::Running&&stats.value().generation==m_request.channelGeneration;
}
bool ProtocolControlExecutor::submit(ProtocolExecutionRequest request,std::function<bool()> transportFence){
    if(QThread::currentThread()!=thread())return false;
    if(!m_started||!m_healthy||m_active||!m_runtime){++m_rejected;return false;}
    bool generationOkay=false;const auto generation=request.sourceGeneration.toULongLong(&generationOkay);
    if(!identifier(request.intent.projectId)||!identifier(request.intent.commandId)||!identifier(request.nodeId)||!identifier(request.channelId)
        ||!identifier(request.configRevision)||!identifier(request.bindingId)||!generationOkay||!generation||QString::number(generation)!=request.sourceGeneration
        ||!request.sessionEpoch||!request.channelGeneration||request.ioa>0xffffff||request.intent.command.isEmpty()
        ||!request.intent.deadline.isValid()||request.intent.deadline<=QDateTime::currentDateTimeUtc()
        ||request.intent.deadline>QDateTime::currentDateTimeUtc().addSecs(300)){++m_rejected;return false;}
    const QJsonValue mode=request.intent.command.value("target").toObject().value("protocolControl").toObject().value("selectBeforeExecute");
    const bool classifiedManaged=PowerComm::ControlWire::managedDirectCommand(request.intent.command);
    if(request.directExecute!=(mode.isBool()&&!mode.toBool())||request.managedDirect!=classifiedManaged
        ||(request.directExecute&&(!transportFence||(!request.managedDirect&&!PowerComm::ControlWire::localDirectCommand(request.intent.command))))){
        ++m_rejected;return false;
    }
#if !defined(POWERCOMM_APP_IEC104_DIRECT_EXECUTE_V1)
    if(request.directExecute){++m_rejected;return false;}
#endif
    if(request.schemaVersion==2){
        const auto wire=request.intent.command["wireValue"].toObject();
        const auto protocol=request.intent.command["target"].toObject()["protocolControl"].toObject();
        if(request.intent.command["schemaVersion"]!=QJsonValue(2)||request.close
            ||!PowerComm::ControlWire::validTypedWireValue(wire,protocol)||wire["typeId"].toInt()!=request.typeId
            ||QByteArray::fromHex(wire["encodedHex"].toString().toLatin1())!=request.encodedValue){++m_rejected;return false;}
    }else if(request.schemaVersion!=1||request.typeId!=45||!request.encodedValue.isEmpty()
        ||request.intent.command["schemaVersion"]==QJsonValue(2)){++m_rejected;return false;}
    const ChannelDefinition *channel=nullptr;
    for(const auto &c:m_runtime->project().channels)if(c.id.value==request.channelId)channel=&c;
    if(!channel||channel->protocol!=ProtocolKind::Iec104||channel->role!=ChannelRole::Client){++m_rejected;return false;}
    const auto &settings=std::get<Iec104ClientConfig>(channel->config);const auto ca=settings.commonAddress;
    const PowerComm::ControlWire::Execution execution{request.intent.projectId,request.intent.commandId,request.nodeId,request.channelId,
        request.configRevision,request.bindingId,request.sourceGeneration,request.sessionEpoch,request.channelGeneration,
        int(ca),int(request.ioa),request.close,request.intent.deadline,request.intent.command};
    const auto digest=execution.digest();if(digest.isEmpty()){++m_rejected;return false;}
    QHostAddress remote(settings.remoteAddress);if(remote.isNull()||(request.directExecute&&!request.managedDirect&&!remote.isLoopback())){++m_rejected;return false;}
    bool ipv4=false;const auto v4=remote.toIPv4Address(&ipv4);if(ipv4)remote=QHostAddress(v4);
    request.intent.endpointKey=PowerComm::ControlWire::protocolEndpointKey(remote.toString(),settings.port,ca,request.ioa);
    const auto equipment=request.intent.command["target"].toObject()["equipmentId"].toString();
    // Production requests always have validated equipment; low-level executor
    // callers without one remain isolated to the command's physical endpoint.
    request.intent.equipmentKey=PowerComm::ControlWire::protocolEquipmentKey(request.intent.projectId,equipment.isEmpty()?execution.targetKey():equipment);
    request.intent.targetKey=execution.targetKey();request.intent.command=execution.routedCommand();
    m_request=std::move(request);m_digest=digest;
    if(!current()){++m_rejected;return false;}
    m_transportFence=std::move(transportFence);
    ++m_serial;m_active=true;m_finishing=false;m_abort.clear();m_record.reset();m_requestId={};m_authorizationDeadline={};
    storage([intent=m_request.intent,direct=m_request.directExecute](auto &repo){
        return direct?repo.beginDirectExecute(intent):repo.beginSelect(intent);
    },[this](Result r){
        if(r.outcome==ProtocolJournalOutcome::Existing&&r.record){complete(stateName(r.record->state),r.record->reason,true);return;}
        if(!r.dispatchAllowed){complete("rejected",r.outcome==ProtocolJournalOutcome::Conflict?"CONTROL_COMMAND_CONFLICT":"CONTROL_STORAGE_UNAVAILABLE",false);return;}
#if defined(POWERCOMM_APP_IEC104_DIRECT_EXECUTE_V1)
        requestAuthorization(m_request.directExecute?Phase::DirectExecute:Phase::Select);
#else
        requestAuthorization(Phase::Select);
#endif
    });return true;
}
QFuture<ProtocolJournalResult> ProtocolControlExecutor::queryJournal(QString project,QString command){
    auto promise=std::make_shared<QPromise<ProtocolJournalResult>>();promise->start();auto future=promise->future();
    if(QThread::currentThread()!=thread()||!m_started||!m_healthy||!m_worker){promise->addResult({});promise->finish();return future;}
    auto worker=m_worker;QMetaObject::invokeMethod(worker,[worker,promise,project=std::move(project),command=std::move(command)]{
        ProtocolJournalResult r;try{if(worker->repository)r=worker->repository->find(project,command);}catch(...){r={};}
        promise->addResult(r);promise->finish();
    },Qt::QueuedConnection);return future;
}
QFuture<ProtocolJournalResult> ProtocolControlExecutor::releaseJournal(QJsonObject request,QDateTime grantUntil,std::shared_ptr<std::atomic_bool> currentToken){
    auto promise=std::make_shared<QPromise<ProtocolJournalResult>>();promise->start();auto future=promise->future();
    if(QThread::currentThread()!=thread()||!m_started||!m_healthy||!m_worker||m_active||m_storageBusy||!currentToken||!currentToken->load()){
        promise->addResult({});promise->finish();return future;}
    auto worker=m_worker;QMetaObject::invokeMethod(worker,[worker,promise,request=std::move(request),grantUntil,currentToken]{
        ProtocolJournalResult r;try{if(worker->repository)r=worker->repository->release(request["projectId"].toString(),request["commandId"].toString(),
            request["expectedJournalVersion"].toString().toULongLong(),request["expectedJournalSha256"].toString().toLatin1(),request["releaseId"].toString(),
            request["reviewVersion"].toString().toULongLong(),request["releaseSha256"].toString(),grantUntil,[currentToken]{return currentToken->load();});}catch(...){r={};}
        promise->addResult(r);promise->finish();
    },Qt::QueuedConnection);return future;
}
void ProtocolControlExecutor::storage(std::function<Result(ProtocolControlRepository &)> work,std::function<void(Result)> done){
    m_storageBusy=true;const auto serial=m_serial;auto worker=m_worker;QPointer<ProtocolControlExecutor> self(this);
    QMetaObject::invokeMethod(worker,[worker,self,serial,work=std::move(work),done=std::move(done)]()mutable{
        Result r;try{if(worker->repository)r=work(*worker->repository);}catch(...){r={};}
        if(self)QMetaObject::invokeMethod(self,[self,serial,r,done=std::move(done)]()mutable{
            if(!self||!self->m_started||self->m_serial!=serial)return;
            self->m_storageBusy=false;if(r.record)self->m_record=r.record;
            if(r.outcome==ProtocolJournalOutcome::Unavailable){self->m_healthy=false;self->complete("result_unknown","CONTROL_STORAGE_UNAVAILABLE",false);return;}
            if(r.outcome==ProtocolJournalOutcome::Existing&&r.record){done(r);return;}
            if(!self->m_abort.isEmpty()&&!self->m_finishing){const auto reason=self->m_abort;self->m_abort.clear();self->fail(reason);return;}
            done(r);
        },Qt::QueuedConnection);
    },Qt::QueuedConnection);
}
void ProtocolControlExecutor::requestAuthorization(Phase phase){
    if(!current()){fail("CONTROL_SOURCE_OR_DEADLINE_CHANGED");return;}
    m_phase=phase;m_requestId={};m_authorizationDeadline=QDateTime::currentDateTimeUtc().addMSecs(1500);
    auto watcher=new QFutureWatcher<ProtocolExecutionGrant>(this);m_watcher=watcher;const auto serial=m_serial;
    connect(watcher,&QFutureWatcher<ProtocolExecutionGrant>::finished,this,[this,watcher,serial,phase]{
        if(m_watcher!=watcher||!m_active||m_serial!=serial){watcher->deleteLater();return;}
        m_watcher=nullptr;watcher->deleteLater();
        if(QDateTime::currentDateTimeUtc()>=m_authorizationDeadline){m_authorizationDeadline={};fail("CONTROL_AUTHORIZATION_TIMEOUT");return;}
        m_authorizationDeadline={};
        try{if(watcher->future().isCanceled()||watcher->future().resultCount()!=1){fail("CONTROL_AUTHORIZATION_REJECTED");return;}send(phase,watcher->result());}
        catch(...){fail("CONTROL_AUTHORIZATION_REJECTED");}
    });
    try{watcher->setFuture(m_authorize(m_request,phase,m_digest));}catch(...){m_watcher=nullptr;watcher->deleteLater();fail("CONTROL_AUTHORIZATION_REJECTED");}
}
void ProtocolControlExecutor::send(Phase phase,ProtocolExecutionGrant grant){
    const auto now=QDateTime::currentDateTimeUtc();
    if(!current()||grant.digest!=m_digest||grant.phase!=phase||grant.sessionEpoch!=m_request.sessionEpoch||!grant.until.isValid()
        ||grant.until<=now||grant.until>now.addSecs(2)||grant.until>m_request.intent.deadline){fail("CONTROL_AUTHORIZATION_REJECTED");return;}
    Iec104ControlRequest command;command.commandId=m_request.intent.commandId;command.ioa=m_request.ioa;command.close=m_request.close;
    command.schemaVersion=m_request.schemaVersion;command.typeId=m_request.typeId;command.encodedValue=m_request.encodedValue;
    command.phase=phase;command.expectedGeneration=m_request.channelGeneration;command.deadlineUtc=m_request.intent.deadline;
    if(phase==Phase::Execute)command.selectionRequestId={m_record->selectionRequestId};
    QPointer<ProtocolControlExecutor> self(this);const auto serial=m_serial;
    auto authorize=[self,serial,grant](const auto &){
        if(!self||!self->m_active||self->m_serial!=serial||!self->current()||grant.until<=QDateTime::currentDateTimeUtc())return false;
        try{return self->m_guard&&self->m_guard(self->m_request,grant);}catch(...){return false;}
    };
#if defined(POWERCOMM_APP_IEC104_CHECKED_SERVER_SETUP_V1)
    const auto channel=ChannelId{m_request.channelId};
    auto submitted=m_transportFence
        ?m_runtime->controlWithTransportFence(channel,command,authorize,[fence=m_transportFence,until=grant.until]{
            return QDateTime::currentDateTimeUtc()<until&&fence();
        })
        :m_runtime->control(channel,command,authorize);
#else
    if(m_transportFence){fail("CONTROL_TRANSPORT_FENCE_UNSUPPORTED");return;}
    auto submitted=m_runtime->control({m_request.channelId},command,authorize);
#endif
    if(!submitted){fail("CONTROL_PROTOCOL_NOT_SUBMITTED");return;}m_requestId=submitted.value();
}
void ProtocolControlExecutor::outcome(const RequestOutcome &result){
    if(!m_active||m_finishing||m_storageBusy||!m_requestId.value||result.id!=m_requestId)return;
    if(!result.control||result.channelId.value!=m_request.channelId||result.generation!=m_request.channelGeneration
        ||result.control->schemaVersion!=m_request.schemaVersion||result.control->typeId!=m_request.typeId
        ||result.control->encodedValue!=m_request.encodedValue||result.control->commandId!=m_request.intent.commandId||result.control->phase!=m_phase
        ||result.control->ioa!=m_request.ioa||result.control->close!=m_request.close||result.control->deadlineUtc!=m_request.intent.deadline
        ||result.control->expectedGeneration!=m_request.channelGeneration
        ||(m_phase==Phase::Select&&(result.control->selectionRequestId.value||result.effect!=EffectCertainty::NotApplied))
        ||(m_request.directExecute&&result.control->selectionRequestId.value)
        ||(m_phase==Phase::Execute&&result.control->selectionRequestId.value!=m_record->selectionRequestId)) {fail("CONTROL_RECEIPT_MISMATCH");return;}
    if(!current()){fail("CONTROL_SOURCE_OR_DEADLINE_CHANGED");return;}
    if(result.disposition!=RequestDisposition::Succeeded||result.evidence!=CompletionEvidence::ProtocolConfirmed){fail("CONTROL_PROTOCOL_UNCONFIRMED");return;}
    const auto i=m_request.intent;const auto version=m_record->version;
    if(m_phase==Phase::Select){
        storage([i,version,id=result.id.value](auto &repo){return repo.selected(i.projectId,i.commandId,version,id);},[this,i](Result r){
            if(r.outcome!=ProtocolJournalOutcome::Applied){fail("CONTROL_JOURNAL_CONFLICT");return;}
            storage([i,version=r.record->version](auto &repo){return repo.beginExecute(i.projectId,i.commandId,version);},[this](Result next){
                if(!next.dispatchAllowed){fail("CONTROL_JOURNAL_CONFLICT");return;}requestAuthorization(Phase::Execute);
            });
        });
    }else{
        m_finishing=true;
        storage([i,version](auto &repo){return repo.finish(i.projectId,i.commandId,version,ProtocolControlState::ProtocolCompleted,"CONTROL_PROTOCOL_CONFIRMED");},[this](Result r){
            if(r.outcome!=ProtocolJournalOutcome::Applied){m_healthy=false;complete("result_unknown","CONTROL_JOURNAL_CONFLICT",false);return;}
            complete("protocol_completed",r.record->reason,true);
        });
    }
}
void ProtocolControlExecutor::fail(QString reason){
    if(!m_active||m_finishing)return;
    if(m_storageBusy){m_abort=std::move(reason);return;}
    if(m_watcher){m_watcher->disconnect(this);m_watcher->deleteLater();m_watcher=nullptr;}m_authorizationDeadline={};m_requestId={};
    if(!m_record){complete("result_unknown",std::move(reason),false);return;}
    m_finishing=true;const auto i=m_request.intent;const auto version=m_record->version;
    const auto terminal=m_record->state==ProtocolControlState::ExecuteIntent?ProtocolControlState::ResultUnknown:ProtocolControlState::Rejected;
    storage([i,version,terminal,reason](auto &repo){return repo.finish(i.projectId,i.commandId,version,terminal,reason);},[this,terminal,reason](Result r){
        if(r.outcome!=ProtocolJournalOutcome::Applied){m_healthy=false;complete("result_unknown","CONTROL_JOURNAL_CONFLICT",false);return;}
        complete(stateName(terminal),reason,true);
    });
}
void ProtocolControlExecutor::complete(QString state,QString reason,bool persisted){
    m_active=false;m_finishing=false;m_transportFence={};m_authorizationDeadline={};m_requestId={};
    emit finished(m_request.intent.commandId,std::move(state),std::move(reason),persisted);
}
void ProtocolControlExecutor::check(){
    if(!m_active||m_finishing)return;
    if(!current())fail("CONTROL_SOURCE_OR_DEADLINE_CHANGED");
    else if(m_authorizationDeadline.isValid()&&QDateTime::currentDateTimeUtc()>=m_authorizationDeadline)fail("CONTROL_AUTHORIZATION_TIMEOUT");
}
}
