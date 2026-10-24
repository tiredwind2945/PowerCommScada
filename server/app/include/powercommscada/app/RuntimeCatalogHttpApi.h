#pragma once
#include "powercommscada/app/ScopeReadAccess.h"
#include "powercommscada/app/AppConfig.h"
#include "powercommscada/app/SecretProvider.h"
#include "powercommscada/app/SessionHttpSecurity.h"
#include "powercommscada/identity/AuthenticationWorker.h"
#include "powercommscada/project/RuntimeCatalog.h"
#include <QMutex>
#include <QThreadPool>

namespace powercommscada::app {
using RuntimeCatalogBackendFactory = std::function<std::unique_ptr<project::IRuntimeCatalogRepository>()>;
RuntimeCatalogBackendFactory createMySqlRuntimeCatalogBackendFactory(
    AppConfig::IdentitySettings settings, std::shared_ptr<const ISecretProvider> secrets);
class RuntimeCatalogHttpApi final {
public:
    void setScopeReadAccess(ScopeReadAccess access) { m_scopeAccess = std::move(access); }
    static constexpr qsizetype MaximumInFlight = 16;
    static constexpr qsizetype MaximumScannedProjects = 1000;
    static constexpr qsizetype MaximumResponseBytes = 2 * 1024 * 1024;
    RuntimeCatalogHttpApi(identity::BoundedAuthenticationWorker &auth, RuntimeCatalogBackendFactory backend);
    ~RuntimeCatalogHttpApi();
    QFuture<transport::HttpResponse> projects(const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> channels(const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> points(const transport::HttpRequest &request);
    void resume();
    void stop();
    qsizetype inFlight() const;
    quint64 rejectedCount() const;
private:
    ScopeReadAccess m_scopeAccess;
    QFuture<transport::HttpResponse> handle(const transport::HttpRequest &request, int kind);
    identity::BoundedAuthenticationWorker &m_auth;
    RuntimeCatalogBackendFactory m_backend;
    mutable QMutex m_mutex;
    QThreadPool m_pool;
    qsizetype m_inFlight = 0;
    quint64 m_rejected = 0;
    bool m_stopping = false;
};
}
