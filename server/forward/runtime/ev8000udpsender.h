#pragma once

#include "ev8000udpcodec.h"
#include <powercomm/udp/udpsocket.h>

namespace PowerCommForwarder {

// Experimental building block; deliberately not connected to ProjectRuntime.
// The caller supplies mapped point values and decides when to send them.
// This format does not carry quality or acknowledge remote receipt.
class Ev8000UdpSender final
{
public:
    bool open(const QString &localAddress, quint16 localPort,
              const QString &remoteAddress, quint16 remotePort, QString *error);
    void close();
    bool sendPointValue(const Ev8000PointValue &point, QString *error);

private:
    PowerComm::Udp::Socket m_socket;
    QString m_remoteAddress;
    quint16 m_remotePort = 0;
};

} // namespace PowerCommForwarder
