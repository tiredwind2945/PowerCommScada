#include "powercommscada/app/LocalForwardDownlink.h"
#include "integration/scada/protocolcontrolexecutor.h"
#include "integration/scada/managedpointsource.h"

#include <powercomm/controlwire/ProtocolCommand.h>
#include <QHostAddress>
#include <QThread>
#include <QTimer>
#include <QUuid>
#include <cmath>
#include <algorithm>
#include <limits>
#include <utility>

namespace powercommscada::app {
using namespace powercommscada::control;
using namespace PowerCommForwarder::Scada;
using namespace PowerComm::App;
namespace rt=powercommscada::realtime;

namespace {
using Context=LocalForwardDownlink::LiveContext;
bool sameContext(const Context &a,const Context &b){
    return a.configRevision==b.configRevision&&a.sourceGeneration==b.sourceGeneration
        &&a.streamEpoch==b.streamEpoch&&a.acquisitionDigest==b.acquisitionDigest
        &&a.routeGeneration==b.routeGeneration&&a.executionGeneration==b.executionGeneration;
}
std::optional<quint64> channelEpoch(ProjectRuntime &runtime,const ControlTarget &target){
    if(!target.protocolControl)return {};
    const auto &protocol=*target.protocolControl;
    for(const auto &channel:runtime.project().channels){
        if(channel.id.value!=protocol.channelId)continue;
        const auto *config=std::get_if<Iec104ClientConfig>(&channel.config);
        // This composition is not a deployable field endpoint. Do not let
        // route data or DNS labels expand the allowed runtime boundary.
        if(!config||!channel.enabled||channel.role!=ChannelRole::Client
            ||!QHostAddress(config->remoteAddress).isLoopback()||config->commonAddress!=protocol.commonAddress)
            return {};
        const auto stats=runtime.channelManager()->statistics(channel.id);
        if(!stats||stats.value().state!=ChannelState::Running||!stats.value().generation)return {};
        return stats.value().generation;
    }
    return {};
}
}
struct LocalForwardDownlink::Impl{
    ProjectRuntime &runtime;
    IControlRepository &journal;
    ControlService &service;
    ContextProvider current;
    Receipt receipt;
    TransportGuard transportGuard;
    ManagedPointSource observations;
    ProtocolControlExecutor executor;
    QTimer feedbackCheck;
    QString stream,sourceGeneration;
    quint64 epoch=0;
    bool enabled=false;
    Policy policy;
    QString project,revision;
    struct Pending{
        ControlCommand intent;
        Context context;
        quint64 channelGeneration=0;
        QByteArray digest;
        std::function<bool()> transportFence;
    };
    std::optional<Pending> operation;

