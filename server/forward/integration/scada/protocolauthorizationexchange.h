#pragma once
#include <powercomm/controlwire/ProtocolAuthorization.h>
namespace PowerCommForwarder::Scada {
// One in-flight phase per executor. Pure wire state; TLS owner calls reset on
// disconnect/reconfiguration and sends only after capability negotiation.
class ProtocolAuthorizationExchange final {
public:
    QJsonObject begin(const PowerComm::ControlWire::Execution &execution,const QString &instance,const QString &phase,
        const QString &requestHash,const QDateTime &now){
        if(!m_check.isEmpty()||!now.isValid()||execution.deadline<=now)return {};
        auto check=PowerComm::ControlWire::challenge(execution,instance,phase,requestHash);if(check.isEmpty())return {};
        m_check=check;m_started=now;m_deadline=execution.deadline;m_expires=now.addMSecs(1500);return check;
    }
    bool finish(const QJsonObject &result,const QDateTime &now){
        if(m_check.isEmpty())return false;
        const auto check=m_check;const auto deadline=m_deadline;const auto expires=m_expires;const auto started=m_started;reset();
        return now.isValid()&&now>=started&&now<expires&&PowerComm::ControlWire::granted(result,check,now,deadline);
    }
    void reset(){m_check={};m_deadline={};m_expires={};m_started={};}
private:
    QJsonObject m_check;
    QDateTime m_deadline,m_expires,m_started;
};
}
