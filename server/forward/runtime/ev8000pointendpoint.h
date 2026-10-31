#pragma once

#include "ev8000udpsender.h"
#include <powercomm/app/protocol/iprotocolendpoint.h>
#include <QSet>
#include <QTimeZone>

namespace PowerCommForwarder {

// EV8000 candidate point-value endpoint. Configuration and explicit mappings
// are validated against the persisted, versioned Forward extension.
struct Ev8000PointMapping {
    PowerComm::App::PointBinding binding;
    quint16 station = 0;
    quint16 monitor = 0;
    Ev8000PointKind kind = Ev8000PointKind::Status;
};

// This applies only when the source does not provide a timestamp. A supplied
// source timestamp is never silently replaced by the local sending time.
enum class Ev8000MissingSourceTimePolicy { Reject, EncodeSendTime };

struct Ev8000PointEndpointConfig {
    PowerComm::App::ChannelId channelId;
    QString localAddress;
    quint16 localPort = 0;
    QString remoteAddress;
    quint16 remotePort = 0;
    QTimeZone timestampZone;
    QVector<Ev8000PointMapping> mappings;
    Ev8000MissingSourceTimePolicy missingSourceTime = Ev8000MissingSourceTimePolicy::Reject;
};

class Ev8000PointEndpoint final : public PowerComm::App::IProtocolEndpoint
{
public:
    explicit Ev8000PointEndpoint(Ev8000PointEndpointConfig config);
    PowerComm::App::ChannelId channelId() const override;
    PowerComm::App::EndpointCapabilities capabilities() const override;
    PowerComm::App::AppStatus start() override;
    PowerComm::App::AppStatus stop() override;
    PowerComm::App::AppStatus submit(const PowerComm::App::EndpointRequest &request) override;
    void cancel(PowerComm::App::RequestId requestId) override;

private:
    Ev8000PointEndpointConfig m_config;
    Ev8000UdpSender m_sender;
    QSet<quint64> m_pending;
};

} // namespace PowerCommForwarder
