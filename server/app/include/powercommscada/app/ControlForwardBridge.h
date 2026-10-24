#pragma once
#include "powercommscada/app/ForwardIngress.h"
#include "powercommscada/control/Control.h"
#include "powercommscada/transport/HttpTypes.h"
namespace powercommscada::app {
// Called from bounded control workers. Socket/state inspection is queued to the
// ingress owner; this bridge never exposes protocol objects or SQL handles.
std::optional<control::ControlRuntimeState> readControlRuntime(
    ForwardIngress *ingress,QStringView project,const control::ControlTarget &target);
QJsonObject dispatchControl(ForwardIngress *ingress,const control::ControlCommand &command,
                            std::function<bool()> authorize,
                            std::function<bool(const control::ControlCommand &,const QJsonObject &)> beforeSend = {},
                            transport::OutboundGuard outboundGuard = {});
QJsonObject exchangeControlRecovery(ForwardIngress *,const control::ControlCommand &,
    const QJsonObject &releaseFields,std::function<bool()> authorize,
    transport::OutboundGuard outboundGuard = {});
}
