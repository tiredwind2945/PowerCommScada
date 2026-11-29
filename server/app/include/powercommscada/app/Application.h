#pragma once

#include "powercommscada/app/AppConfig.h"
#include "powercommscada/app/BusinessRuntimeProfile.h"
#include "powercommscada/app/HealthService.h"

#include <QObject>
#include <QDeadlineTimer>
#include <QSet>
#include <QTimer>
#include <QString>

#include <memory>
#include <mutex>
#include <powercomm/forwardwire/RuntimeBundleBudget.h>

namespace powercommscada::transport {
class IHttpTransport;
}
namespace powercommscada::identity {
class BoundedAuthenticationWorker;
}
namespace powercommscada::project {
class BoundedPublicationPreparationWorker;
class BoundedDraftArtifactWorker;
class IPackageRecoveryRuntimeGuard;
}
namespace powercommscada::app {
struct AuthenticationHttpPolicy;
class ISecretProvider;
class ScopeRuntime;
class ForwardNodeTrustRuntime;
class EquipmentScopeHttpApi;
class AuthenticationHttpApi;
class BusinessSelectionHttpApi;
class SystemInfoService;
class SystemInfoHttpApi;
class IdentityAdministrationHttpApi;
class AuditArchiveHttpApi;
class ProjectHttpApi;
class ScreenHttpApi;
class ScreenWebSocketApi;
class EquipmentHttpApi;
class EngineeringHttpApi;
class ControlHttpApi;
class AutomaticScenePipeline;
class ControlFeedbackPipeline;
class ForwardingHttpApi;
class CalculationHttpApi;
class CalculationRuntime;
class CalculatedPointWebSocketApi;
class CalculationHistoryWriter;
class DerivedOutputCoordinator;
class ObservationRecoveryHttpApi;
class CalculatedAlarmPipeline;
class AlarmHttpApi;
class AlarmPipeline;
class WebShellHttpApi;
class ForwardIngress;
class ForwardConnectionJournal;
class ForwardNetworkObservations;
class AuditJournal;
class HttpPerformanceMonitor;
struct RecoveryRuntimeState;
class PointCheckpointService;
struct PartitionHistoryMetrics;
class PublicationDispatchService;
class PublicationBatchService;
class PublicationBatchHttpApi;
class RealtimePointHttpApi;
class RealtimePointSetHttpApi;
class RealtimePointSetWebSocketApi;
class RuntimeCatalogHttpApi;
class PointDiagnosticsHttpApi;
class HistoryQueryHttpApi;
class ReportHttpApi;
class EventHistoryRecoveryService;
class RealtimePointWebSocketApi;
}
namespace powercommscada::history { class HistoryBatchQueue; }

namespace powercommscada::app {

/// 组合根：装配配置、传输与业务模块，并管理启动 / 停止顺序。
///
/// 需求约束（REQ-CPP-05）：所有依赖经此处注入，业务模块不自行查找全局对象，
/// 也不引入可任意访问协议、SQL、页面的全局万能 Manager。
class Application : public QObject
{
    Q_OBJECT

public:
    explicit Application(AppConfig config, QObject *parent = nullptr);
    ~Application() override;

    /// 注册路由并绑定监听。失败返回 false 并给出可读原因，调用方应非零退出。
    bool start(QString *error);

    /// 优雅停止（REQ-REL-01）：先停止接受新的外部请求，再释放业务模块资源。
    /// 可重复调用；停止后需重新 start() 才能恢复服务。
    void stop();

    // Owning thread only, on a running instance. Permanently fences this
    // Application, even on failure; no automatic resume or activation.
    std::shared_ptr<project::IPackageRecoveryRuntimeGuard> stopForRecovery(
        QDeadlineTimer deadline,QString *error);

    /// 实际监听端口；未运行时为 0。
    quint16 listeningPort() const;
    quint16 forwardListeningPort() const;

signals:
    // Emitted only after a trusted, durable first business selection. The host
    // rebuilds this composition after the selection response has been delivered.
    void businessRuntimeRestartRequested();

private:
    bool startRecoveryReview(QString *error);
    void startRuntimeJournals();
    void stopServices();
    void stopNetworkJournal();
    void registerRoutes();
    void registerRealtimeRoutes(const QSet<QString> &allowedOrigins);
    void registerRealtimeHealthChecks();
    void registerHistoryRoutes(const QSet<QString> &allowedOrigins);
    void registerHistorySelectionRoutes();
    void registerHistoryBatchHealthCheck();
    void registerCalculationHistoryHealthCheck();
    void registerAlarmRoutes(const AuthenticationHttpPolicy &policy);
    void registerAlarmObservationRecoveryRoutes(const AuthenticationHttpPolicy &policy);
    void registerCalculatedAlarmHealthCheck();
    void stopPointCheckpoints();
    void stopHistoryBatches();

