#pragma once

#include "powercommscada/control/ControlService.h"

namespace powercommscada::integration::forward_ {

// Internal adapter types only. No wire decoder or production listener consumes
// these until the transport can authenticate and correlate each operation.
struct ForwardControlPeer {
    QString upstreamId;
    control::ControlActor actor;
};

struct ForwardControlRoute {
    QString upstreamId, upstreamPointId;
    control::ControlAction action = control::ControlAction::Open;
    QString projectId, targetId, configRevision, sourceGeneration;
    bool enabled = false;
    QString engineeringUnit; // TI50 upstream value is in this published unit.
};

struct ForwardControlOperation {
    QString upstreamPointId;
    control::ControlAction action = control::ControlAction::Open;
    // Server-side operation identity, stable across correlated retransmissions.
    // A raw ASDU, sequence number or address is not an operation identity.
    QString operationId;
    QDateTime deadlineUtc;
    control::ControlParameter parameter;
    bool requireNewRequest=false;
};

class ForwardControlAdmission final {
public:
    // Resolve a currently valid authenticated session, never a peer-supplied
    // actor ID or an IP allowlist. Authorization is still owned by ControlService.
    using PeerLookup = std::function<std::optional<ForwardControlPeer>(QStringView)>;
    ForwardControlAdmission(control::ControlService &service, QVector<ForwardControlRoute> publishedRoutes,
                            PeerLookup resolvePeer, bool enabled = false);

    // Admission only. It neither approves nor dispatches commands. A successful
    // result is not a protocol completion or proof of a device state change.
    std::optional<ForwardControlPeer> peer(QStringView sessionHandle) const;
    control::ControlResult submit(QStringView sessionHandle, const ForwardControlOperation &operation,
                                 const QDateTime &nowUtc) const;
private:
    control::ControlService &m_service;
    const QVector<ForwardControlRoute> m_routes;
    const PeerLookup m_resolvePeer;
    const bool m_enabled;
};

} // namespace powercommscada::integration::forward_
