#pragma once

#include "powercommscada/integration/forward/ForwardControlSession.h"
#include <powercomm/iec104/iec104server.h>

namespace powercommscada::integration::forward_ {

// Lives on the same owning thread as the IEC facade and coordinator. Does not
// configure/start a listener or enroll any peer. Reference arguments outlive it.
class ForwardIec104ControlBridge final : public QObject {
public:
    struct Binding { QString authenticatedSession, upstreamPointId; };
    // Supplied by the host's authenticated ingress and published point mapping.
    // The numeric IEC session and command fields are lookup keys, not credentials.
    using Resolver = std::function<std::optional<Binding>(quint64 transportSession,quint32 ioa)>;
    ForwardIec104ControlBridge(PowerComm::Iec104::Iec104Server &,ForwardControlSession &,Resolver);
    ~ForwardIec104ControlBridge() override;

    // Must be called only after authenticating the downstream execution source.
    ForwardControlSession::Decision deliverReceipt(QStringView project,QStringView commandId,
        quint64 executionGeneration,control::ControlStatus);
private:
    struct Pending { QString handle; quint64 token=0; };
    void onRequest(quint64,const PowerComm::Iec104::ServerCommand &);
    void forget(quint64);
    void forgetAll();
    PowerComm::Iec104::Iec104Server &m_server;
    ForwardControlSession &m_coordinator;
    Resolver m_resolve;
    QHash<quint64,Pending> m_sessions;
};
}
