#include "powercommscada/app/ControlForwardBridge.h"
#include "powercommscada/app/ProtocolControlDispatch.h"
#include "powercommscada/app/ControlAuthorizationQueue.h"
#include <QDeadlineTimer>
#include <QJsonDocument>
#include <QPromise>
#include <QFuture>
#include <QThread>
#include <QTimer>
#include <QMutex>
#include <QMutexLocker>
#include <QQueue>
#include <atomic>
#include <powercomm/controlwire/ProtocolRecovery.h>
namespace powercommscada::app {
namespace {
bool guardedEnqueue(const transport::OutboundGuard &guard,const std::function<bool()> &enqueue) {
    bool sent=false;
    try { if(guard){if(!guard([&]{sent=enqueue();}))return false;}else sent=enqueue(); }
    catch(...){return false;}
    return sent;
}
std::optional<control::ControlRuntimeState> runtime(ForwardIngress *ingress,QStringView project,const control::ControlTarget &target) {
    if(!ingress)return {};auto session=ingress->activeSession(target.nodeId);auto snapshot=ingress->pointView(target.nodeId,project);
    if(!session||!session->welcome()||!snapshot)return {};
    const auto evidence=snapshot.evidence(target.pointId);
    if(!evidence || !evidence->available() || evidence->observation->bindingId!=target.targetBindingId)return {};
    const auto &it=evidence->observation;
    control::ControlRuntimeState state;state.configRevision=snapshot.identity().configRevision;state.sourceGeneration=QString::number(it->sourceGeneration);
    state.sessionEpoch=session->welcome()->sessionEpoch;state.nodeOnline=true;
    state.supportsProtocol=session->welcome()->negotiatedCapabilities.contains("controlProtocolV1")
        &&session->welcome()->negotiatedCapabilities.contains("controlContextV1");
    state.supportsProtocolFeedback=state.supportsProtocol
        &&session->welcome()->negotiatedCapabilities.contains("controlProtocolFeedbackV1");
    state.supportsManagedDirect=state.supportsProtocolFeedback
        &&session->welcome()->negotiatedCapabilities.contains("controlManagedDirectV1");
    state.supportsManagedFloatSetpoint=state.supportsProtocolFeedback
        &&session->welcome()->negotiatedCapabilities.contains("controlTypedDeviceV2");
    state.supportsProtocolScenes=state.supportsProtocolFeedback&&session->welcome()->negotiatedCapabilities.contains("controlProtocolSceneV1");
    state.supportsAutomaticProtocol=state.supportsProtocolScenes&&session->welcome()->negotiatedCapabilities.contains("controlAutomaticProtocolV1");
    state.supportsSimulation=session->welcome()->negotiatedCapabilities.contains("controlSimulationV1");
    state.supportsAutomaticSimulation=session->welcome()->negotiatedCapabilities.contains("controlAutomaticSimulationV1");
    const auto now=QDateTime::currentDateTimeUtc().toMSecsSinceEpoch();
    const auto seconds=now/1000;
    const int maxAge=target.operation?target.operation->maximumAgeMillis:30000;
    const auto received=it->receivedTime;
    const bool timeValid=received.nanos<1000000000&&received.seconds<=seconds
        &&(received.seconds<seconds||received.nanos/1000000<=now%1000);
    const bool timely=timeValid&&(!maxAge||(received.seconds>=seconds-(maxAge/1000+1)
        &&now-(received.seconds*1000+received.nanos/1000000)<=maxAge));
    state.current=timely&&snapshot.availability()==realtime::PartitionAvailability::Current&&snapshot.sessionEpoch()==state.sessionEpoch
        &&session->reportedActualRevision()==state.configRevision;
    state.goodQuality=it->quality.validity==realtime::Validity::Good&&it->quality.freshness==realtime::Freshness::Fresh&&!it->quality.substituted&&!it->quality.test;
    state.observation=*it;state.streamId=snapshot.identity().streamId;
    return state;
}
}
std::optional<control::ControlRuntimeState> readControlRuntime(ForwardIngress *ingress,QStringView project,const control::ControlTarget &target) {
    if(!ingress)return {};if(QThread::currentThread()==ingress->thread())return runtime(ingress,project,target);
    auto p=std::make_shared<QPromise<std::optional<control::ControlRuntimeState>>>();p->start();auto f=p->future();const QPointer<ForwardIngress> owner(ingress);
    QMetaObject::invokeMethod(ingress,[owner,project=project.toString(),target,p]{p->addResult(owner?runtime(owner,project,target):std::nullopt);p->finish();},Qt::QueuedConnection);
    QDeadlineTimer deadline(2000);while(!f.isFinished()&&!deadline.hasExpired())QThread::msleep(2);return f.isFinished()?f.result():std::nullopt;
}
QJsonObject dispatchControl(ForwardIngress *ingress,const control::ControlCommand &command,std::function<bool()> authorize,std::function<bool(const control::ControlCommand &,const QJsonObject &)> beforeSend,transport::OutboundGuard outboundGuard) {
    if(!ingress)return {{"notSent",true}};
    if(command.target.executionMode=="protocol"){
        const QPointer<ForwardIngress> owner(ingress);
        return dispatchProtocolControl(ingress,[owner,command]{return owner?owner->activeSession(command.target.nodeId):nullptr;},
            [owner,command]{const auto s=owner?runtime(owner,command.projectId,command.target):std::nullopt;
                return s&&s->current&&s->goodQuality&&s->supportsProtocol&&s->sessionEpoch==command.executionGeneration
                    &&s->configRevision==command.target.configRevision&&s->sourceGeneration==command.target.sourceGeneration;},command,std::move(authorize),std::move(beforeSend),std::move(outboundGuard));
    }
    auto p=std::make_shared<QPromise<QJsonObject>>();p->start();auto f=p->future();const QPointer<ForwardIngress> owner(ingress);
    auto cancelled=std::make_shared<std::atomic_bool>(false);
    auto checks=std::make_shared<ControlAuthorizationQueue>();
    QMetaObject::invokeMethod(ingress,[owner,command,p,cancelled,checks,outboundGuard]{
        const auto state=owner?runtime(owner,command.projectId,command.target):std::nullopt;
        if(*cancelled || !state || !state->current || !state->goodQuality || !state->supportsSimulation
            ||state->sessionEpoch!=command.executionGeneration||state->sourceGeneration!=command.target.sourceGeneration
            ||state->configRevision!=command.target.configRevision||command.deadlineUtc<=QDateTime::currentDateTimeUtc()){
            p->addResult(QJsonObject{{"notSent",true}});p->finish();return;}
        QPointer<integration::forward_::ForwardTlsSession> session=owner->activeSession(command.target.nodeId);if(!session){p->addResult(QJsonObject{{"notSent",true}});p->finish();return;}
        auto context=new QObject(owner);auto done=std::make_shared<bool>(false);
        auto finish=[p,context,done](const QJsonObject&r){if(*done)return;*done=true;p->addResult(r);p->finish();context->deleteLater();};
        QObject::connect(session,&integration::forward_::ForwardTlsSession::controlResultReceived,context,[finish,command](const QJsonObject&r){
            if(r.value("commandId").toString()==command.commandId&&r.value("requestSha256").toString()==QString::fromLatin1(command.requestSha256))finish(r);});
        QObject::connect(session,&integration::forward_::ForwardTlsSession::controlAuthorizationRequested,context,[checks,session,command](const QJsonObject&r){
            if(checks->enqueue(command,r)==ControlAuthorizationQueue::Admission::Overloaded)session->revoke();
        });
        QObject::connect(session,&integration::forward_::ForwardTlsSession::closed,context,[finish]{finish(QJsonObject{});});
        auto timer=new QTimer(context);timer->setSingleShot(true);
        QObject::connect(timer,&QTimer::timeout,context,[finish,session]{finish(QJsonObject{});if(session)session->revoke();});timer->start(4000);
        const auto*w=session->welcome();auto grant=std::min(command.deadlineUtc,QDateTime::currentDateTimeUtc().addSecs(2));
        QJsonObject envelope{{"protocolVersion",1},{"messageType","ControlRequest"},{"commandId",command.commandId},{"projectId",command.projectId},
            {"nodeId",w->nodeId},{"instanceId",w->instanceId},{"sessionEpoch",QString::number(w->sessionEpoch)},
            {"command",control::controlCommandToJson(command)},{"grantUntil",grant.toString(Qt::ISODateWithMs)}};
        if(!guardedEnqueue(outboundGuard,[&]{return session->sendControl(envelope);}))finish(QJsonObject{{"notSent",true}});
    },Qt::QueuedConnection);
    QDeadlineTimer deadline(6000);
    while(!f.isFinished()&&!deadline.hasExpired()) {
        auto challenge=checks->take();
        if(!challenge.isEmpty()){
            const bool allowed=authorize&&authorize();challenge["messageType"]="ControlAuthorizationResult";challenge["authorized"]=allowed;
            QMetaObject::invokeMethod(ingress,[owner,challenge,outboundGuard]{if(owner)if(auto session=owner->activeSession(challenge.value("nodeId").toString()))if(!guardedEnqueue(outboundGuard,[&]{return session->sendControlAuthorization(challenge);}))session->revoke();},Qt::QueuedConnection);
        } else QThread::msleep(2);
    }
    if(!f.isFinished()){*cancelled=true;return {};}
    return f.result();
}
#include "ControlRecoveryForwardBridge.inc"

}
