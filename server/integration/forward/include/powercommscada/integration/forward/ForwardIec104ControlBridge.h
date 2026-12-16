#pragma once

#include "powercommscada/integration/forward/ForwardControlSession.h"
#include <powercomm/iec104/iec104server.h>
#include <QPointer>

namespace powercommscada::integration::forward_ {

// Lives on the same owning thread as the IEC facade and coordinator. Does not
// configure/start a listener or enroll any peer. Reference arguments outlive it.
class ForwardIec104ControlBridge final : public QObject {
public:
    struct Binding { QString authenticatedSession, upstreamPointId; bool directExecute=false; };
    // Supplied by the host and published point mapping. An IEC session is a
    // correlation key, never proof of a peer identity.
    using Resolver = std::function<std::optional<Binding>(const PowerComm::Iec104::ServerCommand &)>;
    ForwardIec104ControlBridge(PowerComm::Iec104::Iec104Server &,ForwardControlSession &,Resolver);
    ~ForwardIec104ControlBridge() override;

    // Must be called only after authenticating the downstream execution source.
    ForwardControlSession::Decision deliverReceipt(QStringView project,QStringView commandId,
        quint64 executionGeneration,control::ControlStatus);
    std::function<bool()> dispatchPermit(QStringView session) const;
private:
    struct Pending {
        QString handle;
        quint64 token=0, selectionToken=0;
        std::function<bool()> executePermit;
    };
    void onRequest(quint64,const PowerComm::Iec104::ServerCommand &);
    void forget(quint64);
    void forgetAll();
    QPointer<PowerComm::Iec104::Iec104Server> m_server;
    ForwardControlSession &m_coordinator;
    Resolver m_resolve;
    QHash<quint64,Pending> m_sessions;
};
}
