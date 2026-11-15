#pragma once

#include "powercommscada/app/AppConfig.h"
#include "powercommscada/identity/AuthorizationLeaseProof.h"
#include "powercommscada/identity/ForwardNodeTrust.h"
#include "powercommscada/transport/HttpTypes.h"
#include <QObject>
#include <QThreadPool>
#include <QTimer>

namespace powercommscada::app {
class ISecretProvider;

// The configured registrations remain an upper bound. SQL may withdraw trust,
// but cannot introduce a new endpoint, certificate or project through this cache.
class ForwardNodeTrustRuntime final : public QObject {
    Q_OBJECT
public:
    using RepositoryFactory = std::function<std::unique_ptr<identity::IForwardNodeTrustRepository>()>;
    ForwardNodeTrustRuntime(RepositoryFactory, QList<AppConfig::ForwardIngressSettings::Registration>,
        std::shared_ptr<const identity::AuthorizationLeaseProof>, QObject *parent = nullptr);
    ~ForwardNodeTrustRuntime() override;
    bool start(QString *error = nullptr);
    void stop();
    transport::OutboundGuard guard(QStringView nodeId) const;
    // Use this fence with ForwardNodeTrustService. Releasing it never reopens
    // cached evidence; only a later authoritative read can issue new guards.
    std::shared_ptr<void> authorizationMutation();
signals:
    void refreshed(bool available);
private:
    struct State;
    struct Loaded;
    Loaded load();
    bool install(Loaded, quint64 ticket);
    void reload();
    RepositoryFactory m_factory;
    std::unique_ptr<identity::IForwardNodeTrustRepository> m_workerRepository;
    QList<AppConfig::ForwardIngressSettings::Registration> m_registrations;
    std::shared_ptr<State> m_state;
    QThreadPool m_pool;
    QTimer m_timer;
    quint64 m_inFlightTicket = 0;
    bool m_workerStarted = false;
};

std::shared_ptr<ForwardNodeTrustRuntime> createMySqlForwardNodeTrustRuntime(
    const AppConfig::IdentitySettings &, std::shared_ptr<const ISecretProvider>,
    QList<AppConfig::ForwardIngressSettings::Registration>,
    std::shared_ptr<const identity::AuthorizationLeaseProof>);
}
