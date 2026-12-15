#include "powercommscada/integration/forward/ForwardControlAdmission.h"

#include <QCryptographicHash>
#include <utility>

namespace powercommscada::integration::forward_ {
using control::ControlOutcome;
using control::ControlResult;

ForwardControlAdmission::ForwardControlAdmission(control::ControlService &service,
    QVector<ForwardControlRoute> publishedRoutes, PeerLookup resolvePeer, bool enabled)
    : m_service(service), m_routes(std::move(publishedRoutes)),
      m_resolvePeer(std::move(resolvePeer)), m_enabled(enabled) {}

std::optional<ForwardControlPeer> ForwardControlAdmission::peer(QStringView sessionHandle) const {
    if (!m_enabled || !m_resolvePeer || sessionHandle.isEmpty()) return {};
    try {
        auto p=m_resolvePeer(sessionHandle);
        if (p && control::isControlIdentifier(p->upstreamId) && control::isControlIdentifier(p->actor.actorId)
            && !p->actor.system && !p->actor.sessionId.isEmpty() && p->actor.authzVersion)
            return p;
    } catch (...) {}
    return {};
}

ControlResult ForwardControlAdmission::submit(QStringView sessionHandle,
    const ForwardControlOperation &operation, const QDateTime &nowUtc) const {
    if (!m_enabled)
        return {ControlOutcome::Disabled, "FORWARD_CONTROL_DISABLED", {}};
    const auto peer=this->peer(sessionHandle);
    if (!peer) return {ControlOutcome::Forbidden, "FORWARD_CONTROL_PEER_REQUIRED", {}};

    const bool setpoint=operation.action==control::ControlAction::Setpoint;
    if ((!setpoint && operation.action != control::ControlAction::Open && operation.action != control::ControlAction::Close)
        || (setpoint && operation.parameter.type!=control::ControlParameterType::Decimal)
        || (!setpoint && operation.parameter.type!=control::ControlParameterType::None))
        return {ControlOutcome::Unsupported, "FORWARD_CONTROL_ACTION_UNSUPPORTED", {}};
    if (!control::isControlIdentifier(operation.upstreamPointId)
        || !control::isControlIdentifier(operation.operationId))
        return {ControlOutcome::InvalidRequest, "FORWARD_CONTROL_REQUEST_INVALID", {}};

    const ForwardControlRoute *route = nullptr;
    for (const auto &entry : m_routes) {
        if (entry.upstreamId != peer->upstreamId || entry.upstreamPointId != operation.upstreamPointId
            || entry.action != operation.action)
            continue;
        if (route)
            return {ControlOutcome::Conflict, "FORWARD_CONTROL_ROUTE_AMBIGUOUS", {}};
        route = &entry;
    }
    if (!route || !route->enabled)
        return {ControlOutcome::Forbidden, "FORWARD_CONTROL_ROUTE_UNAVAILABLE", {}};

    // Stable for a correlated replay. Do not include the revision or target:
    // otherwise a route change could silently turn a replay into a new command.
    const auto material = peer->upstreamId.toUtf8() + '\n' + operation.operationId.toUtf8();
    const auto commandId = QStringLiteral("f.") + QString::fromLatin1(
        QCryptographicHash::hash(material, QCryptographicHash::Sha256).toHex().left(62));
    if(setpoint&&route->engineeringUnit.isEmpty())
        return {ControlOutcome::InvalidRequest,"FORWARD_CONTROL_UNIT_REQUIRED",{}};
    control::ControlRequest request{route->projectId, commandId, commandId, route->targetId, operation.parameter,
        route->configRevision, route->sourceGeneration, operation.deadlineUtc};
    request.expectedAction = operation.action;
    request.rejectReplay = operation.requireNewRequest;
    request.requireIndependentApproval = operation.requireNewRequest;
    if(setpoint)request.expectedEngineeringUnit=route->engineeringUnit;
    return m_service.request(request, peer->actor, nowUtc);
}

} // namespace powercommscada::integration::forward_
