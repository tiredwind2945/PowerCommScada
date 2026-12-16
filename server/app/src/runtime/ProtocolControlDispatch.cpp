#include "powercommscada/app/ProtocolControlDispatch.h"
#include "powercommscada/app/ControlAuthorizationQueue.h"
#include "powercommscada/control/ProtocolControlAuthorization.h"
#include <powercomm/controlwire/ProtocolCommand.h>
#include <QDeadlineTimer>
#include <QPromise>
#include <QFuture>
#include <QThread>
#include <QTimer>
#include <atomic>
namespace powercommscada::app {
namespace {
bool guardedEnqueue(const transport::OutboundGuard &guard,const std::function<bool()> &enqueue) {
    bool sent=false;
    try { if(guard){if(!guard([&]{sent=enqueue();}))return false;}else sent=enqueue(); }
    catch(...){return false;}
    return sent;
}
}
QJsonObject dispatchProtocolControl(QObject *host,
    std::function<QPointer<integration::forward_::ForwardTlsSession>()> resolve,
    std::function<bool()> current,const control::ControlCommand &command,std::function<bool()> authorize,
    ProtocolControlBeforeSend beforeSend,transport::OutboundGuard outboundGuard){
    using namespace PowerComm::ControlWire;
    using Session=integration::forward_::ForwardTlsSession;
    const QJsonObject notSent{{"notSent",true}};
    if(!host||QThread::currentThread()==host->thread()||!resolve||!current||!authorize
        ||!control::validateControlCommand(command)||command.archived||command.status!=control::ControlStatus::Dispatching
        ||command.target.executionMode!="protocol"||!command.target.protocolControl
        ||(command.actor.system&&!command.idempotencyKey.startsWith("s.")))return notSent;
    const bool typed=command.target.operation.has_value();
    const bool scene=command.idempotencyKey.startsWith("s.");
    const bool direct=!command.target.protocolControl->selectBeforeExecute;
    if(direct&&(!control::isManagedHumanDirect(command)||!managedDirectCommand(control::controlCommandToJson(command))))return notSent;
    if(typed?(!direct&&!control::isManagedHumanFloatSetpoint(command))
        :(command.target.action==control::ControlAction::Setpoint||command.target.parameterType!=control::ControlParameterType::None))return notSent;
    if(scene){const auto parts=command.idempotencyKey.split('.');
        if(parts.size()!=4||command.commandId!=command.idempotencyKey
            ||control::controlSceneCommandId(parts[1],parts[2],parts[3].toInt())!=command.commandId
            ||parts[3].toInt()>1||!command.target.feedback)return notSent;}
    auto checkedAuthorize=[&]{try{return authorize();}catch(...){return false;}};
    if(!checkedAuthorize())return notSent;
    auto response=std::make_shared<QPromise<QJsonObject>>();response->start();auto future=response->future();
    auto context=std::make_shared<QPromise<QJsonObject>>();context->start();auto contextFuture=context->future();
    auto cancelled=std::make_shared<std::atomic_bool>(false);
    auto checks=std::make_shared<ControlAuthorizationQueue>();
    // The promise result is an immutable session context. No socket or SQL handle crosses threads.
    QMetaObject::invokeMethod(host,[=]{
        auto session=resolve();
        if(*cancelled||!session||!session->welcome()||!current()
            ||session->welcome()->sessionEpoch!=command.executionGeneration
            ||!session->welcome()->negotiatedCapabilities.contains("controlProtocolV1")
            ||(typed&&!session->welcome()->negotiatedCapabilities.contains("controlTypedDeviceV2"))
            ||(direct&&!session->welcome()->negotiatedCapabilities.contains("controlManagedDirectV1"))
            ||(command.target.feedback&&!session->welcome()->negotiatedCapabilities.contains("controlProtocolFeedbackV1"))
            ||(scene&&!session->welcome()->negotiatedCapabilities.contains("controlProtocolSceneV1"))
            ||(command.actor.system&&!session->welcome()->negotiatedCapabilities.contains("controlAutomaticProtocolV1"))){
            context->addResult({});context->finish();response->addResult(notSent);response->finish();return;}
        auto scope=new QObject(host);auto done=std::make_shared<bool>(false),contextDone=std::make_shared<bool>(false);
        auto finish=[=](QJsonObject result){if(*done)return;*done=true;*cancelled=true;
            if(!*contextDone){*contextDone=true;context->addResult({});context->finish();}
            response->addResult(std::move(result));response->finish();scope->deleteLater();};
        QObject::connect(session,&Session::closed,scope,[=]{finish({});});
        QObject::connect(session,&QObject::destroyed,scope,[=]{finish({});});
        const auto &t=command.target;const auto &p=*t.protocolControl;const auto *w=session->welcome();
        QJsonObject query{{"protocolVersion",1},{"messageType","ProtocolControlContextQuery"},{"requestId",QUuid::createUuid().toString(QUuid::WithoutBraces)},
            {"projectId",command.projectId},{"nodeId",t.nodeId},{"instanceId",w->instanceId},{"sessionEpoch",QString::number(w->sessionEpoch)},
            {"configRevision",t.configRevision},{"channelId",p.channelId},{"pointId",t.pointId},{"bindingId",t.targetBindingId},{"sourceGeneration",t.sourceGeneration},{"commonAddress",p.commonAddress}};
        QObject::connect(session,&Session::protocolControlContextReceived,scope,[=](const QJsonObject&r){
            if(*done||*contextDone||r["requestId"]!=query["requestId"])return;
            if(!matchesContextResult(r,query)||!r["available"].toBool()){finish(notSent);return;}
            *contextDone=true;context->addResult(r);context->finish();
        });
        QObject::connect(session,&Session::protocolControlAuthorizationRequested,scope,[=](const QJsonObject&r){
            if(*cancelled)return;
            if(checks->enqueue(command,r)==ControlAuthorizationQueue::Admission::Overloaded)session->revoke();
        });
        QObject::connect(session,&Session::protocolControlResultReceived,scope,[=](const QJsonObject&r){
            if(r["commandId"]==QJsonValue(command.commandId)&&r["projectId"]==QJsonValue(command.projectId))finish(r);
        });
        QTimer::singleShot(8000,scope,[=]{finish({});if(session)session->revoke();});
        if(!guardedEnqueue(outboundGuard,[&]{return session->queryProtocolControlContext(query);}))finish(notSent);
    },Qt::QueuedConnection);
    QDeadlineTimer deadline(10000);
    while(!contextFuture.isFinished()&&!future.isFinished()&&!deadline.hasExpired())QThread::msleep(2);
    auto abort=[&]{*cancelled=true;QMetaObject::invokeMethod(host,[=]{auto session=resolve();
        if(session&&session->welcome()&&session->welcome()->sessionEpoch==command.executionGeneration)session->revoke();},Qt::QueuedConnection);};
    if(future.isFinished())return future.result();
    if(!contextFuture.isFinished()){abort();return {};}
    const auto runtime=contextFuture.result();
    control::ProtocolControlAuthorization phases(command,runtime["instanceId"].toString(),runtime["channelGeneration"].toString().toULongLong(),{},direct);
    if(phases.closed()||!checkedAuthorize()||*cancelled){abort();return notSent;}
    QJsonObject request{{"protocolVersion",1},{"messageType","ProtocolControlRequest"},{"projectId",command.projectId},{"commandId",command.commandId},
        {"nodeId",command.target.nodeId},{"instanceId",runtime["instanceId"]},{"sessionEpoch",runtime["sessionEpoch"]},{"channelGeneration",runtime["channelGeneration"]},
        {"executionSha256",QString::fromLatin1(phases.executionDigest().toHex())},{"command",control::controlCommandToJson(command)}};
    bool persisted=!beforeSend;
    try{if(beforeSend)persisted=beforeSend(command,request);}catch(...){persisted=false;}
    if(!persisted||(beforeSend&&!checkedAuthorize())||*cancelled||deadline.hasExpired()){abort();return notSent;}
    QMetaObject::invokeMethod(host,[=]{auto session=resolve();
        if(*cancelled)return;
        if(!session||!session->welcome()||session->welcome()->sessionEpoch!=command.executionGeneration
            ||session->welcome()->instanceId!=runtime["instanceId"].toString())return;
        if(!guardedEnqueue(outboundGuard,[&]{return current()&&session->sendProtocolControl(request);}))session->revoke();
    },Qt::QueuedConnection);
    while(!future.isFinished()&&!deadline.hasExpired()){
        const auto check=checks->take();
        if(check.isEmpty()){QThread::msleep(2);continue;}
        const auto grant=phases.respond(check,[&](const auto&){return !*cancelled&&checkedAuthorize();});
        if(*cancelled||deadline.hasExpired())break;
        if(grant.isEmpty()){abort();return {};}
        QMetaObject::invokeMethod(host,[=]{if(*cancelled)return;auto session=resolve();
            if(!session||!session->welcome()||session->welcome()->sessionEpoch!=command.executionGeneration
                ||session->welcome()->instanceId!=runtime["instanceId"].toString())return;
            if(!guardedEnqueue(outboundGuard,[&]{return current()&&session->sendProtocolControlAuthorization(grant);}))session->revoke();
        },Qt::QueuedConnection);
    }
    if(!future.isFinished()){abort();return {};}
    const auto result=future.result();
    return resultMatchesRequest(result,request)?result:QJsonObject{};
}
}
