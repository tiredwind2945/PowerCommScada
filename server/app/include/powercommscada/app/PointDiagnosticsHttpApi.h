#pragma once
#include "powercommscada/app/ScopeReadAccess.h"

#include "powercommscada/app/RuntimeCatalogHttpApi.h"
#include "powercommscada/diagnostics/PointDiagnostics.h"

namespace powercommscada::app {
class ForwardIngress;

// Copies connection observations on the ingress thread with a bounded wait.
diagnostics::RuntimeObservation readPointDiagnosticRuntime(
    ForwardIngress *ingress, QStringView projectId, QStringView nodeId);

class PointDiagnosticsHttpApi final {
public:
    void setScopeReadAccess(ScopeReadAccess access) { m_scopeAccess = std::move(access); }
    static constexpr qsizetype MaximumInFlight = 16;
    static constexpr qsizetype MaximumResponseBytes = 128 * 1024;
    PointDiagnosticsHttpApi(identity::BoundedAuthenticationWorker &auth,
        RuntimeCatalogBackendFactory backend,
        diagnostics::PointDiagnosticsService::RuntimeProvider runtime);
    ~PointDiagnosticsHttpApi();
    QFuture<transport::HttpResponse> point(const transport::HttpRequest &request);
    void resume();
    void stop();
    qsizetype inFlight() const;
    quint64 rejectedCount() const;
private:
    ScopeReadAccess m_scopeAccess;
    identity::BoundedAuthenticationWorker &m_auth;
    RuntimeCatalogBackendFactory m_backend;
    diagnostics::PointDiagnosticsService::RuntimeProvider m_runtime;
    mutable QMutex m_mutex;
    QThreadPool m_pool;
    qsizetype m_inFlight = 0;
    quint64 m_rejected = 0;
    bool m_stopping = false;
};
} // namespace powercommscada::app
