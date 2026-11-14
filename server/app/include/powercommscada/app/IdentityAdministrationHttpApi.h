#pragma once
#include "powercommscada/app/SessionHttpSecurity.h"
#include "powercommscada/identity/AuthenticationWorker.h"

namespace powercommscada::app {
class IdentityAdministrationHttpApi final {
public:
    IdentityAdministrationHttpApi(identity::BoundedAuthenticationWorker &worker,
        AuthenticationHttpPolicy policy,bool archiveReadsEnabled=false);
    QFuture<transport::HttpResponse> read(const transport::HttpRequest &request);
    QFuture<transport::HttpResponse> mutate(const transport::HttpRequest &request);
private:
    QFuture<transport::HttpResponse> dispatch(const transport::HttpRequest &request, bool mutation);
    identity::BoundedAuthenticationWorker &m_worker;
    AuthenticationHttpPolicy m_policy;
    bool m_archiveReadsEnabled=false;
};
}
