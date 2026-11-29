#include "powercommscada/app/Application.h"
#include "powercommscada/app/AuthenticationComposition.h"
#include "powercommscada/app/AuthenticationHttpApi.h"
#include "powercommscada/app/SessionHttpSecurity.h"
#include "powercommscada/identity/AuthorizationLeaseProof.h"
#include "powercommscada/transport/IHttpTransport.h"
#include <QJsonArray>
#include <QJsonDocument>

namespace powercommscada::app {
// This deliberately has no call to registerModules/registerRoutes. Even a
// database containing unfinished execution records can only serve identity.
bool Application::startRecoveryReview(QString *error)
{
    if (!m_config.identity.enabled || m_config.identity.bootstrapDefaultAdministrator
        || m_config.forwardIngress.enabled || m_config.controlEnabled
        || m_config.recoveryReview.requestId.isEmpty() || m_config.businessPresentation.isEmpty()) {
        if(error)*error=QStringLiteral("RECOVERY_REVIEW_CONFIGURATION_INVALID");
        return false;
    }
    if (!m_authentication)
        m_authentication = createMySqlAuthenticationWorker(m_config.identity, m_secrets, error);
    if(!m_authentication||!m_authentication->start(error))return false;
    if (!m_routesRegistered) {
        AuthenticationHttpPolicy policy;
        for(const auto &origin:m_config.identity.allowedOrigins)policy.allowedOrigins.insert(origin);
        m_authenticationHttpApi=std::make_unique<AuthenticationHttpApi>(
            *m_authentication,policy,TrustedRequestSource{},QString{},QString{},9300,false,
            identity::audit::AuditEventRecorder{},QSet<QString>{});
        const QJsonObject review{{"schemaVersion",1},{"phase","pending_activation"},
            {"generationId",m_config.recoveryReview.generationId},{"requestId",m_config.recoveryReview.requestId},
            {"dataRestored",true},{"activationEligible",false},{"localBusinessReady",false},
            {"nodesState","not_verified"}};
        const auto identityResponse=[review](transport::HttpResponse response){
            if(response.status==200){
                auto value=QJsonDocument::fromJson(response.body).object();
                value.insert("availableWorkspaces",QJsonArray{});
                value.insert("recovery",review);
                response.body=QJsonDocument(value).toJson(QJsonDocument::Compact);
            }
            return response;
        };
        m_transport->addAsyncRoute("POST","/api/v1/auth/login",[this,identityResponse](const auto &request){
            return m_authenticationHttpApi->login(request).then(QtFuture::Launch::Sync,identityResponse);
        });
        m_transport->addAsyncRoute("GET","/api/v1/auth/me",[this,identityResponse](const auto &request){
            return m_authenticationHttpApi->currentSession(request).then(QtFuture::Launch::Sync,identityResponse);
        });
        m_transport->addAsyncRoute("POST","/api/v1/auth/logout",[this](const auto &request){
            return m_authenticationHttpApi->logout(request);
        });
        m_transport->addAsyncRoute("GET","/api/v1/recovery/status",[this,review](const auto &request){
            // Only a currently valid source account may read this generic phase.
            // No node/configuration contents or maintenance authority are exposed.
            return m_authenticationHttpApi->currentSession(request).then(QtFuture::Launch::Sync,
                [review](transport::HttpResponse response){
                    if(response.status==200)response.body=QJsonDocument(review).toJson(QJsonDocument::Compact);
                    return response;
                });
        });
        m_health.addCheck("recovery-identity",[proof=m_authentication->authorizationLeaseProof()]{
            return HealthCheckResult{proof&&proof->usable()?QStringLiteral("ok"):QStringLiteral("failed"),
                QStringLiteral("待启用身份服务；业务保持停止")};
        });
        m_health.addCheck("transport",[this]{return HealthCheckResult{
            m_transport->boundPort()?QStringLiteral("ok"):QStringLiteral("failed"),QStringLiteral("恢复核对入口")};});
        m_transport->addRoute("GET","/api/v1/health",[this](const auto &){
            auto value=m_health.buildReport();
            value.insert("business",m_config.businessPresentation);
            value.insert("runtimeMode","recovery_review");
            value.insert("businessState","pending_activation");
            value.insert("generationId",m_config.recoveryReview.generationId);
            value.insert("activationEligible",false);
            auto response=transport::HttpResponse::json(value);session_http::disableCaching(&response);return response;
        });
        m_routesRegistered = true;
    }
    if (!m_transport->listen(m_config.http.listenAddress, m_config.http.port, error))
        return false;
    m_started=true;
    return true;
}
}