    Impl(ProjectRuntime &r,IControlRepository &j,ControlService &s,QString nodeJournal,
         ContextProvider c,Receipt cb,bool armed,Policy policy,TransportGuard guard)
        :runtime(r),journal(j),service(s),current(std::move(c)),receipt(std::move(cb)),transportGuard(std::move(guard)),
         executor(&r,std::move(nodeJournal),
            [this](const auto &request,auto phase,const auto &digest){
                const auto now=QDateTime::currentDateTimeUtc();
                ProtocolExecutionGrant grant;
                if(authorized(request,digest,now))
                    grant={digest,phase,request.sessionEpoch,std::min(now.addSecs(1),request.intent.deadline)};
                return QtFuture::makeReadyValueFuture(grant);
            },[this](const auto &request,const auto &grant){
                return authorized(request,grant.digest,QDateTime::currentDateTimeUtc());
            },armed),enabled(armed),policy(policy) {}
    std::optional<Context> context(const ControlCommand &c){
        try{
            auto ctx=current?current(c):std::nullopt;
            if(ctx&&ctx->routeGeneration&&ctx->executionGeneration==c.executionGeneration
                &&ctx->configRevision==c.target.configRevision
                &&ctx->sourceGeneration==c.target.sourceGeneration
                &&ctx->streamEpoch==stream
                &&PowerComm::ControlWire::hash(QString::fromLatin1(ctx->acquisitionDigest)))return ctx;
        }catch(...){}
        return {};
    }
    bool durable(const Pending &p,const QDateTime &now){
        const auto &intent=p.intent;
        const auto found=journal.findCommand(intent.projectId,intent.commandId);
        if(!found||!found.value())return false;
        const auto &c=*found.value();
        if(c.archived||c.status!=ControlStatus::Sent||intent.rowVersion==std::numeric_limits<quint64>::max()
            ||c.rowVersion!=intent.rowVersion+1||c.executionGeneration!=intent.executionGeneration
            ||c.approver.actorId!=intent.approver.actorId||c.approver.sessionId!=intent.approver.sessionId
            ||c.approver.authzVersion!=intent.approver.authzVersion||c.approvedAtUtc!=intent.approvedAtUtc
            ||!sameControlCommandIdentity(intent,c)||c.deadlineUtc<=now
            ||!service.executionBlockReason(c,now).isEmpty())return false;
        const auto live=context(c);
        const auto gen=channelEpoch(runtime,c.target);
        return live&&sameContext(*live,p.context)&&gen&&*gen==p.channelGeneration;
    }
    bool transportAllows(const Pending &pending) const {
        if (policy != Policy::LoopbackRelay) return true;
        try { return pending.transportFence && pending.transportFence(); } catch (...) { return false; }
    }
    bool authorized(const ProtocolExecutionRequest &request,const QByteArray &digest,const QDateTime &now){
        if(runtime.thread()!=QThread::currentThread())return false;
        if(!operation||operation->intent.commandId!=request.intent.commandId
            ||operation->intent.projectId!=request.intent.projectId
            ||operation->intent.executionGeneration!=request.sessionEpoch
            ||operation->channelGeneration!=request.channelGeneration)return false;
        if(digest.size()!=32||operation->digest!=digest)return false;
        return durable(*operation,now)&&transportAllows(*operation);
    }
};
LocalForwardDownlink::LocalForwardDownlink(ProjectRuntime &r,IControlRepository &j,ControlService &s,QString nodeJournal,
    ContextProvider provider,Receipt sink,bool enabled,Policy policy,TransportGuard guard)
    :d(std::make_unique<Impl>(r,j,s,std::move(nodeJournal),std::move(provider),std::move(sink),enabled,policy,std::move(guard))){
    connect(&d->observations,&ManagedPointSource::invalidated,this,[this]{
        d->stream=QUuid::createUuid().toString(QUuid::WithoutBraces);
    });
    const auto checkFeedback=[this](const PointStoreEvent *event){
        const auto pending=d->journal.pendingFeedback(d->project);
        if(!pending)return;
        const auto now=QDateTime::currentDateTimeUtc();
        for(const auto &c:pending.value()){
            if(!c.target.feedback||!c.feedbackEvidence||c.status!=ControlStatus::Sent)continue;
            if(!event){
                d->service.observeFeedback(c.projectId,c.commandId,nullptr,now);
                continue;
            }
            if(event->current.pointId.value!=c.target.feedback->pointId)continue;
            auto feedback=c.target;
            feedback.pointId=c.target.feedback->pointId;feedback.targetBindingId=c.target.feedback->bindingId;
            feedback.sourceGeneration=c.target.feedback->sourceGeneration;
            const auto last=d->observations.latest().constFind(feedback.pointId);
            if(last==d->observations.latest().cend()||last->sequence!=event->sequence)continue;
            const auto state=runtimeState(c.projectId,feedback);
            if(!state||!state->observation){
                d->service.observeFeedback(c.projectId,c.commandId,nullptr,now,true);
                continue;
            }
            rt::PointPartitionBatch batch;
            batch.identity={c.projectId,c.target.nodeId,"local-loopback",c.target.configRevision,d->stream};
            batch.sessionEpoch=d->epoch;
            batch.updates={{event->sequence,*state->observation}};
            d->service.observeFeedback(c.projectId,c.commandId,&batch,now);
        }
    };
    connect(&d->observations,&ManagedPointSource::projectedObserved,this,[checkFeedback](const auto &event){
        if(event.hasUpdate())checkFeedback(&event.event());
    },Qt::QueuedConnection);
    d->feedbackCheck.setInterval(100);
    connect(&d->feedbackCheck,&QTimer::timeout,this,[checkFeedback]{checkFeedback(nullptr);});
    connect(&d->executor,&ProtocolControlExecutor::finished,this,[this](const QString &id,const QString &state,
        const QString &,bool persisted){
        if(!d->operation||d->operation->intent.commandId!=id)return;
        const auto p=std::exchange(d->operation,std::nullopt).value();
        const auto now=QDateTime::currentDateTimeUtc();
        const auto status=persisted&&state=="protocol_completed"&&d->durable(p,now)
            ?ControlStatus::ProtocolCompleted: persisted&&state=="rejected"
            ?ControlStatus::Rejected:ControlStatus::ResultUnknown;
        try{if(d->receipt)d->receipt(p.intent,status);}catch(...){}
        // When the upstream has disappeared, never lose a durable terminal
        // result or reopen a command already fenced as unknown on disconnect.
        d->service.receipt(p.intent.projectId,id,p.intent.executionGeneration,status,
            status==ControlStatus::ResultUnknown?QStringLiteral("COMMAND_RESULT_UNKNOWN"):QString{},
            QDateTime::currentDateTimeUtc());
    });
}
LocalForwardDownlink::~LocalForwardDownlink(){stop();}
bool LocalForwardDownlink::start(QStringView project,QStringView revision,QStringView suppliedGeneration,quint64 epoch){
    bool valid=false;const auto gen=suppliedGeneration.toULongLong(&valid);
    if(!d->enabled||thread()!=QThread::currentThread()||d->runtime.thread()!=thread()||!epoch
        ||!valid||!gen||QString::number(gen)!=suppliedGeneration
        ||!d->executor.setJournalContext(project.toString(),revision.toString()))return false;
    d->project=project.toString();d->revision=revision.toString();d->sourceGeneration=suppliedGeneration.toString();
    d->epoch=epoch;d->stream=QUuid::createUuid().toString(QUuid::WithoutBraces);
    if(!d->observations.attach(&d->runtime)||!d->observations.canStream()||!d->executor.start()){
        d->observations.detach();return false;
    }
    d->feedbackCheck.start();
    return true;
}
std::optional<ControlRuntimeState> LocalForwardDownlink::runtimeState(QStringView project,const ControlTarget &target) const{
    if(thread()!=QThread::currentThread()||!ready()||project!=d->project||target.configRevision!=d->revision
        ||target.sourceGeneration!=d->sourceGeneration||!d->observations.canStream())return {};
    const auto binding=d->observations.bindings().constFind(target.pointId);
    const auto event=d->observations.latest().constFind(target.pointId);
    const auto gen=channelEpoch(d->runtime,target);
    if(binding==d->observations.bindings().cend()||event==d->observations.latest().cend()||!gen
        ||binding->id.value!=target.targetBindingId||event->propagation.originBindingId!=binding->id
        ||event->propagation.originChannelId!=binding->channelId||event->propagation.originGeneration!=*gen
        ||binding->channelId.value!=target.protocolControl->channelId)return {};
    const auto &value=event->current;
    const auto observed=value.receiveTimestamp.absoluteUtc;
    const auto age=observed.msecsTo(QDateTime::currentDateTimeUtc());
    if(!observed.isValid()||age<0||age>30000||value.quality.validity!=Validity::Good||value.quality.oldData
        ||value.quality.failure||value.quality.blocked||value.quality.test||value.quality.substituted
        ||value.quality.overflow)return {};
    if(const auto *number=std::get_if<double>(&value.value);number&&!std::isfinite(*number))return {};
    rt::PointState state;
    state.pointId=target.pointId;state.bindingId=target.targetBindingId;state.sourceGeneration=d->sourceGeneration.toULongLong();
    std::visit([&](auto scalar){state.value=scalar;},value.value);
    state.quality.validity=rt::Validity::Good;state.quality.freshness=rt::Freshness::Fresh;
    state.receivedTime={observed.toSecsSinceEpoch(),quint32(observed.time().msec())*1000000};
    ControlRuntimeState result;
    result.configRevision=d->revision;result.sourceGeneration=d->sourceGeneration;result.sessionEpoch=d->epoch;
    result.nodeOnline=result.current=result.goodQuality=result.supportsProtocol=result.supportsProtocolFeedback=true;
    result.supportsForwardFloatSetpoint=true;
    result.observation=state;result.streamId=d->stream;
    return result;
}
bool LocalForwardDownlink::ready() const{return d->executor.healthy();}
void LocalForwardDownlink::stop(){
    d->feedbackCheck.stop();
    d->observations.detach();
    d->executor.stop();
    if(d->operation){
        const auto c=std::exchange(d->operation,std::nullopt)->intent;
        d->service.receipt(c.projectId,c.commandId,c.executionGeneration,
            ControlStatus::ResultUnknown,"COMMAND_RESULT_UNKNOWN",QDateTime::currentDateTimeUtc());
    }
}
ControlDispatchOutcome LocalForwardDownlink::enqueue(const ControlCommand &c){
    if(thread()!=QThread::currentThread()||!ready()||d->executor.busy()||d->operation
        ||c.projectId!=d->project||c.target.configRevision!=d->revision||!c.idempotencyKey.startsWith("f.")
        ||!validateControlCommand(c)||c.archived||c.status!=ControlStatus::Dispatching
        ||(d->policy==Policy::IndependentlyApproved
            ? (!c.target.approvalRequired||c.approver.actorId.isEmpty())
            : (c.target.approvalRequired||!c.approver.actorId.isEmpty()))
        ||!c.target.protocolControl||c.target.executionMode!="protocol")return ControlDispatchOutcome::NotSent;
    const auto live=d->context(c);
    const auto gen=channelEpoch(d->runtime,c.target);
    if(!live||!gen)return ControlDispatchOutcome::NotSent;
    const auto &target=c.target;const auto &p=*target.protocolControl;
    if(!p.selectBeforeExecute&&d->policy!=Policy::LoopbackRelay)return ControlDispatchOutcome::NotSent;
#if !defined(POWERCOMM_APP_IEC104_DIRECT_EXECUTE_V1)
    if(!p.selectBeforeExecute)return ControlDispatchOutcome::NotSent;
#endif
    ProtocolExecutionRequest request;request.directExecute=!p.selectBeforeExecute;
    request.intent.projectId=c.projectId;request.intent.commandId=c.commandId;
    request.intent.deadline=c.deadlineUtc;request.intent.command=controlCommandToJson(c);
    request.nodeId=target.nodeId;request.configRevision=target.configRevision;request.bindingId=target.targetBindingId;
    request.sourceGeneration=target.sourceGeneration;request.channelId=p.channelId;
    request.sessionEpoch=c.executionGeneration;request.channelGeneration=*gen;
    request.ioa=quint32(p.ioa);request.close=p.close;
    if(target.operation){
        if(target.action!=ControlAction::Setpoint||!p.encoding||p.encoding->typeId!=50)return ControlDispatchOutcome::NotSent;
        const auto wire=encodeControlWireValue(*p.encoding,*target.operation,c.parameter.value);
        if(!wire)return ControlDispatchOutcome::NotSent;
        request.schemaVersion=2;request.typeId=50;request.close=false;request.encodedValue=wire->encodedValue;
    }else if(target.action!=ControlAction::Open&&target.action!=ControlAction::Close)return ControlDispatchOutcome::NotSent;

    const PowerComm::ControlWire::Execution identity{c.projectId,c.commandId,target.nodeId,p.channelId,
        target.configRevision,target.targetBindingId,target.sourceGeneration,c.executionGeneration,*gen,
        p.commonAddress,p.ioa,request.close,c.deadlineUtc,request.intent.command};
    const auto digest=identity.digest();
    if(digest.isEmpty())return ControlDispatchOutcome::NotSent;
    std::function<bool()> fence;
    if(d->policy==Policy::LoopbackRelay){
        try { if(d->transportGuard)fence=d->transportGuard(c); } catch (...) {}
    }
    Impl::Pending pending{c,*live,*gen,digest,std::move(fence)};
    if(!d->transportAllows(pending))return ControlDispatchOutcome::NotSent;
    d->operation=std::move(pending);
    // Let ControlService commit Sent before the executor can act. Even if
    // that commit fails or the event loop is re-entered, both phase grants and
    // the last wire guard require the exact durable row and fresh authorization.
    QTimer::singleShot(0,this,[this,request=std::move(request)]() mutable {
        if(!d->operation||d->operation->intent.commandId!=request.intent.commandId)return;
        const auto now=QDateTime::currentDateTimeUtc();
        if(d->durable(*d->operation,now)&&d->transportAllows(*d->operation)
            &&d->executor.submit(std::move(request),d->operation->transportFence))return;
        const auto previous=std::exchange(d->operation,std::nullopt)->intent;
        try{if(d->receipt)d->receipt(previous,ControlStatus::Rejected);}catch(...){}
        d->service.receipt(previous.projectId,previous.commandId,previous.executionGeneration,
            ControlStatus::Rejected,"CONTROL_NOT_SENT",now);
    });
    return ControlDispatchOutcome::Sent;
}
}
