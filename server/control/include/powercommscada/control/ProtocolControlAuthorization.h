#pragma once
#include "Control.h"
#include <powercomm/controlwire/ProtocolAuthorization.h>
#include <functional>
namespace powercommscada::control {
// One command, one owning worker. The host supplies channel generation from a
// trusted runtime context, never by echoing a peer's proposed execution digest.
class ProtocolControlAuthorization final {
public:
    using Clock=std::function<QDateTime()>;
    using Authorize=std::function<bool(const ControlCommand &)>;
    ProtocolControlAuthorization(ControlCommand command,QString instanceId,quint64 channelGeneration,Clock clock={},bool allowManagedDirect=false);
    QJsonObject respond(const QJsonObject &check,const Authorize &authorize);
    void revoke(){m_closed=true;}
    bool closed()const{return m_closed;}
    QByteArray executionDigest()const{return m_execution.digest();}
private:
    ControlCommand m_command;
    QString m_instance,m_selectRequest;
    PowerComm::ControlWire::Execution m_execution;
    Clock m_clock;
    bool m_direct=false,m_selected=false,m_closed=false,m_responding=false;
};
}
