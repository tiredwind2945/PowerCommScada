#pragma once
#include "powercommscada/app/AppConfig.h"
#include "powercommscada/app/AuthenticationHttpApi.h"
#include "powercommscada/app/ScopeRuntime.h"
#include "powercommscada/identity/AuthenticationWorker.h"
#include "powercommscada/project/PublicationTask.h"
#include <QThreadPool>
#include <QMutex>

namespace powercommscada::app {
class EquipmentScopeHttpApi final {
public:
    EquipmentScopeHttpApi(identity::BoundedAuthenticationWorker &,AuthenticationHttpPolicy,
        AppConfig::IdentitySettings,std::shared_ptr<const ISecretProvider>,std::shared_ptr<ScopeRuntime>,
        std::function<bool(const project::PublicationTask &)> recoverInstallation = {});
    ~EquipmentScopeHttpApi();
    QFuture<transport::HttpResponse> handle(const transport::HttpRequest &);
    void resume();
    void stop();
private:
    identity::BoundedAuthenticationWorker &m_auth;
    AuthenticationHttpPolicy m_policy;
    AppConfig::IdentitySettings m_settings;
    std::shared_ptr<const ISecretProvider>m_secrets;
    std::shared_ptr<ScopeRuntime>m_runtime;
    std::function<bool(const project::PublicationTask &)>m_recoverInstallation;
    QByteArray m_cursorKey;
    QThreadPool m_pool;QMutex m_mutex;int m_inFlight=0;bool m_stopping=false;
};
}
