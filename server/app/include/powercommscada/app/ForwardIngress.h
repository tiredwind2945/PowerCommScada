#pragma once

#include "powercommscada/app/AppConfig.h"
#include "powercommscada/integration/forward/ForwardTlsSession.h"
#include "powercommscada/transport/QtTlsFrameServer.h"

#include <QHash>
#include <QPointer>

namespace powercommscada::app {

// Deployment trust bounds admission only. No publication authority or data
// revision is inferred from these records.
class ForwardIngress final : public QObject
{
    Q_OBJECT
public:
    explicit ForwardIngress(QObject *parent = nullptr);
    bool start(const AppConfig::ForwardIngressSettings &settings, QString *error);
    void stop();
    quint16 listeningPort() const { return m_server.serverPort(); }
    QPointer<integration::forward_::ForwardTlsSession> activeSession(
        QStringView nodeId) const;

private:
    void onPeer(transport::QtTlsFrameConnection *connection);

    transport::QtTlsFrameServer m_server;
    QHash<QByteArray, integration::forward_::TrustedForwardPeer> m_trustedPeers;
    QHash<QString, QPointer<integration::forward_::ForwardTlsSession>> m_activeNodes;
    quint64 m_nextEpoch = 1;
};

} // namespace powercommscada::app
