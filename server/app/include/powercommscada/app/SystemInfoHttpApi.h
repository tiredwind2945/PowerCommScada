#pragma once
#include "powercommscada/app/SystemInfoService.h"
#include "powercommscada/app/SessionHttpSecurity.h"
#include "powercommscada/identity/AuthenticationWorker.h"
#include <atomic>
namespace powercommscada::app {
class SystemInfoHttpApi final {
public:
    SystemInfoHttpApi(identity::BoundedAuthenticationWorker &auth,SystemInfoService &service,
        std::function<QJsonObject()> cleanupStatus = {})
        :m_auth(auth),m_service(service),m_cleanupStatus(std::move(cleanupStatus)){}
    QFuture<transport::HttpResponse> read(const transport::HttpRequest &,bool metrics);
private:
    identity::BoundedAuthenticationWorker &m_auth;
    SystemInfoService &m_service;
    std::function<QJsonObject()> m_cleanupStatus;
    std::atomic_int m_inFlight{0};
};
}
