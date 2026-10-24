#pragma once
#include <QString>

namespace powercommscada::integration::forward_ {
// Local evidence only. A transport disconnect does not identify its root cause.
enum class ForwardSessionCloseReason {
    None, TransportDisconnected, ProtocolRejected, SessionTimeout, CenterRevoked,
    ConfigurationChanged, SessionReplaced, ServiceStopped, CenterProcessingFailed
};
inline QString forwardSessionCloseReasonName(ForwardSessionCloseReason reason)
{
    switch (reason) {
    case ForwardSessionCloseReason::None: return {};
    case ForwardSessionCloseReason::TransportDisconnected: return QStringLiteral("transport_disconnected");
    case ForwardSessionCloseReason::ProtocolRejected: return QStringLiteral("protocol_rejected");
    case ForwardSessionCloseReason::SessionTimeout: return QStringLiteral("session_timeout");
    case ForwardSessionCloseReason::CenterRevoked: return QStringLiteral("center_revoked");
    case ForwardSessionCloseReason::ConfigurationChanged: return QStringLiteral("configuration_changed");
    case ForwardSessionCloseReason::SessionReplaced: return QStringLiteral("session_replaced");
    case ForwardSessionCloseReason::ServiceStopped: return QStringLiteral("service_stopped");
    case ForwardSessionCloseReason::CenterProcessingFailed: return QStringLiteral("center_processing_failed");
    }
    return {};
}
}
