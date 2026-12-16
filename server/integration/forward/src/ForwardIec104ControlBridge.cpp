#include "powercommscada/integration/forward/ForwardIec104ControlBridge.h"

#include <utility>
#include <QTimer>
#include <charconv>
#include <cmath>

namespace powercommscada::integration::forward_ {
using namespace PowerComm::Iec104;
using Decision=ForwardControlSession::Decision;

ForwardIec104ControlBridge::ForwardIec104ControlBridge(Iec104Server &server,
    ForwardControlSession &coordinator,Resolver resolver)
    : m_server(&server),m_coordinator(coordinator),m_resolve(std::move(resolver)){
    connect(&server,&Iec104Server::externalSingleCommandRequested,this,&ForwardIec104ControlBridge::onRequest);
    connect(&server,&Iec104Server::externalSingleCommandInvalidated,this,[this](quint64 token){
        for(auto it=m_sessions.cbegin();it!=m_sessions.cend();++it)
            if(it->token==token||it->selectionToken==token){forget(it.key());return;}
    });
    connect(&server,&Iec104Server::sessionClosed,this,&ForwardIec104ControlBridge::forget);
    connect(&server,&Iec104Server::sessionActiveChanged,this,[this](quint64 id,bool active){if(!active)forget(id);});
    connect(&server,&QObject::destroyed,this,[this]{m_server=nullptr;forgetAll();});
    connect(&server,&Iec104Server::stateChanged,this,[this](bool on){if(!on)forgetAll();});
}

ForwardIec104ControlBridge::~ForwardIec104ControlBridge(){forgetAll();}

void ForwardIec104ControlBridge::forget(quint64 id){
    const auto state=m_sessions.take(id);
    if(!state.handle.isEmpty())m_coordinator.abandon(state.handle,QDateTime::currentDateTimeUtc());
}
void ForwardIec104ControlBridge::forgetAll(){
    const auto ids=m_sessions.keys();
    for(const auto id:ids)forget(id);
}
std::function<bool()> ForwardIec104ControlBridge::dispatchPermit(QStringView session) const{
    if(!m_server||!m_server->isRunning())return {};
    for(const auto &state:m_sessions)
        if(state.handle==session)return state.executePermit;
    return {};
}

void ForwardIec104ControlBridge::onRequest(quint64 token,const ServerCommand &request){
    if(!m_server)return;
    const auto now=QDateTime::currentDateTimeUtc();
    std::optional<Binding> binding;
    try {if(m_resolve)binding=m_resolve(request);} catch(...) {}
    const auto existing=m_sessions.value(request.sessionId);
    const bool setpoint=request.typeId==50;
#if defined(POWERCOMM_IEC104_EXTERNAL_DIRECT_V1)
    const bool direct=request.directExecute;
#else
    const bool direct=false;
#endif
    if(!binding||binding->authenticatedSession.isEmpty()||!control::isControlIdentifier(binding->upstreamPointId)
        ||binding->directExecute!=direct||(direct&&request.stage!=CommandStage::Execute)
        ||(request.typeId!=45&&!setpoint)||(!existing.handle.isEmpty()&&existing.handle!=binding->authenticatedSession)){
        forget(request.sessionId);m_server->completeExternalSingleCommand(token,false);return;
    }
    const auto action=setpoint?control::ControlAction::Setpoint:
        request.value.toBool()?control::ControlAction::Close:control::ControlAction::Open;
    control::ControlParameter parameter;
    if(setpoint){
        bool ok=false;
        const auto value=float(request.value.toDouble(&ok));
        char decimal[64];
        const auto formatted=std::to_chars(decimal,decimal+sizeof(decimal),value);
        if(!ok||!std::isfinite(value)||formatted.ec!=std::errc{}){
            forget(request.sessionId);m_server->completeExternalSingleCommand(token,false);return;
        }
        parameter={control::ControlParameterType::Decimal,QString::fromLatin1(decimal,formatted.ptr-decimal)};
    }
    const auto &handle=binding->authenticatedSession;
    const auto &point=binding->upstreamPointId;
    Decision result=Decision::Rejected;
    if(direct){
        if(existing.handle.isEmpty()){
            bool reused=false;
            for(const auto &bound:m_sessions)if(bound.handle==handle){reused=true;break;}
            if(!reused){
                auto permit=m_server->claimExternalExecute(token,request.sessionId);
                if(!permit||!permit())return;
                m_sessions.insert(request.sessionId,{handle,token,0,permit});
                result=m_coordinator.executeDirect(handle,point,action,now.addSecs(5),now,parameter,permit);
                if(result==Decision::Rejected)forget(request.sessionId);
            }
        }
    }else switch(request.stage){
    case CommandStage::Select:
        if(existing.handle.isEmpty()){
            bool reused=false;
            for(const auto &bound:m_sessions)if(bound.handle==handle){reused=true;break;}
            if(!reused)result=m_coordinator.select(handle,point,action,now.addSecs(25),now,parameter);
        }
        if(result==Decision::Accepted){
            m_sessions.insert(request.sessionId,{handle,0,token,{}});
            QTimer::singleShot(31000,this,[this,id=request.sessionId,token]{
                const auto current=m_sessions.value(id);
                if(!current.token&&current.selectionToken==token)forget(id);
            });
        }
        break;
    case CommandStage::Execute:
    case CommandStage::Cancel:
        if(existing.handle==handle&&!existing.token){
            auto &pending=m_sessions[request.sessionId];
            if(request.stage==CommandStage::Execute){
                pending.executePermit=m_server->claimExternalExecute(token,request.sessionId);
                if(!pending.executePermit||!pending.executePermit()){
                    forget(request.sessionId);
                    return;
                }
            }
            pending.token=token;
            result=request.stage==CommandStage::Execute
                ?m_coordinator.execute(handle,point,action,now,parameter)
                :m_coordinator.cancel(handle,point,action,now,parameter);
            if(result==Decision::Rejected||result==Decision::Accepted)forget(request.sessionId);
        }
        break;
    default:break;
    }
    if(result==Decision::Accepted||result==Decision::Rejected)
        if(!m_server->completeExternalSingleCommand(token,result==Decision::Accepted))forget(request.sessionId);
}
Decision ForwardIec104ControlBridge::deliverReceipt(QStringView project,QStringView id,quint64 generation,
    control::ControlStatus status){
    if(!m_server)return Decision::NoReply;
    const auto now=QDateTime::currentDateTimeUtc();
    for(auto it=m_sessions.cbegin();it!=m_sessions.cend();++it){
        if(!it->token)continue;
        const auto result=m_coordinator.receipt(it->handle,project,id,generation,status,now);
        if(result!=Decision::Accepted&&result!=Decision::Rejected)continue;
        const auto id=it.key();
        const bool queued=m_server->completeExternalSingleCommand(it->token,result==Decision::Accepted);
        m_sessions.remove(id);
        return queued?result:Decision::NoReply;
    }
    return Decision::NoReply;
}
}
