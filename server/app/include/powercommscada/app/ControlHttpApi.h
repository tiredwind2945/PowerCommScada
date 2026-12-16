#pragma once
#include "powercommscada/app/AppConfig.h"
#include "powercommscada/app/SecretProvider.h"
#include "powercommscada/app/SessionHttpSecurity.h"
#include "powercommscada/control/ControlService.h"
#include "powercommscada/identity/AuthenticationWorker.h"
#include <QMutex>
#include <QThreadPool>
namespace powercommscada::app {
struct ControlFeedbackReviewLocation {
    QString equipmentName, floorId, floorName;
};
class IControlHttpBackend {
public:
    virtual ~IControlHttpBackend() = default;
    virtual control::IControlRepository &repository() = 0;
    virtual std::optional<control::ControlActor> systemActor(QStringView,QStringView){return {};}
    virtual persistence::DbResult<void> recordRejected(const control::ControlActor &,QStringView project,QStringView targetId,QStringView commandId,QStringView action,QStringView reason,QStringView requestId) = 0;
    virtual persistence::DbResult<void> recordSceneStepRejected(const control::ControlActor &actor,QStringView project,
        const control::ControlTarget &originalTarget,QStringView commandId,QStringView reason,QStringView sceneId) {
        return recordRejected(actor,project,originalTarget.targetId,commandId,u"control.request",reason,sceneId);
    }
    virtual persistence::DbResult<std::optional<ControlFeedbackReviewLocation>> feedbackReviewLocation(
        const control::ControlActor &,const control::ControlCommand &) {
        return persistence::DbResult<std::optional<ControlFeedbackReviewLocation>>::success(std::nullopt);
    }
    // One bounded request phase uses a fresh identity/session/role snapshot.
    // The caller refreshes before final response/commit; no cross-request cache.
    virtual bool beginAuthorizationSnapshot(const control::ControlActor &,QStringView,const QDateTime &) { return true; }
    virtual bool authorize(const control::ControlActor &, QStringView permission,
        const control::ControlTarget &, QStringView project, const QDateTime &now) = 0;
};
using ControlHttpBackendFactory=std::function<std::unique_ptr<IControlHttpBackend>()>;
ControlHttpBackendFactory createMySqlControlHttpBackendFactory(AppConfig::IdentitySettings,
    std::shared_ptr<const ISecretProvider>);
class ControlHttpApi final {
public:
    static constexpr qsizetype MaximumInFlight=16;
    using RuntimeProvider=control::ControlService::RuntimeProvider;
    using Dispatch=std::function<QJsonObject(const control::ControlCommand &,std::function<bool()>)>;
    using RecoveryExchange=std::function<QJsonObject(const control::ControlCommand &,const QJsonObject &,std::function<bool()>)>;
    ControlHttpApi(identity::BoundedAuthenticationWorker &,AuthenticationHttpPolicy,
        ControlHttpBackendFactory, RuntimeProvider, Dispatch, bool enabled=false, bool protocolEnabled=false, bool automaticProtocolEnabled=false, bool releaseEnabled=false, RecoveryExchange recovery={}, bool typedProtocolEnabled=false, bool managedDirectEnabled=false);
    ~ControlHttpApi();
    QFuture<transport::HttpResponse> targets(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> patchTargets(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> patchOperation(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> targetPage(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> saveTargets(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> targetOperation(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> published(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> commands(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> request(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> sceneStep(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> approve(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> cancel(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> investigation(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> releaseRequest(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> releaseApprove(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> releaseOperation(const transport::HttpRequest &);
    bool reconcile(QString *error);
    void resume(); void stop();
    qsizetype inFlight()const; quint64 rejectedCount()const;
private:
    enum class Mode{PatchTargets,PatchOperation,TargetPage,Targets,Save,Operation,Published,Commands,Request,SceneStep,Approve,Cancel,Investigation,ReleaseRequest,ReleaseApprove,ReleaseOperation};
    QFuture<transport::HttpResponse> handle(const transport::HttpRequest &,Mode);
    identity::BoundedAuthenticationWorker &m_auth;
    AuthenticationHttpPolicy m_policy;
    ControlHttpBackendFactory m_backend;
    RuntimeProvider m_runtime;
    Dispatch m_dispatch;
    RecoveryExchange m_recovery;
    bool m_automaticProtocolEnabled=false,m_releaseEnabled=false;
    bool m_enabled=false, m_stopping=false, m_protocolEnabled=false,m_typedProtocolEnabled=false,m_managedDirectEnabled=false;
    QThreadPool m_pool;
    mutable QMutex m_mutex;
    qsizetype m_inFlight=0;quint64 m_rejected=0;
};
}
