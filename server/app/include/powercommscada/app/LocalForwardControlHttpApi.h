#pragma once

#include "powercommscada/app/LocalForwardWorker.h"
#include "powercommscada/app/SessionHttpSecurity.h"
#include "powercommscada/identity/AuthenticationWorker.h"
#include <mutex>

namespace powercommscada::app {
class LocalForwardControlHttpApi final : public QObject {
public:
    using Action=LocalForwardControlConfig::Action;
    LocalForwardControlHttpApi(identity::BoundedAuthenticationWorker &,LocalForwardWorker &,
        AuthenticationHttpPolicy,std::shared_ptr<std::mutex> commitFence);
    QFuture<transport::HttpResponse> handle(const transport::HttpRequest &,Action);
private:
    identity::BoundedAuthenticationWorker &m_auth;
    LocalForwardWorker &m_worker;
    AuthenticationHttpPolicy m_policy;
    std::shared_ptr<std::mutex> m_commitFence;
};
}