    AppConfig m_config;
    BusinessRuntimeProfile m_businessProfile;
    bool m_businessRestartRequested = false;
    HealthService m_health;
    std::unique_ptr<transport::IHttpTransport> m_transport;
    std::shared_ptr<const ISecretProvider> m_secrets;
    std::shared_ptr<ScopeRuntime> m_scopeRuntime;
    std::shared_ptr<ForwardNodeTrustRuntime> m_nodeTrustRuntime;
    QMetaObject::Connection m_scopeInvalidationConnection,m_scopeBindingsConnection,m_scopeActivationConnection;
    QMetaObject::Connection m_scopeLeaseConnection;
    std::unique_ptr<EquipmentScopeHttpApi> m_equipmentScopeHttpApi;
    bool m_scopeTransportWrapped=false;
    std::unique_ptr<identity::BoundedAuthenticationWorker> m_authentication;
    std::unique_ptr<project::BoundedPublicationPreparationWorker> m_publicationPreparation;
    std::unique_ptr<project::BoundedDraftArtifactWorker> m_draftArtifacts;
    std::shared_ptr<std::mutex> m_businessCommitGate = std::make_shared<std::mutex>();
    std::unique_ptr<BusinessSelectionHttpApi> m_businessSelectionHttpApi;
    std::unique_ptr<SystemInfoService> m_systemInfoService;
    std::unique_ptr<SystemInfoHttpApi> m_systemInfoHttpApi;
    std::unique_ptr<AuthenticationHttpApi> m_authenticationHttpApi;
    std::unique_ptr<IdentityAdministrationHttpApi> m_identityAdministrationHttpApi;
    std::unique_ptr<AuditArchiveHttpApi> m_auditArchiveHttpApi;
    std::unique_ptr<ProjectHttpApi> m_projectHttpApi;
    std::unique_ptr<ScreenHttpApi> m_screenHttpApi;
    std::unique_ptr<ScreenWebSocketApi> m_screenWebSocketApi;
    std::unique_ptr<ControlHttpApi> m_controlHttpApi;
    std::unique_ptr<AutomaticScenePipeline> m_automaticScenes;
    std::unique_ptr<ControlFeedbackPipeline> m_controlFeedback;
    std::unique_ptr<EquipmentHttpApi> m_equipmentHttpApi;
    std::unique_ptr<EngineeringHttpApi> m_engineeringHttpApi;
    std::unique_ptr<ForwardingHttpApi> m_forwardingHttpApi;
    std::unique_ptr<CalculationHttpApi> m_calculationHttpApi;
    std::unique_ptr<CalculationRuntime> m_calculationRuntime;
    std::unique_ptr<CalculatedPointWebSocketApi> m_calculatedPointWebSocketApi;
    std::unique_ptr<CalculationHistoryWriter> m_calculationHistoryWriter;
    std::unique_ptr<DerivedOutputCoordinator> m_derivedOutputs;
    std::unique_ptr<ObservationRecoveryHttpApi> m_observationRecoveryHttpApi;
    std::unique_ptr<CalculatedAlarmPipeline> m_calculatedAlarms;
    std::unique_ptr<AlarmHttpApi> m_alarmHttpApi;
    std::unique_ptr<AlarmPipeline> m_alarmPipeline;
    QMetaObject::Connection m_alarmBoundaryConnection, m_alarmBatchConnection, m_alarmStateConnection;
    std::unique_ptr<WebShellHttpApi> m_webShellHttpApi;
    std::unique_ptr<ForwardConnectionJournal> m_connectionJournal;
    std::unique_ptr<AuditJournal> m_networkJournal;
    std::unique_ptr<ForwardNetworkObservations> m_networkObservations;
    QTimer m_networkTimer;
    std::unique_ptr<AuditJournal> m_runtimeAuditJournal;
    std::unique_ptr<AuditJournal> m_performanceJournal;
    std::shared_ptr<HttpPerformanceMonitor> m_httpPerformance;
    QTimer m_performanceTimer;
    std::unique_ptr<ForwardIngress> m_forwardIngress;
    std::unique_ptr<PointCheckpointService> m_pointCheckpointService;
    std::unique_ptr<history::HistoryBatchQueue> m_historyBatchQueue;
    std::shared_ptr<PartitionHistoryMetrics> m_partitionHistoryMetrics;
    QMetaObject::Connection m_historyBatchConnection;
    std::unique_ptr<PublicationDispatchService> m_publicationDispatch;
    std::shared_ptr<PowerComm::ForwardWire::RuntimeBundleBudget> m_partitionBudget;
    std::unique_ptr<PublicationBatchService> m_publicationBatches;
    std::unique_ptr<PublicationBatchHttpApi> m_publicationBatchHttpApi;
    std::unique_ptr<RealtimePointHttpApi> m_realtimePointHttpApi;
    std::unique_ptr<RealtimePointSetHttpApi> m_realtimePointSetHttpApi;
    std::unique_ptr<RealtimePointSetWebSocketApi> m_realtimePointSetWebSocketApi;
    std::unique_ptr<RuntimeCatalogHttpApi> m_runtimeCatalogHttpApi;
    std::unique_ptr<PointDiagnosticsHttpApi> m_pointDiagnosticsHttpApi;
    std::unique_ptr<HistoryQueryHttpApi> m_historyQueryHttpApi;
    std::unique_ptr<ReportHttpApi> m_reportHttpApi;
    std::unique_ptr<EventHistoryRecoveryService> m_eventHistoryRecovery;
    std::unique_ptr<EventHistoryRecoveryService> m_alarmEventRecovery;
    std::unique_ptr<RealtimePointWebSocketApi> m_realtimePointWebSocketApi;
    bool m_businessProfileBound = false;
    bool m_routesRegistered = false;
    bool m_controlStartupReconciled = false;
    bool m_started = false;
    std::shared_ptr<RecoveryRuntimeState> m_recoveryRuntime;
    QStringList m_stopIssues;
};

}  // namespace powercommscada::app
