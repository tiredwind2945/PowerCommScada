#pragma once

#include "powercommscada/integration/forward/ConfigPublication.h"
#include "powercommscada/integration/forward/ForwardSessionGuard.h"
#include "powercommscada/transport/QtTlsFrameServer.h"

#include <QObject>
#include <QTimer>

#include <functional>
#include <optional>

namespace powercommscada::integration::forward_ {

struct TrustedForwardPeer
{
    RegisteredForwardNode registration;
    QSet<QString> requiredCapabilities;
    QSet<QString> requiredValueKinds;
    QSet<QString> requiredSourceProtocols;
    QHash<QString, QString> trustedConfigRevisions;
};

// Binds an encrypted certificate to a trusted node record before accepting
// ForwardHello. PeerResolver must use a bounded in-memory trust view, not run
// synchronous SQL in the socket callback. The publication caller still owns
// user authorization and jobs.
class ForwardTlsSession final : public QObject
{
    Q_OBJECT
public:
    using PeerResolver = std::function<std::optional<TrustedForwardPeer>(QByteArrayView)>;
    ForwardTlsSession(transport::QtTlsFrameConnection *connection,
                      PeerResolver resolver, quint64 sessionEpoch,
                      QObject *parent = nullptr);
    const ForwardWelcome *welcome() const { return m_guard.welcome(); }
    const QSet<QString> &capabilities() const { return m_hello.capabilities; }
    bool sendPrepare(const PrepareForwardConfig &request);
    bool sendActivate(const ForwardConfigContext &context);
    void revoke() { close(); }

signals:
    void admitted();
    void configResultReceived(const ForwardConfigResult &result);
    void closed();

private:
    enum class Stage { Hello, Ready, Preparing, Prepared, Activating,
                       ActualUnknown, Closed };
    void receive(const QByteArray &payload);
    void close();
    bool matchingContext(const ForwardConfigContext &context) const;

    transport::QtTlsFrameConnection *m_connection = nullptr;
    PeerResolver m_resolver;
    quint64 m_sessionEpoch = 0;
    ForwardSessionGuard m_guard;
    ForwardHello m_hello;
    ForwardConfigContext m_pending;
    Stage m_stage = Stage::Hello;
    QTimer m_helloDeadline;
};

} // namespace powercommscada::integration::forward_
