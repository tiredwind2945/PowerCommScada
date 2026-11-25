#pragma once
#include "powercommscada/app/AuthenticationHttpApi.h"
#include "powercommscada/app/DeploymentBusinessStore.h"
#include "powercommscada/app/InstanceConfigurationStore.h"
#include "powercommscada/persistence/DbContracts.h"
#include <QThreadPool>
#include <atomic>
#include <mutex>

namespace powercommscada::app {
class BusinessSelectionHttpApi final {
public:
    using UnconfiguredGuard = std::function<persistence::DbResult<bool>(const std::function<void()> &)>;
    BusinessSelectionHttpApi(identity::BoundedAuthenticationWorker &, AuthenticationHttpPolicy,
        QString directory, QString instanceId, std::shared_ptr<std::mutex> commitGate,
        QString runtimeBusiness = {}, std::function<void(const QString &)> activationRequested = {},
        UnconfiguredGuard unconfiguredGuard = {}, bool sqliteInstance = false, QString runtimeVersion = {});
    ~BusinessSelectionHttpApi();
    QFuture<transport::HttpResponse> read(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> initialize(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> reselect(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> operation(const transport::HttpRequest &);
    // Called from the bounded engineering worker. Failure is a nonmatching sentinel,
    // never permission to create an arbitrary business while storage is unavailable.
    QString fixedBusiness() const;
    void stop();
    int inFlight() const {return m_inFlight.load();}
    quint64 rejectedCount() const {return m_rejected.load();}
private:
    QFuture<transport::HttpResponse> handle(const transport::HttpRequest &, int mode);
    identity::BoundedAuthenticationWorker &m_auth;
    AuthenticationHttpPolicy m_policy;
    DeploymentBusinessStore m_store;
    std::unique_ptr<InstanceConfigurationStore> m_instance;
    QString m_runtimeVersion;
    DeploymentBusinessStore::Result readStore() const;
    QString m_instanceId;
    std::shared_ptr<std::mutex> m_commitGate;
    QString m_runtimeBusiness;
    std::function<void(const QString &)> m_activationRequested;
    UnconfiguredGuard m_unconfiguredGuard;
    QThreadPool m_pool;
    std::atomic<int> m_inFlight{0};
    std::atomic<quint64> m_rejected{0};
    std::atomic_bool m_stopping{false};
};
}
