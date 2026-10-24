#pragma once
#include "AlarmPipeline.h"
#include "SessionHttpSecurity.h"
#include "ScopeReadAccess.h"
#include "powercommscada/identity/AuthenticationWorker.h"
#include <atomic>
namespace powercommscada::app {
using ObservationRecoveryInstallDispatcher=std::function<QFuture<persistence::DbResult<AlarmObservationInstallResult>>(
    QString,QString,QString,QString,QString,std::function<bool()>,QString,identity::audit::AuditContext)>;
class ObservationRecoveryHttpApi final {
public:
    ObservationRecoveryHttpApi(identity::BoundedAuthenticationWorker &,AuthenticationHttpPolicy,
        AppConfig::IdentitySettings,std::shared_ptr<const ISecretProvider>,ObservationRecoveryInstallDispatcher);
    ~ObservationRecoveryHttpApi();
    void setScopeReadAccess(ScopeReadAccess access){m_scope=std::move(access);}
    QFuture<transport::HttpResponse> prepare(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> operation(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> install(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> installation(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> boundaries(const transport::HttpRequest &);
    void stop();
    void resume();
private:
    enum class Action{Prepare,Operation,Install,Installation,Boundaries};
    QFuture<transport::HttpResponse> handle(const transport::HttpRequest &,Action);
    identity::BoundedAuthenticationWorker &m_auth;
    AuthenticationHttpPolicy m_policy;AppConfig::IdentitySettings m_settings;
    std::shared_ptr<const ISecretProvider> m_secrets;ObservationRecoveryInstallDispatcher m_install;
    ScopeReadAccess m_scope;QThreadPool m_pool;QMutex m_mutex;qsizetype m_inFlight=0;bool m_stopping=false;
    std::shared_ptr<std::atomic_bool> m_cancelled=std::make_shared<std::atomic_bool>(false);
};
}
