#pragma once
#include "powercommscada/control/Control.h"
#include "powercommscada/integration/forward/ForwardTlsSession.h"
#include "powercommscada/transport/HttpTypes.h"
#include <QPointer>
namespace powercommscada::app {
using ProtocolControlBeforeSend = std::function<bool(const control::ControlCommand &, const QJsonObject &)>;
// Host must outlive the bounded worker call. resolve/current run on host's thread;
// authorize runs on the calling worker, where its Repository is owned.
QJsonObject dispatchProtocolControl(QObject *host,
    std::function<QPointer<integration::forward_::ForwardTlsSession>()> resolve,
    std::function<bool()> current, const control::ControlCommand &command,
    std::function<bool()> authorize, ProtocolControlBeforeSend beforeSend = {},
    transport::OutboundGuard outboundGuard = {});
}
