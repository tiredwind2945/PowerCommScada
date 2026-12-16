#include "powercommscada/control/ProtocolControlAuthorization.h"
#include <algorithm>
namespace powercommscada::control {
ProtocolControlAuthorization::ProtocolControlAuthorization(ControlCommand c,QString instance,quint64 generation,Clock clock,bool allowManagedDirect)
    :m_command(std::move(c)),m_instance(std::move(instance)),m_clock(std::move(clock)){
    if(!m_clock)m_clock=[] {return QDateTime::currentDateTimeUtc();};
    const auto &t=m_command.target;
    if(!validateControlCommand(m_command)||m_command.archived||m_command.status!=ControlStatus::Dispatching||!t.enabled
        ||t.executionMode!="protocol"||!t.protocolControl||!PowerComm::ControlWire::identifier(m_instance)){m_closed=true;return;}
    const auto &p=*t.protocolControl;
    if(!p.selectBeforeExecute&&(!allowManagedDirect||!isManagedHumanDirect(m_command))){m_closed=true;return;}
    m_direct=!p.selectBeforeExecute;
    m_execution={m_command.projectId,m_command.commandId,t.nodeId,p.channelId,t.configRevision,t.targetBindingId,t.sourceGeneration,
        m_command.executionGeneration,generation,p.commonAddress,p.ioa,p.close,m_command.deadlineUtc,controlCommandToJson(m_command)};
    m_closed=m_execution.digest().isEmpty()||(m_direct&&!m_execution.managedDirect());
}
QJsonObject ProtocolControlAuthorization::respond(const QJsonObject &r,const Authorize &authorize){
    using namespace PowerComm::ControlWire;
    if(m_closed||m_responding)return {};
    const auto now=m_clock();
    if(!now.isValid()||now>=m_command.deadlineUtc||!validCheck(r)||r["commandId"]!=QJsonValue(m_command.commandId)
        ||r["projectId"]!=QJsonValue(m_command.projectId)||r["nodeId"]!=QJsonValue(m_command.target.nodeId)
        ||r["instanceId"]!=QJsonValue(m_instance)||r["sessionEpoch"]!=QJsonValue(QString::number(m_command.executionGeneration))
        ||r["requestSha256"]!=QJsonValue(QString::fromLatin1(m_command.requestSha256))
        ||r["executionSha256"]!=QJsonValue(QString::fromLatin1(m_execution.digest().toHex()))
        ||r["phase"]!=QJsonValue(m_selected||m_direct?"execute":"select")||r["requestId"].toString()==m_selectRequest){m_closed=true;return {};}
    m_responding=true;
    bool allowed=false;try{allowed=authorize&&authorize(m_command);}catch(...){allowed=false;}
    const auto checked=m_clock();
    allowed=allowed&&!m_closed&&checked.isValid()&&checked>=now&&checked<m_command.deadlineUtc;
    m_responding=false;
    auto result=r;result["messageType"]="ProtocolControlAuthorizationResult";result["authorized"]=allowed;
    result["grantUntil"]=allowed?std::min(checked.addSecs(2),m_command.deadlineUtc).toUTC().toString(Qt::ISODateWithMs):QString{};
    if(!allowed||m_selected||m_direct)m_closed=true;
    else {m_selected=true;m_selectRequest=r["requestId"].toString();}
    return result;
}
}
