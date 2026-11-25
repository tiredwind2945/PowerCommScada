#include "powercommscada/app/BusinessSelectionHttpApi.h"
#include "powercommscada/app/InstanceRequestFence.h"
#include "powercommscada/app/SystemInfoService.h"
#include "powercommscada/app/SystemInfoHttpApi.h"
#include <QFileInfo>
#include "powercommscada/app/CalculatedAlarmPipeline.h"
#include "powercommscada/app/PublicationBatchService.h"
#include "powercommscada/app/PublicationBatchHttpApi.h"
#include "powercommscada/app/ObservationRecoveryHttpApi.h"
#include "powercommscada/app/DerivedOutputCoordinator.h"
#include "powercommscada/app/CalculationHistoryWriter.h"
#include "powercommscada/app/CalculatedPointWebSocketApi.h"
#include "powercommscada/app/ForwardConnectionJournal.h"
#include "powercommscada/app/ForwardNetworkJournal.h"
#include "powercommscada/app/ProtocolEventAudit.h"
#include "powercommscada/app/AuditJournal.h"
#include "powercommscada/app/AuditArchiveHttpApi.h"
#include "powercommscada/persistence/mysql/MySqlAuditRepository.h"
#include "powercommscada/app/HttpPerformanceMonitor.h"
#include "powercommscada/app/Application.h"
#include "powercommscada/app/ScopeRuntime.h"
#include "powercommscada/app/ForwardNodeTrustRuntime.h"
#include <QScopeGuard>
#include <QElapsedTimer>
#include "powercommscada/app/EquipmentScopeHttpApi.h"
#include "powercommscada/project/IPackageRecoveryRuntimeGuard.h"
#include <atomic>
#include <QThread>
#include "powercommscada/app/AuthenticationComposition.h"
#include "powercommscada/app/AuthenticationHttpApi.h"
#include "powercommscada/app/IdentityAdministrationHttpApi.h"
#include "powercommscada/app/ProjectHttpApi.h"
#include "powercommscada/app/ScreenHttpApi.h"
#include "powercommscada/app/ScreenWebSocketApi.h"
#include "powercommscada/app/AlarmHttpApi.h"
#include "powercommscada/app/AlarmPipeline.h"
#include "powercommscada/app/AlarmEventComposition.h"
#include "powercommscada/app/DraftArtifactComposition.h"
#include "powercommscada/app/EventInputComposition.h"
#include "powercommscada/app/SecretProvider.h"
#include "powercommscada/app/ForwardIngress.h"
#include "powercommscada/integration/forward/RuntimeModelValidator.h"
#include "powercommscada/app/PointCheckpointService.h"
#include "powercommscada/history/HistoryBatchProcessor.h"
#include "powercommscada/app/PartitionHistoryComposition.h"
#include "powercommscada/history/HistoryBatchQueue.h"
#include "powercommscada/app/PublicationComposition.h"
#include "powercommscada/app/PublicationDispatchService.h"
#include "powercommscada/app/RealtimePointHttpApi.h"
#include "powercommscada/app/RealtimePointSetHttpApi.h"
#include "powercommscada/app/RealtimePointSetWebSocketApi.h"
#include "powercommscada/app/RuntimeCatalogHttpApi.h"
#include "powercommscada/app/HistoryQueryHttpApi.h"
#include "powercommscada/app/ReportHttpApi.h"
#include "powercommscada/app/HistoryReadComposition.h"
#include "powercommscada/app/RecoveryObservationComposition.h"
#include "powercommscada/app/HistoryEventComposition.h"
#include "powercommscada/app/RealtimePointWebSocketApi.h"
#include "powercommscada/app/WebShellHttpApi.h"

#include "powercommscada/transport/IHttpTransport.h"
#include "powercommscada/transport/QtHttpTransport.h"

#include "powercommscada/alarm/Module.h"
#include "powercommscada/control/Module.h"
#include "powercommscada/diagnostics/Module.h"
#include "powercommscada/equipment/Module.h"
#include "powercommscada/app/EquipmentHttpApi.h"
#include "powercommscada/app/EngineeringHttpApi.h"
#include "powercommscada/app/ControlHttpApi.h"
#include "powercommscada/app/AutomaticScenePipeline.h"
#include "powercommscada/app/ControlFeedbackPipeline.h"
#include "powercommscada/app/PointDiagnosticsHttpApi.h"
#include "powercommscada/app/ControlForwardBridge.h"
#include "powercommscada/app/ForwardingHttpApi.h"
#include "powercommscada/app/CalculationHttpApi.h"
#include "powercommscada/app/CalculationRuntime.h"
#include "powercommscada/app/PointEvidenceDispatch.h"
#include "powercommscada/app/HistoryInputRouting.h"
#include "powercommscada/app/CalculationComposition.h"
#include "powercommscada/event/Module.h"
#include "powercommscada/history/Module.h"
#include "powercommscada/report/Module.h"
#include "powercommscada/identity/Module.h"
#include "powercommscada/integration/forward/Module.h"
#include "powercommscada/integration/powercore/Module.h"
#include "powercommscada/persistence/Module.h"
#include "powercommscada/project/Module.h"
#include "powercommscada/realtime/Module.h"
#include "powercommscada/persistence/mysql/MySqlLogicalPointRepository.h"
#include "powercommscada/persistence/mysql/MySqlProjectRepository.h"
#include "powercommscada/persistence/mysql/MySqlPointCheckpointRepository.h"
#include "powercommscada/persistence/mysql/MySqlHistorySampleRepository.h"
#include "powercommscada/rules/Module.h"
#include "powercommscada/screens/Module.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QLoggingCategory>
#include <QThreadStorage>
#include <QUuid>

#include <array>
#include <utility>

Q_LOGGING_CATEGORY(lcApp, "scada.app")

namespace powercommscada::app {
struct RecoveryRuntimeState {
    std::atomic_bool alive{true},fenced{false},ready{false};
};
namespace {
class RecoveryRuntimeGuard final:public project::IPackageRecoveryRuntimeGuard {
    std::weak_ptr<RecoveryRuntimeState> m_state;
    QDeadlineTimer m_deadline;QByteArray m_locator;
public:
    RecoveryRuntimeGuard(std::weak_ptr<RecoveryRuntimeState> state,QDeadlineTimer deadline,QByteArray locator)
        :m_state(std::move(state)),m_deadline(deadline),m_locator(std::move(locator)){}
    persistence::DbResult<void> check(QByteArrayView expected)const override{
        const auto state=m_state.lock();
        if(state&&state->alive.load()&&state->fenced.load()&&state->ready.load()&&!m_deadline.hasExpired()
            &&QByteArrayView(m_locator)==expected)return persistence::DbResult<void>::success();
        return persistence::DbResult<void>::failure({persistence::DbErrorCode::Conflict,
            QStringLiteral("应用恢复维护门禁不可用"),QStringLiteral("RECOVERY_RUNTIME_GUARD_INVALID"),false});
    }
};

/// 所有业务接口统一挂在 /api/v1 之下（C-API-01）。
const QString kHealthPath = QStringLiteral("/api/v1/health");
const QString kLoginPath = QStringLiteral("/api/v1/auth/login");
const QString kCurrentSessionPath = QStringLiteral("/api/v1/auth/me");
const QString kLogoutPath = QStringLiteral("/api/v1/auth/logout");
const QString kPasswordChangePath = QStringLiteral("/api/v1/auth/password");
const QString kUserLookupPath = QStringLiteral("/api/v1/iam/users");
const QString kProjectDirectoryPath = QStringLiteral("/api/v1/projects");
const QString kPublicationTaskPath = QStringLiteral("/api/v1/publication-tasks");
const QString kActivationTaskPath = QStringLiteral("/api/v1/activation-tasks");
const QString kPublicationSourcePath = QStringLiteral("/api/v1/publication-sources");
const QString kDraftArtifactPath = QStringLiteral("/api/v1/draft-artifacts");
const QString kDraftRevisionPath = QStringLiteral("/api/v1/draft-revisions");
const QString kDraftChannelPath = QStringLiteral("/api/v1/draft-channels");
const QString kDraftChannelRevisionPath =
    QStringLiteral("/api/v1/draft-channels/revision");
const QString kDraftPointPath = QStringLiteral("/api/v1/draft-points");
const QString kDraftPointListPath = QStringLiteral("/api/v1/draft-points/list");
const QString kDraftPointRevisionPath =
    QStringLiteral("/api/v1/draft-points/revision");
const QString kRealtimePointPath = QStringLiteral("/api/v1/realtime/points/latest");
const QString kHistoryPointPath = QStringLiteral("/api/v1/history/points");
const QString kHistoryTrendsPath = QStringLiteral("/api/v1/history/trends");
const QString kRealtimeSubscribePath =
    QStringLiteral("/api/v1/realtime/points/subscribe");
const QString kPublicationDispatchPath =
    QStringLiteral("/api/v1/publication-tasks/dispatch");
using CheckpointRepository = persistence::mysql::MySqlPointCheckpointRepository;
using CheckpointConnection =
    persistence::DbResult<std::unique_ptr<CheckpointRepository>>;

CheckpointConnection connectCheckpointRepository(
    const AppConfig::IdentitySettings &settings,
    const std::shared_ptr<const ISecretProvider> &secrets)
{
    if (!settings.enabled || !secrets)
        return CheckpointConnection::failure({
            persistence::DbErrorCode::Unavailable,
            QStringLiteral("实时检查点需要身份数据库连接"),
            QStringLiteral("POINT_CHECKPOINT_DATABASE_UNCONFIGURED"), false});
    QString password;
    if (!settings.mysql.allowEmptyPassword) {
        const auto secret = secrets->resolve(settings.mysql.passwordSecretRef);
        if (!secret.succeeded())
            return CheckpointConnection::failure({
                persistence::DbErrorCode::Unavailable,
                QStringLiteral("无法解析检查点数据库口令引用"),
                QStringLiteral("POINT_CHECKPOINT_SECRET_UNAVAILABLE"), true});
        password = QString::fromUtf8(secret.value->bytes());
    }
    persistence::mysql::MySqlProbeConfig connection;
    connection.host = settings.mysql.host;
    connection.port = settings.mysql.port;
    connection.databaseName = settings.mysql.databaseName;
    connection.username = settings.mysql.username;
    connection.connectOptions = settings.mysql.connectOptions;
    auto repository = CheckpointRepository::connect(connection, password);
    password.fill(QChar{});
    password.clear();
    return repository;
}

persistence::DbResult<std::unique_ptr<persistence::mysql::MySqlHistorySampleRepository>>
connectHistoryRepository(
    const AppConfig::IdentitySettings &settings,
    QStringView password)
{
    using Repository = persistence::mysql::MySqlHistorySampleRepository;
    using Result = persistence::DbResult<std::unique_ptr<Repository>>;
    if (!settings.enabled)
        return Result::failure({persistence::DbErrorCode::Unavailable,
            QStringLiteral("历史样本需要身份数据库连接"),
            QStringLiteral("HISTORY_DATABASE_UNCONFIGURED"), false});
    persistence::mysql::MySqlProbeConfig connection;
    connection.host = settings.mysql.host;
    connection.port = settings.mysql.port;
    connection.databaseName = settings.mysql.databaseName;
    connection.username = settings.mysql.username;
    connection.connectOptions = settings.mysql.connectOptions;
    return Repository::connect(connection, password);
}

persistence::DbResult<std::unique_ptr<persistence::mysql::MySqlHistorySampleRepository>>
connectHistoryRepository(
    const AppConfig::IdentitySettings &settings,
    const std::shared_ptr<const ISecretProvider> &secrets)
{
    using Result = persistence::DbResult<std::unique_ptr<persistence::mysql::MySqlHistorySampleRepository>>;
    if (!settings.enabled || !secrets)
        return Result::failure({persistence::DbErrorCode::Unavailable,
            QStringLiteral("历史样本需要身份数据库连接"),
            QStringLiteral("HISTORY_DATABASE_UNCONFIGURED"), false});
    QString password;
    if (!settings.mysql.allowEmptyPassword) {
        const auto secret = secrets->resolve(settings.mysql.passwordSecretRef);
        if (!secret.succeeded())
            return Result::failure({persistence::DbErrorCode::Unavailable,
                QStringLiteral("无法解析历史数据库口令引用"),
                QStringLiteral("HISTORY_SECRET_UNAVAILABLE"), true});
        password = QString::fromUtf8(secret.value->bytes());
    }
    auto repository = connectHistoryRepository(settings, QStringView{password});
    password.fill(QChar{});
    password.clear();
    return repository;
}

struct HistoryWorkerRepositories {
    std::unique_ptr<persistence::mysql::MySqlHistorySampleRepository> history;
    QByteArray credentialFingerprint;
    const QByteArray salt = QUuid::createUuid().toRfc4122();
};
struct HistoryWorkerState {
    QHash<QString, std::shared_ptr<history::HistoryBatchProcessor>> processors;
    // The pool owns the connections through thread-local storage, so Qt SQL
    // connections are also destroyed in the thread that created them.
    QThreadStorage<HistoryWorkerRepositories *> repositories;
};

persistence::DbResult<void> persistCheckpoint(
    const AppConfig::IdentitySettings &settings,
    const std::shared_ptr<const ISecretProvider> &secrets,
    const realtime::PointCheckpoint &checkpoint)
{
    using Result = persistence::DbResult<void>;
    auto repository = connectCheckpointRepository(settings, secrets);
    if (!repository) return Result::failure(repository.error());
    auto previous = repository.value()->load(checkpoint.projectId, checkpoint.nodeId);
    if (!previous) return Result::failure(previous.error());
    if (previous.value() && previous.value()->checkpointId == checkpoint.checkpointId)
        return Result::success();
    const std::optional<QString> expected = previous.value()
        ? std::optional{previous.value()->checkpointId} : std::nullopt;
    auto write = repository.value()->replace(checkpoint, expected);
    if (write) return write;
    if (write.error().code != persistence::DbErrorCode::CommitResultUnknown)
        return write;
    // 提交期间失联时，用新连接按内容摘要查证，不能推断提交成功。
    repository = connectCheckpointRepository(settings, secrets);
    if (!repository) return Result::failure(repository.error());
    auto verified = repository.value()->load(checkpoint.projectId, checkpoint.nodeId);
    if (verified && verified.value()
        && verified.value()->checkpointId == checkpoint.checkpointId)
        return Result::success();
    return verified ? Result::failure(write.error())
                    : Result::failure(verified.error());
}

}  // namespace

Application::Application(AppConfig config, QObject *parent)
    : QObject(parent)
    , m_config(std::move(config))
    , m_health(QCoreApplication::applicationName(), QCoreApplication::applicationVersion())
    , m_transport(std::make_unique<transport::QtHttpTransport>())
    , m_secrets(std::make_shared<EnvironmentSecretProvider>())
    , m_recoveryRuntime(std::make_shared<RecoveryRuntimeState>())
{
    if(!m_config.instanceControl.directory.isEmpty())installInstanceRequestFence(
        *static_cast<transport::QtHttpTransport*>(m_transport.get()),m_config.instanceControl.directory,
        m_config.instanceControl.instanceId,m_config.businessPresentation,m_config.instanceControl.version);
    m_httpPerformance=std::make_shared<HttpPerformanceMonitor>();
    m_transport=observeHttpPerformance(std::move(m_transport),m_httpPerformance);
}

Application::~Application()
{
    m_recoveryRuntime->alive.store(false);
    stop();
}

bool Application::start(QString *error)
{
    if(!m_config.instanceControl.directory.isEmpty()){
        const auto s=InstanceConfigurationStore(m_config.instanceControl.directory).read();
        if(s.isEmpty()||s.value("instanceId")!=m_config.instanceControl.instanceId||s.value("business")!=m_config.businessPresentation||s.value("version")!=m_config.instanceControl.version){
            if(error)*error=QStringLiteral("实例业务版本无法核验");return false;
        }
    }
    const auto stopNodeTrustOnFailure=qScopeGuard([this] {
        if(!m_started && m_nodeTrustRuntime)m_nodeTrustRuntime->stop();
    });
    if(m_recoveryRuntime->fenced.load()){
        if(error)*error=QStringLiteral("应用已进入恢复维护，必须重建组合根后运行");
        return false;
    }
    if (m_started) {
        if (error)
            *error = QStringLiteral("应用已启动，重复调用 start()");
        return false;
    }

    if (!m_config.recoveryReview.generationId.isEmpty()) return startRecoveryReview(error);

    const auto profile = loadBusinessRuntimeProfile(m_config, error);
    if (!profile) return false;
    if (m_modulesRegistered && profile->business != m_businessProfile.business) {
        if (error) *error = QStringLiteral("业务变化需要重建服务装配");
        return false;
    }
    m_businessProfile = *profile;

    if (!m_webShellHttpApi) m_webShellHttpApi = std::make_unique<WebShellHttpApi>();
    if (!m_webShellHttpApi->buildValid()) {
        if (error) *error = m_webShellHttpApi->buildError();
        return false;
    }

    if (!m_modulesRegistered && !registerModules(error))
        return false;
    if (!m_modules.startAll(error))
        return false;

    if (m_config.identity.enabled) {
        if (!m_authentication) {
            m_authentication = createMySqlAuthenticationWorker(
                m_config.identity, m_secrets, error);
        }
        if (!m_authentication || !m_authentication->start(error)) {
            if (m_authentication)
                m_authentication->stop();
            m_modules.stopAll();
            return false;
        }
        if (m_businessProfile.selected()) {
        if (!m_publicationPreparation) {
            QSet<QString> startupProjectIds;
            if (m_config.forwardIngress.enabled && m_businessProfile.selected()) {
                for (const auto &registration : m_config.forwardIngress.registrations)
                    for (const QString &projectId : registration.projectIds)
                        startupProjectIds.insert(projectId);
            }
            if(m_config.forwardIngress.partitionedPublication&&!m_partitionBudget)
                m_partitionBudget=std::make_shared<PowerComm::ForwardWire::RuntimeBundleBudget>(PowerComm::ForwardWire::RuntimeBundleBudget::MaximumBytes);
            m_publicationPreparation = createMySqlPublicationPreparationWorker(
                m_config.identity, m_secrets, std::move(startupProjectIds), error,m_partitionBudget);
        }
        if (!m_publicationPreparation || !m_publicationPreparation->start(error)) {
            if (m_publicationPreparation) m_publicationPreparation->stop();
            m_authentication->stop();
            m_modules.stopAll();
            return false;
        }
        const auto recovered = m_publicationPreparation->recoverySummary();
        if (recovered.failedBeforeActivation
            || recovered.actualUnknownAfterActivation)
            qCWarning(lcApp).noquote()
                << QStringLiteral("已恢复中断发布任务：准备阶段失败 %1，节点实际状态未知 %2")
                       .arg(recovered.failedBeforeActivation)
                       .arg(recovered.actualUnknownAfterActivation);
        if (!m_draftArtifacts)
            m_draftArtifacts = createMySqlDraftArtifactWorker(
                m_config.identity, m_secrets, m_partitionBudget);
        if (!m_draftArtifacts || !m_draftArtifacts->start(error)) {
            if (m_draftArtifacts) m_draftArtifacts->stop();
            m_publicationPreparation->stop();
            m_authentication->stop();
            m_modules.stopAll();
            return false;
        }
        }
    }

    if(m_config.identity.enabled){
        if(!m_scopeRuntime)m_scopeRuntime=std::make_shared<ScopeRuntime>(m_config.identity,m_secrets);
        m_scopeRuntime->setAuthorizationLeaseProof(m_authentication->authorizationLeaseProof());
        m_authentication->setAuthorizationLeaseLostHandler([scopes=m_scopeRuntime]{scopes->invalidateLease();});
        QObject::disconnect(m_scopeLeaseConnection);
        m_scopeLeaseConnection=connect(m_scopeRuntime.get(),&ScopeRuntime::leaseLost,this,[this]{
            qCCritical(lcApp)<<QStringLiteral("独占运行租约失效，关闭中心服务；需要显式重启并重新取得租约");
            stop();QCoreApplication::exit(4);
        });
        if(!m_scopeRuntime->start(error)){m_authentication->stop();m_modules.stopAll();return false;}
        m_authentication->setAuthorizationMutationFence([scopes=m_scopeRuntime,gate=m_businessCommitGate]() -> std::shared_ptr<void> {
            struct Fence { std::unique_lock<std::mutex> lock;std::shared_ptr<void> scope;explicit Fence(std::mutex &m):lock(m,std::try_to_lock){} };
            auto fence=std::make_shared<Fence>(*gate);if(!fence->lock.owns_lock())return {};
            fence->scope=scopes->authorizationMutation();return fence->scope?fence:std::shared_ptr<void>{};
        });
        if(!m_scopeTransportWrapped){m_transport=guardScopeTransport(std::move(m_transport),m_scopeRuntime,*m_authentication);m_scopeTransportWrapped=true;}
        QObject::disconnect(m_scopeInvalidationConnection);
        m_scopeInvalidationConnection=connect(m_scopeRuntime.get(),&ScopeRuntime::invalidated,this,[this](const QString &project){
            if(m_realtimePointWebSocketApi)m_realtimePointWebSocketApi->invalidateScopes(project);
            if(m_realtimePointSetWebSocketApi)m_realtimePointSetWebSocketApi->invalidateScopes(project);
            if(m_screenWebSocketApi)m_screenWebSocketApi->invalidateScopes(project);
            if(m_calculatedPointWebSocketApi)m_calculatedPointWebSocketApi->invalidateScopes(project);
            if(m_derivedOutputs)m_derivedOutputs->invalidate(project);
            if(m_calculationRuntime)m_calculationRuntime->invalidate(project);
            if(m_automaticScenes)m_automaticScenes->invalidate();
        });
    }

    if (m_config.identity.enabled && m_businessProfile.fullScada() && !m_alarmPipeline) {
        m_alarmPipeline = std::make_unique<AlarmPipeline>(m_config.identity, m_secrets,
            [this](const QString &projectId, const QString &nodeId) {
                qCWarning(lcApp).noquote() << QStringLiteral("告警处理已失同步：工程 %1，节点 %2").arg(projectId, nodeId);
                if (m_forwardIngress) if (auto session = m_forwardIngress->activeSession(nodeId)) session->revoke(integration::forward_::ForwardSessionCloseReason::CenterProcessingFailed);
            }, nullptr, [this](const alarm::AlarmTransition &transition,quint64 epoch){ if(m_automaticScenes)m_automaticScenes->alarm(transition,epoch); },
            [this](const alarm::AlarmRule &rule){return m_forwardIngress?m_forwardIngress->channelState(rule.nodeId,rule.projectId,rule.configRevision,rule.channelId):ForwardChannelStateMonitor::unknown();});
    }
    if (m_config.forwardIngress.enabled && m_businessProfile.selected()) {
        m_health.addCheck(QStringLiteral("input-binding-projections"), [] {
            const auto stats=integration::forward_::FrameworkAppRuntimeModelValidator::inputBindingCacheMetrics();
            return HealthCheckResult{QStringLiteral("ok"),
                QStringLiteral("entries=%1; chargedBytes=%2; hits=%3; misses=%4; evictions=%5")
                    .arg(stats.entries).arg(stats.chargedBytes).arg(stats.hits).arg(stats.misses).arg(stats.evictions)};
        });
        if (!m_forwardIngress)
            m_forwardIngress = std::make_unique<ForwardIngress>();
        if (m_config.forwardIngress.nodeTrustMode=="database_v1") {
            if (!m_authentication) {
                if(error)*error=QStringLiteral("节点数据库信任需要身份服务");
                m_modules.stopAll(); return false;
            }
            m_nodeTrustRuntime=createMySqlForwardNodeTrustRuntime(m_config.identity,m_secrets,
                m_config.forwardIngress.registrations,m_authentication->authorizationLeaseProof());
            if (!m_nodeTrustRuntime || !m_nodeTrustRuntime->start(error)
                || !m_forwardIngress->setNodeTrustGuardFactory([trust=m_nodeTrustRuntime](QStringView node) {
                    return trust->guard(node);
                })) {
                if(m_nodeTrustRuntime)m_nodeTrustRuntime->stop();
                m_authentication->stop(); m_modules.stopAll(); return false;
            }
        }
        if(m_config.forwardIngress.partitionedPublication){
            const auto factory=createMySqlPublicationTaskRepositoryFactory(m_config.identity,m_secrets);
            auto historyMetrics=std::make_shared<PartitionHistoryMetrics>();
            auto historyFactory=createMySqlPartitionHistoryFactory(m_config.identity,m_secrets,historyMetrics);
            auto *alarms=m_alarmPipeline.get();
            if (!m_forwardIngress->setPartitionHistoryFactory([historyFactory,alarms](const auto &plan)
                -> std::optional<integration::forward_::PartitionFrameReceiver::DeltaConsumer> {
                auto history=historyFactory(plan);if(!history)return std::nullopt;
                if(!alarms)return history;
                return integration::forward_::PartitionFrameReceiver::DeltaConsumer{
                    [history=*history,alarms](QStringView partition,const realtime::PointPartitionBatch &batch){
                        QElapsedTimer elapsed;elapsed.start();
                        if(history&&!history(partition,batch))return false;
                        const auto historyMs=elapsed.elapsed();
                        auto result=alarms->partitionLive(batch);result.waitForFinished();
                        // Rate-limit diagnostics on the decoder owner. They
                        // contain durations/counts only, never point values.
                        static thread_local QElapsedTimer reported;
                        if(elapsed.elapsed()>250 && (!reported.isValid()||reported.elapsed()>5000)){
                            reported.start();
                            qWarning("PARTITION_CONSUMER_SLOW updates=%lld historyMs=%lld alarmMs=%lld",
                                qlonglong(batch.updates.size()),qlonglong(historyMs),qlonglong(elapsed.elapsed()-historyMs));
                        }
                        return result.result();
                    }};
            })) return false;
            if(alarms)m_forwardIngress->setPartitionAlarmBoundary([alarms](QStringView,const realtime::PointPartitionSnapshot &snapshot){
                if(!alarms)return false;
                auto result=alarms->partitionBoundary(snapshot);result.waitForFinished();return result.result();
            });
            m_health.addCheck(QStringLiteral("partition-history"),[historyMetrics] {
                return HealthCheckResult{historyMetrics->failures.load()==0?QStringLiteral("ok"):QStringLiteral("degraded"),
                    QStringLiteral("分区历史：批次 %1，样本 %2，失败尝试 %3")
                        .arg(historyMetrics->batches.load()).arg(historyMetrics->samples.load()).arg(historyMetrics->failures.load())};
            });
            if(!m_scopeRuntime||!m_forwardIngress->configurePartitionRuntime(
                [factory]{QString error;return factory(&error);},m_partitionBudget,
                [scope=m_scopeRuntime](QStringView project,QStringView,QStringView revision){return scope->guardCommittedRevision(project,revision);},
                integration::forward_::SharedPartitionFrameBudget::extendedSnapshots(
                    qBound(qsizetype(1),m_config.forwardIngress.registrations.size(),qsizetype(16))))){
                if(error)*error=QStringLiteral("分区发布运行装配失败");stop();return false;
            }
        }
        QObject::disconnect(m_scopeBindingsConnection);
        if(m_scopeRuntime)m_scopeBindingsConnection=connect(m_forwardIngress.get(),&ForwardIngress::committedBindingsInstalled,this,
            [this](const QString &project,const QString &revision,bool ready){if(m_scopeRuntime&&ready)m_scopeRuntime->reload(project,true,revision);});
        if (m_config.identity.enabled && !m_connectionJournal)
            m_connectionJournal=createForwardConnectionJournal(m_config.identity,m_secrets,m_config.auditJournal);
        m_health.addCheck("protocol-events",[this]{
            if(!m_forwardIngress)return HealthCheckResult{QStringLiteral("degraded"),QStringLiteral("协议事件入口未运行")};
            const auto s=m_forwardIngress->protocolEventStats();
            return HealthCheckResult{s["failed"].toString()=="0"&&s["capacityRejected"].toString()=="0"?QStringLiteral("ok"):QStringLiteral("degraded"),QString::fromUtf8(QJsonDocument(s).toJson(QJsonDocument::Compact))};
        });
        if(m_config.identity.enabled&&!m_networkJournal){
            m_networkJournal=createForwardNetworkJournal(m_config.identity,m_secrets,m_config.auditJournal);
            m_networkObservations=std::make_unique<ForwardNetworkObservations>([this](identity::audit::AuditEvent e){return m_networkJournal&&m_networkJournal->append(std::move(e));},std::function<qint64()>{},m_networkJournal->generation());
            QObject::disconnect(&m_networkTimer,nullptr,this,nullptr);m_networkTimer.setInterval(1000);
            connect(&m_networkTimer,&QTimer::timeout,this,[this]{if(m_networkObservations)m_networkObservations->expire();});m_networkTimer.start();
        }
        if(m_config.identity.enabled)m_forwardIngress->setProtocolEventPersister(createProtocolEventPersister(createMySqlReliableAuditSinkFactory(m_config.identity,m_secrets)));
        m_forwardIngress->setNetworkObserver([this](const QJsonObject &batch,quint32 roundTrip){if(m_networkObservations)m_networkObservations->observe(batch,roundTrip);},
            [this](const QString &node,quint64 epoch){if(m_networkObservations)m_networkObservations->invalidate(node,epoch,u"configuration_changed");});
        m_forwardIngress->setChannelObserver([this](const QString &project,const QString &revision,const QString &node){
            if(m_alarmPipeline && !m_alarmPipeline->observeChannels(project,revision,node))
                qCWarning(lcApp) << QStringLiteral("通道连接告警输入超过预算");
        });
        const bool connectionObserverInstalled=m_forwardIngress->setConnectionObserver([this](const QString &project,const QString &revision,
            const QString &node,const ForwardNodeConnectionObservation &observation) {
            if (m_connectionJournal) m_connectionJournal->observe(project,revision,node,observation);
            if(m_networkObservations&&observation.status==ForwardNodeConnectionObservation::Status::Disconnected)
                m_networkObservations->invalidate(node,observation.sessionEpoch,u"session_unavailable");
            if(m_alarmPipeline && !m_alarmPipeline->observeConnection(project,revision,node,observation))
                qCWarning(lcApp) << QStringLiteral("节点连接告警输入被拒绝，需重新核验");
        });
        QObject::disconnect(m_alarmBoundaryConnection);
        QObject::disconnect(m_alarmBatchConnection);
        QObject::disconnect(m_alarmStateConnection);
        m_alarmBoundaryConnection = connect(m_forwardIngress.get(), &ForwardIngress::alarmBoundaryAccepted, this,
            [this](std::shared_ptr<const realtime::PointPartitionSnapshot> snapshot) {
                if(m_scopeRuntime&&snapshot&&snapshot->availability==realtime::PartitionAvailability::Current)m_scopeRuntime->observeBoundary(snapshot->identity.projectId,snapshot->identity.configRevision);
                if(m_automaticScenes)m_automaticScenes->invalidate();
                if(m_controlFeedback&&snapshot)m_controlFeedback->boundary(snapshot->identity.projectId,snapshot->identity.nodeId);
                if (!snapshot || !m_alarmPipeline) return;
                if (!m_alarmPipeline->boundary(snapshot)) {
                    m_alarmPipeline->stale(snapshot->identity.projectId, snapshot->identity.nodeId);
                    if (auto session = m_forwardIngress->activeSession(snapshot->identity.nodeId)) session->revoke(integration::forward_::ForwardSessionCloseReason::CenterProcessingFailed);
                }
            });
        m_alarmBatchConnection = connect(m_forwardIngress.get(), &ForwardIngress::alarmBatchAccepted, this,
            [this](const realtime::PointPartitionBatch &batch) {
                if(m_controlFeedback)m_controlFeedback->live(batch);
                if(m_automaticScenes)m_automaticScenes->live(batch);
                if (m_alarmPipeline && !m_alarmPipeline->live(batch)) {
                    m_alarmPipeline->stale(batch.identity.projectId, batch.identity.nodeId);
                    if (auto session = m_forwardIngress->activeSession(batch.identity.nodeId)) session->revoke(integration::forward_::ForwardSessionCloseReason::CenterProcessingFailed);
                }
            });
        m_alarmStateConnection = connect(m_forwardIngress.get(), &ForwardIngress::pointStateChanged, this,
            [this](const QString &node, const QString &project) {
                const auto partitionRoute=m_forwardIngress->partitionedPointRoute(node,project);
                if(partitionRoute) {
                    if(!*partitionRoute || !(*partitionRoute)->captureReadiness().sessionOpen)
                        if(m_alarmPipeline)m_alarmPipeline->stale(project,node);
                    return;
                }
                const auto snapshot = m_forwardIngress->pointView(node, project);
                if(m_automaticScenes&&(!snapshot||snapshot.availability()!=realtime::PartitionAvailability::Current))m_automaticScenes->invalidate();
                if(m_controlFeedback&&(!snapshot||snapshot.availability()!=realtime::PartitionAvailability::Current))m_controlFeedback->boundary(project,node);
                if (m_alarmPipeline && (!snapshot || snapshot.availability() != realtime::PartitionAvailability::Current))
                    m_alarmPipeline->stale(project, node);
            });
        if (!m_pointCheckpointService) {
            m_pointCheckpointService = std::make_unique<PointCheckpointService>(
                [settings = m_config.identity, secrets = m_secrets](
                    const realtime::PointCheckpoint &checkpoint) {
                    return persistCheckpoint(settings, secrets, checkpoint);
                }, nullptr, std::chrono::seconds(10), std::chrono::seconds(5));
        }
        if (!m_historyBatchQueue) {
            auto state = std::make_shared<HistoryWorkerState>();
            const auto persistHistory = [settings = m_config.identity, secrets = m_secrets, state](
                    const realtime::PointPartitionBatch &batch,
                    const QHash<QString, history::HistoryRecordPolicy> &policies,const realtime::PointEvidencePlan *coverage)
                    -> persistence::DbResult<qsizetype> {
                    using Result = persistence::DbResult<qsizetype>;
                    if (!settings.enabled || !secrets)
                        return Result::failure({persistence::DbErrorCode::Unavailable,
                            QStringLiteral("历史样本需要身份数据库连接"),
                            QStringLiteral("HISTORY_DATABASE_UNCONFIGURED"), false});
                    if (!state->repositories.hasLocalData())
                        state->repositories.setLocalData(new HistoryWorkerRepositories);
                    auto &worker = *state->repositories.localData();
                    struct ResetOnFailure {
                        HistoryWorkerRepositories &worker;
                        bool success = false;
                        ~ResetOnFailure() {
                            if (!success) {
                                worker.history.reset();
                                worker.credentialFingerprint.clear();
                            }
                        }
                    } reset{worker};
                    QString password;
                    struct WipePassword {
                        QString &value;
                        ~WipePassword() { value.detach(); value.fill(QChar{}); value.clear(); }
                    } wipe{password};
                    if (!settings.mysql.allowEmptyPassword) {
                        const auto secret = secrets->resolve(settings.mysql.passwordSecretRef);
                        if (!secret.succeeded()) {
                            return Result::failure({persistence::DbErrorCode::Unavailable,
                                QStringLiteral("无法解析历史数据库口令引用"),
                                QStringLiteral("HISTORY_SECRET_UNAVAILABLE"), true});
                        }
                        password = QString::fromUtf8(secret.value->bytes());
                    }
                    QCryptographicHash hash(QCryptographicHash::Sha256);
                    hash.addData(worker.salt);
                    hash.addData(QByteArrayView(reinterpret_cast<const char *>(password.utf16()),
                                                password.size() * sizeof(QChar)));
                    const auto fingerprint = hash.result();
                    if (worker.credentialFingerprint != fingerprint) {
                        worker.history.reset();
                        worker.credentialFingerprint.clear();
                    }
                    if (!worker.history) {
                        auto repository = connectHistoryRepository(settings, password);
                        if (!repository) return Result::failure(repository.error());
                        worker.history = repository.takeValue();
                        worker.credentialFingerprint = fingerprint;
                    }
                    const QString key = batch.identity.projectId + QChar{0x1f}
                        + batch.identity.nodeId;
                    auto &processor = state->processors[key];
                    if (!processor)
                        processor = std::make_shared<history::HistoryBatchProcessor>(nullptr, history::HistoryRecordSelector::MaximumConfiguredTrackedPoints);
                    auto result = coverage?processor->processEvidence(*coverage,policies,worker.history.get()):processor->process(batch, policies, worker.history.get());
                    reset.success = bool(result);
                    return result;
                };
            m_historyBatchQueue=std::make_unique<history::HistoryBatchQueue>(
                [persistHistory](const auto &batch,const auto &policies){return persistHistory(batch,policies,nullptr);},
                nullptr,std::chrono::seconds(5),std::chrono::seconds(10),
                [persistHistory](const auto &plan,const auto &policies){return persistHistory(plan.observations,policies,&plan);});
        }
        m_historyBatchConnection = connect(m_forwardIngress.get(),
            &ForwardIngress::pointBatchAccepted, this,
            [this](const realtime::PointPartitionBatch &batch,
                   const QHash<QString, history::HistoryRecordPolicy> &policies) {
                if (m_historyBatchQueue
                    && m_historyBatchQueue->submit(batch, policies)) return;
                qCWarning(lcApp).noquote()
                    << QStringLiteral("历史增量队列已满或停止：节点 %1，工程 %2")
                           .arg(batch.identity.nodeId, batch.identity.projectId);
                if (m_forwardIngress)
                    if (auto session = m_forwardIngress->activeSession(
                            batch.identity.nodeId)) session->revoke(integration::forward_::ForwardSessionCloseReason::CenterProcessingFailed);
            });
        const auto activeRevisions = m_publicationPreparation
            ? m_publicationPreparation->startupActiveRevisions()
            : QHash<QString, QString>{};
        ForwardIngress::PublishedBindingsLoader publishedBindings =
            [settings = m_config.identity, secrets = m_secrets](
                QStringView projectId, QStringView nodeId,
                QStringView revisionId, QString *loadError)
                -> std::optional<QHash<QString,
                    integration::forward_::TrustedSnapshotBinding>> {
            if (!settings.enabled || !secrets) {
                if (loadError) *loadError = QStringLiteral("已发布点位需要身份数据库连接");
                return std::nullopt;
            }
            QString password;
            if (!settings.mysql.allowEmptyPassword) {
                const auto secret = secrets->resolve(settings.mysql.passwordSecretRef);
                if (!secret.succeeded()) {
                    if (loadError) *loadError = QStringLiteral("无法解析点位数据库口令引用");
                    return std::nullopt;
                }
                password = QString::fromUtf8(secret.value->bytes());
            }
            persistence::mysql::MySqlProbeConfig connection;
            connection.host = settings.mysql.host;
            connection.port = settings.mysql.port;
            connection.databaseName = settings.mysql.databaseName;
            connection.username = settings.mysql.username;
            connection.connectOptions = settings.mysql.connectOptions;
            auto repository =
                persistence::mysql::MySqlLogicalPointRepository::connect(
                    connection, password);
            password.fill(QChar{});
            password.clear();
            if (!repository) {
                if (loadError) *loadError = QStringLiteral("无法连接已发布点位仓储");
                return std::nullopt;
            }
            const auto result = repository.value()->publishedForwardInputBindings(
                projectId, revisionId, nodeId);
            if (!result) {
                if (loadError) *loadError = result.error().userMessage;
                return std::nullopt;
            }
            QHash<QString, integration::forward_::TrustedSnapshotBinding> bindings;
            for (auto it = result.value().cbegin(); it != result.value().cend(); ++it)
                bindings.insert(it.key(), {it->bindingId, it->channelId, it->sourceProtocol, it->valueKind, it->typeId});
            return bindings;
        };
        ForwardIngress::CheckpointLoader checkpointLoader =
            [settings = m_config.identity, secrets = m_secrets](
                QStringView projectId, QStringView nodeId, QString *loadError)
                -> std::optional<realtime::PointCheckpoint> {
            auto repository = connectCheckpointRepository(settings, secrets);
            if (!repository) {
                if (loadError) *loadError = repository.error().userMessage;
                return std::nullopt;
            }
            auto checkpoint = repository.value()->load(projectId, nodeId);
            if (!checkpoint) {
                if (loadError) *loadError = checkpoint.error().userMessage;
                return std::nullopt;
            }
            return checkpoint.takeValue();
        };
        ForwardIngress::HistoryPoliciesLoader historyPoliciesLoader =
            [settings = m_config.identity, secrets = m_secrets,
             noHistory = m_businessProfile.business == u"forward"](
                QStringView projectId, QStringView nodeId,
                QStringView revisionId, QString *loadError)
                -> std::optional<QHash<QString, history::HistoryRecordPolicy>> {
            // Forwarding never records history, and ingress has already loaded
            // the exact published input bindings before asking for policies.
            if (noHistory) return QHash<QString, history::HistoryRecordPolicy>{};
            if (!settings.enabled || !secrets) {
                if (loadError) *loadError = QStringLiteral("已发布历史策略需要身份数据库连接");
                return std::nullopt;
            }
            QString password;
            if (!settings.mysql.allowEmptyPassword) {
                const auto secret = secrets->resolve(settings.mysql.passwordSecretRef);
                if (!secret.succeeded()) {
                    if (loadError) *loadError = QStringLiteral("无法解析历史策略数据库口令");
                    return std::nullopt;
                }
                password = QString::fromUtf8(secret.value->bytes());
            }
            persistence::mysql::MySqlProbeConfig connection;
            connection.host = settings.mysql.host;
            connection.port = settings.mysql.port;
            connection.databaseName = settings.mysql.databaseName;
            connection.username = settings.mysql.username;
            connection.connectOptions = settings.mysql.connectOptions;
            auto repository =
                persistence::mysql::MySqlLogicalPointRepository::connect(
                    connection, password);
            password.fill(QChar{});
            password.clear();
            if (!repository) {
                if (loadError) *loadError = QStringLiteral("无法连接已发布历史策略仓储");
                return std::nullopt;
            }
            const auto result = repository.value()->publishedHistoryPolicies(
                projectId, revisionId, nodeId);
            if (!result) {
                if (loadError) *loadError = result.error().userMessage;
                return std::nullopt;
            }
            return result.value();
        };
        m_forwardIngress->setEventPersister(
            createMySqlEventInputPersister(m_config.identity, m_secrets));
        if (m_businessProfile.fullScada()) {
        if (!m_forwardIngress->setRecoveryObservationGroupPersister(
                createMySqlRecoveryObservationGroupPersister(m_config.identity, m_secrets,
                    [this](const QJsonObject &batch) {
                        if (!m_alarmPipeline) return false;
                        // The persister has validated and committed this batch.
                        // Schema 1 has no monotonic consumer work; live alarms
                        // already consume the independent point stream.
                        return batch["schemaVersion"] == QJsonValue(1)
                            || m_alarmPipeline->observeObservationBatch(batch);
                    }))) {
            if (error) *error = QStringLiteral("恢复观测持久化装配失败");
            return false;
        }
        }
        ForwardIngress::AlarmAnchorPersister anchorPersister;
        if (m_alarmPipeline) anchorPersister =
            createMySqlAlarmAnchorPersister(m_config.identity,m_secrets,
                [this](const integration::forward_::AlarmRecoveryAnchor &anchor,
                       std::shared_ptr<const realtime::PointPartitionSnapshot> snapshot) {
                    using Result = persistence::DbResult<AlarmBoundaryCapture>;
                    if (!m_alarmPipeline) return QtFuture::makeReadyValueFuture(Result::failure({
                        persistence::DbErrorCode::Unavailable, {}, QStringLiteral("ALARM_CAPTURE_UNAVAILABLE"), true}));
                    return m_alarmPipeline->captureBoundary(std::move(snapshot),anchor);
                });
        if (m_alarmPipeline && !m_forwardIngress->setObservationBoundaryPersister(
                createMySqlRecoveryObservationBoundaryPersister(m_config.identity, m_secrets))) {
            if (error) *error = QStringLiteral("恢复观测边界持久化装配失败");
            return false;
        }
        QSet<QString> supportedOptionalCapabilities{QStringLiteral("channelStateV1"),QStringLiteral("forwardingStateV1"),QStringLiteral("networkDiagnosticsV1"),QStringLiteral("configEmptyStateV1"),QStringLiteral("pointSnapshotCompactV2")};
        if (m_businessProfile.business == u"forward")
            supportedOptionalCapabilities.insert(QStringLiteral("pointSnapshotSubsetV1"));
        if (m_businessProfile.business == u"auxiliary")
            supportedOptionalCapabilities.insert(QStringLiteral("pointDisplaySubsetV1"));
        if (m_config.identity.enabled
            && integration::forward_::FrameworkAppRuntimeModelValidator{}.available())
            supportedOptionalCapabilities.unite({QStringLiteral("iec61850ResourcesV1"),
                QStringLiteral("iec61850DataV1")});
        // Calculation and derived-output services are assembled by registerRoutes
        // before this start call returns to the event loop. A failed start never
        // admits peers. Native route validation still requires the linked API.
        if (m_config.identity.enabled && m_authentication
            && integration::forward_::FrameworkAppRuntimeModelValidator{}.available()) {
            // EV8000 output is an ordinary forwarding protocol, independent of
            // the optional central calculation/derived-input runtime.
            supportedOptionalCapabilities.insert(QStringLiteral("ev8000PointOutputV1"));
            if (m_businessProfile.fullScada())
                supportedOptionalCapabilities.insert(QStringLiteral("derivedPointInputV1"));
        }
        // The control HTTP service is assembled below before the event loop
        // accepts peers; a failed startup closes the ingress before serving.
        if (m_businessProfile.fullScada() && m_config.controlEnabled && m_authentication)
            supportedOptionalCapabilities.insert(QStringLiteral("controlSimulationV1"));
        if (m_businessProfile.fullScada() && m_config.controlEnabled && m_authentication) supportedOptionalCapabilities.insert(QStringLiteral("controlAutomaticSimulationV1"));
        if (m_businessProfile.fullScada() && m_config.controlEnabled && m_authentication) supportedOptionalCapabilities.insert(QStringLiteral("controlContextV1"));
        if (m_businessProfile.fullScada() && m_config.protocolControlEnabled && m_config.controlEnabled && m_authentication)
            supportedOptionalCapabilities.unite({QStringLiteral("controlProtocolV1"), QStringLiteral("controlProtocolFeedbackV1"),QStringLiteral("controlProtocolSceneV1")});
        if(m_partitionBudget)supportedOptionalCapabilities.unite({"runtimeBundleV1","partitionedPointStreamV1"});
        if(m_businessProfile.fullScada() && m_authentication)supportedOptionalCapabilities.insert("controlProtocolJournalQueryV1");
        if(m_businessProfile.fullScada() && m_config.automaticProtocolControlEnabled&&m_config.protocolControlEnabled&&m_config.controlEnabled&&m_authentication)supportedOptionalCapabilities.insert("controlAutomaticProtocolV1");
        if(m_businessProfile.fullScada() && m_config.protocolControlReleaseEnabled&&m_config.protocolControlEnabled&&m_config.controlEnabled&&m_authentication)supportedOptionalCapabilities.insert("controlProtocolReleaseV1");
        if (!connectionObserverInstalled
            || !m_forwardIngress->setAlarmAnchorPersister(std::move(anchorPersister))
            || !m_forwardIngress->setSupportedOptionalCapabilities(std::move(supportedOptionalCapabilities))) {
            if (error) *error = QStringLiteral("Forward 宿主能力必须在停服时配置");
            m_forwardIngress->stop();
            stopNetworkJournal();
            if (m_connectionJournal) { m_connectionJournal->stop(); m_connectionJournal.reset(); }
            if (m_alarmPipeline) { m_alarmPipeline->stop(); m_alarmPipeline.reset(); }
            stopHistoryBatches();
            stopPointCheckpoints();
            if (m_publicationPreparation) m_publicationPreparation->stop();
            if (m_draftArtifacts) m_draftArtifacts->stop();
            if (m_authentication) m_authentication->stop();
            m_modules.stopAll();
            return false;
        }
        if(m_partitionBudget&&!m_forwardIngress->setPartitionStartupTasks(m_publicationPreparation->startupPartitionTasks())){
            if(error)*error=QStringLiteral("分区启动目录无效");stop();return false;
        }
        if(m_businessProfile.fullScada()){
            if(!m_forwardIngress->setPointEvidenceConsumer([this](const auto &batch,const auto &before)->realtime::EvidenceAdmissionResult{
                if(!m_alarmPipeline||!m_calculationRuntime||!m_controlFeedback||!m_automaticScenes||!m_historyBatchQueue)return false;
                const auto policies=m_forwardIngress->evidenceHistoryPolicies(batch.identity);if(!policies)return false;
                return dispatchPointEvidence(batch,before,{
                    [this](auto plan,auto commit){return m_alarmPipeline->evidence(plan->evidence,plan->affected,commit);},
                    [this,before](auto plan,auto commit){return m_calculationRuntime->evidence(plan->evidence,before,commit);},
                    [this](auto plan,auto commit){return m_controlFeedback->evidence(plan,commit);},
                    [this](auto plan,auto commit){return m_automaticScenes->evidence(plan,commit);},
                    [this,policies](auto plan,auto commit){return !hasRealtimeHistoryInput(plan->observations,*policies)||m_historyBatchQueue->submitEvidence(plan,*policies,commit);}
                });
            })){if(error)*error=QStringLiteral("点覆盖业务分发必须在监听前装配");stop();return false;}
        }
        if (!m_forwardIngress->start(m_config.forwardIngress,
                                     activeRevisions, error,
                                     std::move(publishedBindings),
                                     std::move(checkpointLoader),
                                     m_pointCheckpointService.get(),
                                     std::move(historyPoliciesLoader))) {
            m_forwardIngress->stop();
            stopNetworkJournal();
            if (m_connectionJournal) { m_connectionJournal->stop(); m_connectionJournal.reset(); }
            if (m_alarmPipeline) { m_alarmPipeline->stop(); m_alarmPipeline.reset(); }
            stopHistoryBatches();
            stopPointCheckpoints();
            if (m_publicationPreparation) m_publicationPreparation->stop();
            if (m_draftArtifacts) m_draftArtifacts->stop();
            if (m_authentication) m_authentication->stop();
            m_modules.stopAll();
            return false;
        }
        if (m_authentication && m_publicationPreparation) {
            if (!m_publicationDispatch)
                m_publicationDispatch = std::make_unique<PublicationDispatchService>(
                    *m_authentication, *m_publicationPreparation, *m_forwardIngress);
            QObject::disconnect(m_scopeActivationConnection);
            if(m_scopeRuntime)m_scopeActivationConnection=connect(m_publicationDispatch.get(),&PublicationDispatchService::aboutToActivate,
                this,[this](const QString &project){m_scopeRuntime->closeProject(project);});
            m_publicationDispatch->resume();
            if(m_scopeRuntime){
                m_publicationBatches=std::make_unique<PublicationBatchService>(*m_authentication,*m_publicationDispatch,
                    *m_forwardIngress,m_scopeRuntime,createMySqlPublicationBatchRepositoryFactory(m_config.identity,m_secrets,m_partitionBudget));
                auto initialized=m_publicationBatches->initialize();initialized.waitForFinished();
                const auto recoveredBatches=initialized.result();
                // ScopeRuntime was loaded before ingress. Re-read the durable
                // pending heads synchronously before any runtime route opens.
                if(!recoveredBatches||!m_scopeRuntime->start(error)){
                    if(!recoveredBatches&&error)*error=QStringLiteral("聚合发布中断状态核验失败，中心运行保持闭锁");
                    m_publicationBatches->stop();m_publicationDispatch->stop();m_forwardIngress->stop();
                    stopNetworkJournal();
                    if(m_connectionJournal){m_connectionJournal->stop();m_connectionJournal.reset();}
                    if(m_alarmPipeline){m_alarmPipeline->stop();m_alarmPipeline.reset();}
                    stopHistoryBatches();stopPointCheckpoints();m_publicationPreparation->stop();
                    if(m_draftArtifacts)m_draftArtifacts->stop();m_authentication->stop();m_modules.stopAll();return false;
                }
            }
        }
    }

    if(m_scopeRuntime){
        if(m_partitionBudget)for(const auto &task:m_publicationPreparation->startupPartitionTasks())
            m_scopeRuntime->setPartitionReadiness(task.projectId,task.revisionId,{});
        m_scopeRuntime->allowStartup();
    }

    if (!m_routesRegistered) {
        registerRoutes();
        if (m_controlHttpApi && !m_controlHttpApi->reconcile(error)) {
            if (m_forwardIngress) m_forwardIngress->stop();
            stopNetworkJournal();
            if (m_connectionJournal) { m_connectionJournal->stop(); m_connectionJournal.reset(); }
            if (m_authentication) m_authentication->stop();
            return false;
        }
        m_routesRegistered = true;
    }
    if (m_historyQueryHttpApi) m_historyQueryHttpApi->resume();
    if (m_systemInfoService) m_systemInfoService->start();
    if (m_reportHttpApi) m_reportHttpApi->resume();
    if (m_screenHttpApi) m_screenHttpApi->resume();
    if (m_equipmentHttpApi) m_equipmentHttpApi->resume();
    if (m_engineeringHttpApi) m_engineeringHttpApi->resume();
    if (m_controlFeedback) m_controlFeedback->resume();
    if (m_automaticScenes) m_automaticScenes->resume();
    if (m_controlHttpApi) m_controlHttpApi->resume();
    if (m_forwardingHttpApi) m_forwardingHttpApi->resume();
    if (m_observationRecoveryHttpApi) m_observationRecoveryHttpApi->resume();
    if (m_calculationHttpApi) m_calculationHttpApi->resume();
    if (m_calculatedAlarms) m_calculatedAlarms->resume();
    if (m_calculationHistoryWriter) m_calculationHistoryWriter->resume();
    if (m_calculationRuntime) m_calculationRuntime->start();
    if (m_derivedOutputs) m_derivedOutputs->start();
    if (m_runtimeCatalogHttpApi) m_runtimeCatalogHttpApi->resume();
    if (m_pointDiagnosticsHttpApi) m_pointDiagnosticsHttpApi->resume();
    if (m_auditArchiveHttpApi) m_auditArchiveHttpApi->resume();
    if (m_alarmHttpApi) m_alarmHttpApi->resume();

    if(m_scopeRuntime){
        const auto access=m_scopeRuntime->readAccess();
        if(m_runtimeCatalogHttpApi)m_runtimeCatalogHttpApi->setScopeReadAccess(access);
        if(m_pointDiagnosticsHttpApi)m_pointDiagnosticsHttpApi->setScopeReadAccess(access);
        if(m_realtimePointHttpApi)m_realtimePointHttpApi->setScopeReadAccess(access);
        if(m_realtimePointSetHttpApi)m_realtimePointSetHttpApi->setScopeReadAccess(access);
        if(m_historyQueryHttpApi)m_historyQueryHttpApi->setScopeReadAccess(access);
        if(m_reportHttpApi)m_reportHttpApi->setScopeReadAccess(access);
        if(m_observationRecoveryHttpApi)m_observationRecoveryHttpApi->setScopeReadAccess(access);
        if(m_alarmHttpApi)m_alarmHttpApi->setScopeReadAccess(access);
        if(m_calculationHttpApi)m_calculationHttpApi->setRuntimeReader(
            [this](QStringView project,QStringView point){return m_calculationRuntime?m_calculationRuntime->point(project,point):std::nullopt;},access);
    }
    if (!m_transport->listen(m_config.http.listenAddress, m_config.http.port, error)) {
        if(m_publicationBatches)m_publicationBatches->stop();
        if (m_publicationDispatch) {
            m_publicationDispatch->stop();
        }
        if (m_forwardIngress) m_forwardIngress->stop();
        if (m_systemInfoService) m_systemInfoService->stop();
        stopNetworkJournal();
        if (m_connectionJournal) { m_connectionJournal->stop(); m_connectionJournal.reset(); }
        stopHistoryBatches();
        if (m_historyQueryHttpApi) m_historyQueryHttpApi->stop();
    if (m_reportHttpApi) m_reportHttpApi->stop();
        if (m_screenHttpApi) m_screenHttpApi->stop();
        if (m_equipmentHttpApi) m_equipmentHttpApi->stop();
        if (m_engineeringHttpApi) m_engineeringHttpApi->stop();
    if (m_businessSelectionHttpApi) m_businessSelectionHttpApi->stop();
        if (m_controlFeedback) m_controlFeedback->stop();
    if (m_automaticScenes) m_automaticScenes->stop();
        if (m_controlHttpApi) m_controlHttpApi->stop();
    if (m_forwardingHttpApi) m_forwardingHttpApi->stop();
    if (m_observationRecoveryHttpApi) m_observationRecoveryHttpApi->stop();
    if (m_calculationHttpApi) m_calculationHttpApi->stop();
    if (m_derivedOutputs) m_derivedOutputs->stop();
    if (m_calculationRuntime) m_calculationRuntime->stop();
    if (m_calculationHistoryWriter) m_calculationHistoryWriter->stop();
    if (m_calculatedAlarms) m_calculatedAlarms->stop();
        if (m_runtimeCatalogHttpApi) m_runtimeCatalogHttpApi->stop();
        if (m_pointDiagnosticsHttpApi) m_pointDiagnosticsHttpApi->stop();
        if (m_auditArchiveHttpApi) m_auditArchiveHttpApi->stop();
        if (m_alarmHttpApi) m_alarmHttpApi->stop();
        if (m_alarmPipeline) { m_alarmPipeline->stop(); m_alarmPipeline.reset(); }
        stopPointCheckpoints();
        if (m_publicationPreparation) m_publicationPreparation->stop();
        if (m_draftArtifacts) m_draftArtifacts->stop();
        if (m_authentication)
            m_authentication->stop();
        m_modules.stopAll();
        return false;
    }

    if (m_config.identity.enabled && m_businessProfile.selected()) {
        if (!m_eventHistoryRecovery)
            m_eventHistoryRecovery = createMySqlEventHistoryRecovery(m_config.identity, m_secrets);
        m_eventHistoryRecovery->start();
        if (m_businessProfile.fullScada()) {
            if (!m_alarmEventRecovery)
                m_alarmEventRecovery = createMySqlAlarmEventRecovery(m_config.identity, m_secrets);
            m_alarmEventRecovery->start();
        }
    }
    m_started = true;

    qCInfo(lcApp).noquote() << QStringLiteral("服务端已就绪：http://%1:%2/api/v1")
                                   .arg(m_config.http.listenAddress)
                                   .arg(m_transport->boundPort());
    return true;
}

void Application::stopNetworkJournal()
{
    m_networkTimer.stop();
    if(m_networkObservations){
        m_networkObservations->expire();const auto s=m_networkObservations->stats();
        if(s.invalid||s.capacityRejected||s.recordRejected)m_stopIssues.append(QStringLiteral("RECOVERY_NETWORK_OBSERVATION_GAP"));
        m_networkObservations.reset();
    }
    if(m_networkJournal){
        m_networkJournal->stop();const auto s=m_networkJournal->stats();
        if(!s.stopped||s.failed||s.rejected||s.storageError||s.conflicts)m_stopIssues.append(QStringLiteral("RECOVERY_NETWORK_JOURNAL_GAP"));
        if(s.durablePending)m_stopIssues.append(QStringLiteral("RECOVERY_NETWORK_JOURNAL_PENDING_DELIVERY"));
        m_networkJournal.reset();
    }
}
void Application::stop()
{
    if (!m_started)
        return;
    m_stopIssues.clear();

    // 顺序要求：先停止接受外部请求，再停止内部模块，避免停机过程中继续受理新操作。
    qCInfo(lcApp) << "开始优雅停止";
    m_transport->stop();
    if (m_systemInfoService) m_systemInfoService->stop();
    m_performanceTimer.stop();
    if(m_nodeTrustRuntime)m_nodeTrustRuntime->stop();
    if(m_scopeRuntime)m_scopeRuntime->stop();
    if(m_equipmentScopeHttpApi)m_equipmentScopeHttpApi->stop();
    if(m_publicationBatches)m_publicationBatches->stop();
    if (m_publicationDispatch) {
        m_publicationDispatch->stop();
    }
    if (m_forwardIngress) m_forwardIngress->stop();
    stopNetworkJournal();
    if (m_connectionJournal) {
        m_connectionJournal->stop();const auto s=m_connectionJournal->stats();
        if(!s.stopped||s.failed||s.rejected||s.storageError||s.conflicts)m_stopIssues.append(QStringLiteral("RECOVERY_CONNECTION_JOURNAL_GAP"));
        if(s.durablePending)m_stopIssues.append(QStringLiteral("RECOVERY_CONNECTION_JOURNAL_PENDING_DELIVERY"));
        m_connectionJournal.reset();
    }
    stopHistoryBatches();
    if (m_eventHistoryRecovery) m_eventHistoryRecovery->stop();
    if (m_alarmEventRecovery) m_alarmEventRecovery->stop();
    if (m_historyQueryHttpApi) m_historyQueryHttpApi->stop();
    if (m_reportHttpApi) m_reportHttpApi->stop();
    if (m_screenHttpApi) m_screenHttpApi->stop();
    if (m_equipmentHttpApi) m_equipmentHttpApi->stop();
    if (m_engineeringHttpApi) m_engineeringHttpApi->stop();
    if (m_businessSelectionHttpApi) m_businessSelectionHttpApi->stop();
    if (m_controlFeedback) m_controlFeedback->stop();
    if (m_automaticScenes) m_automaticScenes->stop();
    if (m_controlHttpApi) m_controlHttpApi->stop();
    if (m_forwardingHttpApi) m_forwardingHttpApi->stop();
    if (m_observationRecoveryHttpApi) m_observationRecoveryHttpApi->stop();
    if (m_calculationHttpApi) m_calculationHttpApi->stop();
    if (m_derivedOutputs) m_derivedOutputs->stop();
    if (m_calculationRuntime) m_calculationRuntime->stop();
    if (m_calculationHistoryWriter) m_calculationHistoryWriter->stop();
    if (m_calculatedAlarms) m_calculatedAlarms->stop();
    if (m_runtimeCatalogHttpApi) m_runtimeCatalogHttpApi->stop();
    if (m_pointDiagnosticsHttpApi) m_pointDiagnosticsHttpApi->stop();
    if (m_auditArchiveHttpApi) m_auditArchiveHttpApi->stop();
    if (m_alarmHttpApi) m_alarmHttpApi->stop();
    if (m_alarmPipeline) {
        m_alarmPipeline->stop();
        if(m_alarmPipeline->pendingJobs()||m_alarmPipeline->failureCount()||m_alarmPipeline->rejectedCount()||m_alarmPipeline->cancelledCount())
            m_stopIssues.append(QStringLiteral("RECOVERY_ALARM_DRAIN_GAP"));
        m_alarmPipeline.reset();
    }
    stopPointCheckpoints();
    if (m_publicationPreparation) {
        QString publicationError;
        if (!m_publicationPreparation->stop(&publicationError)) {
            m_stopIssues.append(QStringLiteral("RECOVERY_PUBLICATION_STOP_FAILED"));
            qCWarning(lcApp).noquote()
                << QStringLiteral("发布准备工作线程停止失败：%1")
                       .arg(publicationError);
        }
    }
    if (m_draftArtifacts) {
        QString draftError;
        if (!m_draftArtifacts->stop(&draftError)) {
            m_stopIssues.append(QStringLiteral("RECOVERY_DRAFT_STOP_FAILED"));
            qCWarning(lcApp).noquote()
                << QStringLiteral("草稿工件工作线程停止失败：%1").arg(draftError);
        }
    }
    if(m_runtimeAuditJournal){
        m_runtimeAuditJournal->stop();const auto stats=m_runtimeAuditJournal->stats();
        if(stats.failed||stats.rejected||stats.storageError||stats.conflicts)m_stopIssues.append(QStringLiteral("RUNTIME_AUDIT_GAP"));
        if(stats.durablePending)m_stopIssues.append(QStringLiteral("RUNTIME_AUDIT_PENDING_DELIVERY"));
        m_runtimeAuditJournal.reset();
    }
    if (m_authentication) {
        QString authenticationError;
        if (!m_authentication->stop(&authenticationError)) {
            m_stopIssues.append(QStringLiteral("RECOVERY_AUTHENTICATION_STOP_FAILED"));
            qCWarning(lcApp).noquote()
                << QStringLiteral("认证工作线程停止失败：%1")
                       .arg(authenticationError);
        }
    }
    if(m_performanceJournal){
        for(auto &event:m_httpPerformance->take(true))m_performanceJournal->append(std::move(event));
        m_performanceJournal->stop();const auto stats=m_performanceJournal->stats();
        if(stats.failed||stats.rejected||stats.storageError||stats.conflicts)m_stopIssues.append(QStringLiteral("PERFORMANCE_LOG_GAP"));
        if(stats.durablePending)m_stopIssues.append(QStringLiteral("PERFORMANCE_LOG_PENDING_DELIVERY"));
        m_performanceJournal.reset();
    }
    m_modules.stopAll();
    m_started = false;
    qCInfo(lcApp) << "服务端已停止";
}

std::shared_ptr<project::IPackageRecoveryRuntimeGuard> Application::stopForRecovery(QDeadlineTimer deadline,QString *error)
{
    if(QThread::currentThread()!=thread()||!m_started||m_recoveryRuntime->fenced.load()
        ||deadline.remainingTime()<=0||deadline.remainingTime()>120000){
        if(error)*error=QStringLiteral("RECOVERY_RUNTIME_ENTRY_INVALID");return {};
    }
    m_recoveryRuntime->fenced.store(true); // Sticky, including all failure paths.
    try{
        stop();
        if(deadline.hasExpired()||!m_stopIssues.isEmpty()||listeningPort()||forwardListeningPort()){
            if(error)*error=m_stopIssues.isEmpty()?QStringLiteral("RECOVERY_RUNTIME_STOP_EXPIRED_OR_LISTENING"):m_stopIssues.join(u',');
            return {};
        }
        QByteArray locator;
        if(m_config.identity.enabled)locator=project::packageRecoveryStorageLocator(m_config.identity.mysql.host,
            m_config.identity.mysql.port,m_config.identity.mysql.databaseName);
        m_recoveryRuntime->ready.store(true);
        return std::make_shared<RecoveryRuntimeGuard>(m_recoveryRuntime,deadline,std::move(locator));
    }catch(...){if(error)*error=QStringLiteral("RECOVERY_RUNTIME_STOP_FAILED");return {};}
}

void Application::stopPointCheckpoints()
{
    if (!m_pointCheckpointService) return;
    m_pointCheckpointService->stop();
    const quint64 dropped = m_pointCheckpointService->droppedOnStopCount();
    if(dropped)m_stopIssues.append(QStringLiteral("RECOVERY_POINT_CHECKPOINT_DRAIN_GAP"));
    if (dropped > 0)
        qCWarning(lcApp).noquote()
            << QStringLiteral("实时检查点停止时有 %1 个待写视图未保存")
                   .arg(dropped);
    m_pointCheckpointService.reset();
}

void Application::stopHistoryBatches()
{
    QObject::disconnect(m_historyBatchConnection);
    m_historyBatchConnection = {};
    if (!m_historyBatchQueue) return;
    m_historyBatchQueue->stop();
    const quint64 dropped = m_historyBatchQueue->droppedOnStopCount();
    if(dropped)m_stopIssues.append(QStringLiteral("RECOVERY_HISTORY_DRAIN_GAP"));
    if (dropped > 0)
        qCWarning(lcApp).noquote()
            << QStringLiteral("历史队列停止时有 %1 个批次未保存").arg(dropped);
    m_historyBatchQueue.reset();
}

quint16 Application::listeningPort() const
{
    return m_started ? m_transport->boundPort() : 0;
}

quint16 Application::forwardListeningPort() const
{
    return m_started && m_forwardIngress ? m_forwardIngress->listeningPort() : 0;
}

bool Application::registerModules(QString *error)
{
    const std::array modules = {
        powercommscada::persistence::createModule(),
        powercommscada::identity::createModule(),
        powercommscada::project::createModule(),
        powercommscada::equipment::createModule(),
        powercommscada::integration::powercore::createModule(),
        powercommscada::integration::forward_::createModule(),
        powercommscada::realtime::createModule(),
        powercommscada::alarm::createModule(),
        powercommscada::event::createModule(),
        powercommscada::history::createModule(),
        powercommscada::report::createModule(),
        powercommscada::control::createModule(),
        powercommscada::rules::createModule(),
        powercommscada::screens::createModule(),
        powercommscada::diagnostics::createModule(),
    };

    for (auto module : modules) {
        if (!m_businessProfile.includesModule(module.id)) continue;
        if (!m_modules.add(std::move(module), error))
            return false;
    }
    m_modulesRegistered = true;
    return true;
}

void Application::registerRoutes()
{
    if (!m_webShellHttpApi) m_webShellHttpApi = std::make_unique<WebShellHttpApi>();
    QSet<QString> documentPaths;
    for (const QString &path : m_webShellHttpApi->documentRoutes()) {
        documentPaths.insert(path);
        m_transport->addRoute(QStringLiteral("GET"), path,
            [this, path](const transport::HttpRequest &) { return m_webShellHttpApi->asset(path); });
    }
    const auto webAssets = m_webShellHttpApi->assets();
    for (auto it = webAssets.cbegin(); it != webAssets.cend(); ++it) {
        if (documentPaths.contains(it.key())) continue;
        m_transport->addRoute(QStringLiteral("GET"), it.key(),
            [this, path = it.key()](const transport::HttpRequest &) { return m_webShellHttpApi->asset(path); });
    }
    m_transport->addRoute(QStringLiteral("GET"), QStringLiteral("/api/v1/web/host"),
        [](const transport::HttpRequest &request) {
            return AuthenticationHttpApi::webHost(request);
        });

    m_transport->addAsyncRoute(QStringLiteral("GET"), QStringLiteral("/api/v1/web/business"),
        [this](const transport::HttpRequest &request) {
            if(m_businessSelectionHttpApi)return m_businessSelectionHttpApi->read(request);
            return QtFuture::makeReadyValueFuture(AuthenticationHttpApi::webBusiness(request, m_config.businessPresentation));
        });

    m_transport->addAsyncRoute(QStringLiteral("GET"), QStringLiteral("/api/v1/web/context"),
        [this](const transport::HttpRequest &request) {
            if (m_authenticationHttpApi) return m_authenticationHttpApi->webContext(request);
            auto response = transport::HttpResponse::json(transport::makeErrorPayload(
                QStringLiteral("AUTH_SESSION_INVALID"), QStringLiteral("登录会话无效或已过期"), request.requestId, request.path), 401);
            response.headers.push_back({QByteArrayLiteral("Cache-Control"), QByteArrayLiteral("no-store")});
            return QtFuture::makeReadyValueFuture(std::move(response));
        });

    m_health.addCheck(QStringLiteral("business-runtime"), [this] {
        return HealthCheckResult{QStringLiteral("ok"), QStringLiteral("business=%1; modules=%2")
            .arg(m_businessProfile.selected() ? m_businessProfile.business : QStringLiteral("unconfigured"),
                 m_modules.startedModuleIds().join(u','))};
    });

    m_health.addCheck(QStringLiteral("module-lifecycle"), [this]() {
        if (m_modules.isStarted()) {
            return HealthCheckResult{
                QStringLiteral("ok"),
                QStringLiteral("模块边界已装配；不表示对应业务能力已经实现")};
        }
        return HealthCheckResult{QStringLiteral("failed"), QStringLiteral("模块生命周期未启动")};
    });

    m_health.addCheck(QStringLiteral("transport"), [this]() {
        if (m_transport->boundPort() != 0)
            return HealthCheckResult{};

        return HealthCheckResult{QStringLiteral("failed"), QStringLiteral("HTTP 传输层未监听")};
    });

    if (m_config.forwardIngress.enabled && m_businessProfile.selected()) {
        m_health.addCheck(QStringLiteral("forward-ingress"), [this]() {
            return m_forwardIngress && m_forwardIngress->listeningPort() != 0
                ? HealthCheckResult{}
                : HealthCheckResult{QStringLiteral("failed"),
                                    QStringLiteral("Forward TLS 入口未监听")};
        });
        m_health.addCheck(QStringLiteral("forward-channel-states"), [this]() {
            if(!m_forwardIngress)return HealthCheckResult{QStringLiteral("degraded"),QStringLiteral("Forward入口不可用")};
            const auto stats=m_forwardIngress->channelStateStats();
            return HealthCheckResult{(stats.droppedBatches||stats.probeTimeouts)?QStringLiteral("degraded"):QStringLiteral("ok"),
                QStringLiteral("entries=%1; encodedBytes=%2; droppedBatches=%3; probeTimeouts=%4").arg(stats.entries).arg(stats.encodedBytes).arg(stats.droppedBatches).arg(stats.probeTimeouts)};
        });
        if(m_config.identity.enabled)m_health.addCheck(QStringLiteral("network-log"),[this]{
            if(!m_networkJournal||!m_networkObservations)return HealthCheckResult{QStringLiteral("degraded"),QStringLiteral("网络记录器未运行")};
            const auto journal=m_networkJournal->stats();const auto observed=m_networkObservations->stats();
            return HealthCheckResult{journal.healthy()&&!observed.invalid&&!observed.capacityRejected&&!observed.recordRejected?QStringLiteral("ok"):QStringLiteral("degraded"),
                journal.description()+QStringLiteral("; ")+observed.description()};
        });
        if (m_businessProfile.fullScada()) {
        m_health.addCheck(QStringLiteral("raw-observation-transport"), [this]() {
            if(!m_forwardIngress)return HealthCheckResult{QStringLiteral("failed"),QStringLiteral("Forward入口不可用")};
            const auto s=m_forwardIngress->observationTransportStats();
            return HealthCheckResult{s["failures"].toString()!=QStringLiteral("0")||s["overflows"].toString()!=QStringLiteral("0")||s["deferredGroups"].toString()!=QStringLiteral("0")?QStringLiteral("degraded"):QStringLiteral("ok"),
                QString::fromUtf8(QJsonDocument(s).toJson(QJsonDocument::Compact))};
        });
        }
        m_health.addCheck(QStringLiteral("realtime-storage"), [this]() {
            if (!m_forwardIngress) return HealthCheckResult{QStringLiteral("failed"), QStringLiteral("Forward入口不可用")};
            const auto metrics = m_forwardIngress->pointStoreMetrics();
            return HealthCheckResult{metrics.capacityRejections ? QStringLiteral("degraded") : QStringLiteral("ok"),
                QStringLiteral("residentRoots=%1; residentPages=%2; copiedPages=%3; capacityRejections=%4; materializations=%5")
                    .arg(metrics.residentRoots).arg(metrics.residentPages).arg(metrics.copiedPages)
                    .arg(metrics.capacityRejections).arg(metrics.materializations)};
        });
        m_health.addCheck(QStringLiteral("realtime-partitions"), [this]() {
            if (!m_forwardIngress) return HealthCheckResult{QStringLiteral("failed"), QStringLiteral("Forward入口不可用")};
            const auto s = m_forwardIngress->partitionStats();
            return HealthCheckResult{(s.unloadedRoutes || s.status.stale || s.status.missing)
                    ? QStringLiteral("degraded") : QStringLiteral("ok"),
                QStringLiteral("routes=%1; unloadedRoutes=%2; partitions=%3; current=%4; stale=%5; missing=%6; points=%7; applied=%8; rejected=%9; resynchronizations=%10")
                    .arg(s.routes).arg(s.unloadedRoutes).arg(s.status.partitions).arg(s.status.current)
                    .arg(s.status.stale).arg(s.status.missing).arg(s.status.points).arg(s.status.applied)
                    .arg(s.status.rejected).arg(s.status.resynchronizations)};
        });
        m_health.addCheck(QStringLiteral("point-checkpoints"), [this]() {
            if (!m_pointCheckpointService)
                return HealthCheckResult{QStringLiteral("failed"),
                    QStringLiteral("实时检查点写入服务未装配")};
            const bool backlogAfterFailure = m_pointCheckpointService->failureCount() > 0
                && m_pointCheckpointService->pendingStreams() > 0;
            const bool rejected = m_pointCheckpointService->rejectedCount() > 0;
            return HealthCheckResult{backlogAfterFailure || rejected
                    ? QStringLiteral("degraded") : QStringLiteral("ok"),
                QStringLiteral("saved=%1; pending=%2; failures=%3; rejected=%4; coalesced=%5; maxPendingStreams=%6")
                    .arg(m_pointCheckpointService->savedCount())
                    .arg(m_pointCheckpointService->pendingStreams())
                    .arg(m_pointCheckpointService->failureCount())
                    .arg(m_pointCheckpointService->rejectedCount())
                    .arg(m_pointCheckpointService->coalescedCount())
                    .arg(PointCheckpointService::MaximumPendingStreams)};
        });
        m_health.addCheck(QStringLiteral("history-batches"), [this]() {
            if (!m_historyBatchQueue)
                return HealthCheckResult{QStringLiteral("failed"),
                    QStringLiteral("历史批量写入服务未装配")};
            const bool degraded = m_historyBatchQueue->rejectedCount() > 0
                || (m_historyBatchQueue->failureCount() > 0
                    && m_historyBatchQueue->pendingBatches() > 0);
            return HealthCheckResult{
                degraded ? QStringLiteral("degraded") : QStringLiteral("ok"),
                QStringLiteral("committedBatches=%1; samples=%2; pendingBatches=%3; pendingUpdates=%4; failures=%5; rejected=%6; maxPendingBatches=%7; maxPendingUpdates=%8")
                    .arg(m_historyBatchQueue->committedBatches())
                    .arg(m_historyBatchQueue->committedSamples())
                    .arg(m_historyBatchQueue->pendingBatches())
                    .arg(m_historyBatchQueue->pendingUpdates())
                    .arg(m_historyBatchQueue->failureCount())
                    .arg(m_historyBatchQueue->rejectedCount())
                    .arg(history::HistoryBatchQueue::MaximumPendingBatches)
                    .arg(history::HistoryBatchQueue::MaximumPendingUpdates)};
        });
        QStringList stages{QStringLiteral("forward-ingress"),
                           QStringLiteral("forward-channel-states"),
                           QStringLiteral("realtime-storage"),
                           QStringLiteral("raw-observation-transport"),
                           QStringLiteral("point-checkpoints"),
                           QStringLiteral("history-batches")};
        if (m_config.identity.enabled && m_businessProfile.fullScada())
            stages.append({QStringLiteral("alarm-anchor-ingress"),
                           QStringLiteral("alarm-pipeline"),
                           QStringLiteral("event-history-recovery"),
                           QStringLiteral("alarm-event-recovery"),
                           QStringLiteral("calculations"),
                           QStringLiteral("calculation-history"),
                           QStringLiteral("calculated-alarms"),
                           QStringLiteral("derived-outputs")});
        if (!m_businessProfile.fullScada()) stages.removeAll(QStringLiteral("raw-observation-transport"));
        if (m_config.identity.enabled && !m_businessProfile.fullScada())
            stages.append(QStringLiteral("event-history-recovery"));
        m_health.addSummary(QStringLiteral("data-pipeline"), std::move(stages));
    }

    if (m_config.identity.enabled && m_businessProfile.selected()) {
        m_health.addCheck(QStringLiteral("draft-artifacts"), [this] {
            if (!m_draftArtifacts || !m_draftArtifacts->isRunning())
                return HealthCheckResult{QStringLiteral("failed"),
                    QStringLiteral("草稿工件工作线程未运行")};
            const auto metrics = m_draftArtifacts->metrics();
            return HealthCheckResult{
                metrics.rejectedCapacity > 0 ? QStringLiteral("degraded")
                    : QStringLiteral("ok"),
                QStringLiteral("inFlight=%1; queued=%2; processed=%3; rejectedCapacity=%4; rejectedShutdown=%5")
                    .arg(metrics.inFlight).arg(metrics.queued)
                    .arg(metrics.processed).arg(metrics.rejectedCapacity)
                    .arg(metrics.rejectedShutdown)};
        });
    }

    m_transport->addRoute(QStringLiteral("GET"), kHealthPath,
                          [this](const transport::HttpRequest &) {
                              auto report = m_health.buildReport();
                              report.insert(QStringLiteral("business"), m_businessProfile.selected()
                                  ? m_businessProfile.business : QStringLiteral("unconfigured"));
                              return transport::HttpResponse::json(report);
                          });

    if (m_config.identity.enabled && m_authentication) {
        AuthenticationHttpPolicy policy;
        for (const QString &origin : m_config.identity.allowedOrigins)
            policy.allowedOrigins.insert(origin);
        const QSet<QString> allowedOrigins = policy.allowedOrigins;
        if(m_config.auditJournal.directory.isEmpty())
            m_runtimeAuditJournal=std::make_unique<AuditJournal>(createMySqlAuditSinkFactory(m_config.identity,m_secrets));
        else m_runtimeAuditJournal=std::make_unique<AuditJournal>(createMySqlReliableAuditSinkFactory(m_config.identity,m_secrets),
            AuditSpool::Options{m_config.auditJournal.directory+"/runtime",m_config.auditJournal.instanceId,"runtime",m_config.auditJournal.maximumBytes});
        if(m_config.auditJournal.directory.isEmpty())m_performanceJournal=std::make_unique<AuditJournal>(
            createMySqlAuditSinkFactory(m_config.identity,m_secrets),"performance","performance.journal");
        else m_performanceJournal=std::make_unique<AuditJournal>(createMySqlReliableAuditSinkFactory(m_config.identity,m_secrets),
            AuditSpool::Options{m_config.auditJournal.directory+"/performance",m_config.auditJournal.instanceId,"performance",m_config.auditJournal.maximumBytes},
            "performance","performance.journal");
        m_health.addCheck("performance-log",[this]{
            if(!m_performanceJournal)return HealthCheckResult{QStringLiteral("degraded"),QStringLiteral("性能记录器未运行")};
            const auto stats=m_performanceJournal->stats();return HealthCheckResult{stats.healthy()?QStringLiteral("ok"):QStringLiteral("degraded"),stats.description()};
        });
        m_performanceTimer.setInterval(1000);
        QObject::disconnect(&m_performanceTimer,nullptr,this,nullptr);
        connect(&m_performanceTimer,&QTimer::timeout,this,[this,ticks=0]() mutable {
            const bool rotate=++ticks>=60;if(rotate)ticks=0;
            if(m_performanceJournal)for(auto &event:m_httpPerformance->take(rotate))m_performanceJournal->append(std::move(event));
        });
        m_performanceTimer.start();
        const identity::audit::AuditEventRecorder runtimeAudit=[this](identity::audit::AuditEvent event){
            return m_runtimeAuditJournal && m_runtimeAuditJournal->append(std::move(event));
        };
        m_health.addCheck("runtime-audit",[this]{
            if(!m_runtimeAuditJournal)return HealthCheckResult{QStringLiteral("degraded"),QStringLiteral("日志记录器未运行")};
            const auto stats=m_runtimeAuditJournal->stats();
            return HealthCheckResult{stats.healthy()?QStringLiteral("ok"):QStringLiteral("degraded"),stats.description()};
        });
        m_authenticationHttpApi = std::make_unique<AuthenticationHttpApi>(
            *m_authentication, policy, TrustedRequestSource{}, m_config.patrolUdpSimulation.projectId,
            m_config.patrolUdpSimulation.nodeId, m_config.patrolUdpSimulation.remotePort,
            m_config.patrolUdpSimulation.simulatedInputDeclared,runtimeAudit,m_businessProfile.webModules());
        if((m_config.businessPresentation.isEmpty()&&!m_config.businessSelection.directory.isEmpty())||!m_config.instanceControl.directory.isEmpty()) {
            const bool instance=!m_config.instanceControl.directory.isEmpty();
            m_businessSelectionHttpApi=std::make_unique<BusinessSelectionHttpApi>(*m_authentication,policy,instance?m_config.instanceControl.directory:m_config.businessSelection.directory,instance?m_config.instanceControl.instanceId:m_config.businessSelection.instanceId,m_businessCommitGate,m_businessProfile.business,
                [this](const QString &business) {
                    if(!m_config.instanceControl.directory.isEmpty())return; // SQLite supervisor owns the process transition.
                    QMetaObject::invokeMethod(this, [this,business] {
                        if (!m_started || m_businessProfile.business==business || m_businessRestartRequested) return;
                        m_businessRestartRequested = true;
                        emit businessRuntimeRestartRequested();
                    }, Qt::QueuedConnection);
                }, [settings=m_config.identity,secrets=m_secrets](const std::function<void()> &action)->persistence::DbResult<bool>{
                    QString password;
                    if(!settings.mysql.allowEmptyPassword){
                        const auto secret=secrets->resolve(settings.mysql.passwordSecretRef);
                        if(!secret.succeeded())return persistence::DbResult<bool>::failure({persistence::DbErrorCode::Unavailable,
                            QStringLiteral("无法核验工程状态"),QStringLiteral("BUSINESS_PROJECT_SECRET_UNAVAILABLE"),true});
                        password=QString::fromUtf8(secret.value->bytes());
                    }
                    persistence::mysql::MySqlProbeConfig connection;
                    connection.host=settings.mysql.host;connection.port=settings.mysql.port;
                    connection.databaseName=settings.mysql.databaseName;connection.username=settings.mysql.username;
                    connection.connectOptions=settings.mysql.connectOptions;
                    auto repository=persistence::mysql::MySqlProjectRepository::connect(connection,password);
                    password.fill(QChar{});password.clear();
                    if(!repository)return persistence::DbResult<bool>::failure(repository.error());
                    return repository.value()->withUnconfiguredInstance(action);
                },instance,m_config.instanceControl.version);
            m_health.addCheck(QStringLiteral("business-selection-worker"),[this]{return HealthCheckResult{
                m_businessSelectionHttpApi->rejectedCount()?QStringLiteral("degraded"):QStringLiteral("ok"),
                QStringLiteral("capacity=4; workers=1; inFlight=%1; rejected=%2").arg(m_businessSelectionHttpApi->inFlight()).arg(m_businessSelectionHttpApi->rejectedCount())};});
            m_transport->addAsyncRoute(QStringLiteral("POST"),QStringLiteral("/api/v1/web/business"),[this](const transport::HttpRequest &r){return m_businessSelectionHttpApi->initialize(r);});
            m_transport->addAsyncRoute(QStringLiteral("POST"),QStringLiteral("/api/v1/web/business/reselect"),[this](const transport::HttpRequest &r){return m_businessSelectionHttpApi->reselect(r);});
            m_transport->addAsyncRoute(QStringLiteral("GET"),QStringLiteral("/api/v1/web/business/operation"),[this](const transport::HttpRequest &r){return m_businessSelectionHttpApi->operation(r);});
        }
        m_identityAdministrationHttpApi = std::make_unique<IdentityAdministrationHttpApi>(*m_authentication, policy,!m_config.auditArchiveRead.manifestFile.isEmpty());
        const auto systemDataDirectory = !m_config.businessSelection.directory.isEmpty()
            ? QFileInfo(m_config.businessSelection.directory).absolutePath()
            : (!m_config.auditJournal.directory.isEmpty() ? QFileInfo(m_config.auditJournal.directory).absolutePath() : QString{});
        m_systemInfoService=std::make_unique<SystemInfoService>(systemDataDirectory,m_config.auditJournal.directory);
        m_systemInfoHttpApi=std::make_unique<SystemInfoHttpApi>(*m_authentication,*m_systemInfoService);
        m_transport->addAsyncRoute(QStringLiteral("GET"),QStringLiteral("/api/v1/system/info"),[this](const transport::HttpRequest &r){return m_systemInfoHttpApi->read(r,false);});
        m_transport->addAsyncRoute(QStringLiteral("GET"),QStringLiteral("/api/v1/system/metrics"),[this](const transport::HttpRequest &r){return m_systemInfoHttpApi->read(r,true);});
        persistence::mysql::MySqlProbeConfig archiveTarget;archiveTarget.host=m_config.identity.mysql.host;archiveTarget.port=m_config.identity.mysql.port;archiveTarget.databaseName=m_config.identity.mysql.databaseName;
        m_auditArchiveHttpApi=std::make_unique<AuditArchiveHttpApi>(*m_authentication,createAuditArchiveReader(m_config.auditArchiveRead,persistence::mysql::MySqlAuditRepository::targetDigest(archiveTarget)));
        m_transport->addAsyncRoute(QStringLiteral("GET"),QStringLiteral("/api/v1/iam/audit-archive"),[this](const transport::HttpRequest &r){return m_auditArchiveHttpApi->read(r);});
        m_health.addCheck(QStringLiteral("audit-archive-read"),[this]{return HealthCheckResult{m_auditArchiveHttpApi->rejectedCount()?QStringLiteral("degraded"):QStringLiteral("ok"),
            QStringLiteral("enabled=%1; capacity=2; workers=1; inFlight=%2; rejected=%3").arg(!m_config.auditArchiveRead.manifestFile.isEmpty()).arg(m_auditArchiveHttpApi->inFlight()).arg(m_auditArchiveHttpApi->rejectedCount())};});
        m_transport->addAsyncRoute(QStringLiteral("GET"), QStringLiteral("/api/v1/iam/administration"),
            [this](const transport::HttpRequest &request) { return m_identityAdministrationHttpApi->read(request); });
        m_transport->addAsyncRoute(QStringLiteral("POST"), QStringLiteral("/api/v1/iam/administration"),
            [this](const transport::HttpRequest &request) { return m_identityAdministrationHttpApi->mutate(request); });
        m_transport->addAsyncRoute(
            QStringLiteral("POST"), kLoginPath,
            [this](const transport::HttpRequest &request) {
                return m_authenticationHttpApi->login(request);
            });
        m_transport->addAsyncRoute(
            QStringLiteral("GET"), kCurrentSessionPath,
            [this](const transport::HttpRequest &request) {
                return m_authenticationHttpApi->currentSession(request);
            });
        m_transport->addAsyncRoute(
            QStringLiteral("POST"), kLogoutPath,
            [this](const transport::HttpRequest &request) {
                return m_authenticationHttpApi->logout(request);
            });
        m_transport->addAsyncRoute(
            QStringLiteral("POST"), kPasswordChangePath,
            [this](const transport::HttpRequest &request) {
                return m_authenticationHttpApi->changePassword(request);
            });
        m_transport->addAsyncRoute(
            QStringLiteral("GET"), kUserLookupPath,
            [this](const transport::HttpRequest &request) {
                const QStringList fields = request.query.split(u'&');
                for (const QString &field : fields) {
                    if (field.startsWith(QStringLiteral("userId=")))
                        return m_authenticationHttpApi->lookupUser(request);
                }
                return m_authenticationHttpApi->listUsers(request);
            });
        if (!m_businessProfile.selected()) return;

        m_runtimeCatalogHttpApi = std::make_unique<RuntimeCatalogHttpApi>(
            *m_authentication, createMySqlRuntimeCatalogBackendFactory(m_config.identity, m_secrets));
        m_pointDiagnosticsHttpApi = std::make_unique<PointDiagnosticsHttpApi>(
            *m_authentication, createMySqlRuntimeCatalogBackendFactory(m_config.identity, m_secrets),
            [this](QStringView projectId, QStringView nodeId) {
                return readPointDiagnosticRuntime(m_forwardIngress.get(), projectId, nodeId);
            });
        m_transport->addAsyncRoute(QStringLiteral("GET"), QStringLiteral("/api/v1/diagnostics/point"),
            [this](const transport::HttpRequest &request) { return m_pointDiagnosticsHttpApi->point(request); });
        m_health.addCheck(QStringLiteral("point-diagnostics"), [this] {
            return HealthCheckResult{m_pointDiagnosticsHttpApi->rejectedCount() ? QStringLiteral("degraded") : QStringLiteral("ok"),
                QStringLiteral("inFlight=%1; rejected=%2").arg(m_pointDiagnosticsHttpApi->inFlight())
                    .arg(m_pointDiagnosticsHttpApi->rejectedCount())};
        });
        m_transport->addAsyncRoute(QStringLiteral("GET"), QStringLiteral("/api/v1/runtime/catalog/projects"),
            [this](const transport::HttpRequest &request) { return m_runtimeCatalogHttpApi->projects(request); });
        m_transport->addAsyncRoute(QStringLiteral("GET"), QStringLiteral("/api/v1/runtime/catalog/channels"),
            [this](const transport::HttpRequest &request) { return m_runtimeCatalogHttpApi->channels(request); });
        m_transport->addAsyncRoute(QStringLiteral("GET"), QStringLiteral("/api/v1/runtime/catalog/points"),
            [this](const transport::HttpRequest &request) { return m_runtimeCatalogHttpApi->points(request); });
        m_health.addCheck(QStringLiteral("runtime-catalog"), [this] {
            return HealthCheckResult{m_runtimeCatalogHttpApi->rejectedCount() ? QStringLiteral("degraded") : QStringLiteral("ok"),
                QStringLiteral("inFlight=%1; rejected=%2").arg(m_runtimeCatalogHttpApi->inFlight()).arg(m_runtimeCatalogHttpApi->rejectedCount())};
        });
        if (m_businessProfile.fullScada())
            m_screenHttpApi = std::make_unique<ScreenHttpApi>(*m_authentication, policy,
                createMySqlScreenHttpBackendFactory(m_config.identity, m_secrets));
        m_forwardingHttpApi = std::make_unique<ForwardingHttpApi>(*m_authentication, policy,
            createMySqlForwardingHttpBackendFactory(m_config.identity, m_secrets),
            [this](QStringView node,QStringView project,QStringView revision){if(m_forwardIngress)return m_forwardIngress->forwardingState(node,project,revision);auto value=ForwardChannelStateMonitor::unknown();value["runtimeStatistics"]=QJsonArray{};return value;});
        if (m_businessProfile.fullScada()) {
        m_observationRecoveryHttpApi=std::make_unique<ObservationRecoveryHttpApi>(*m_authentication,policy,m_config.identity,m_secrets,
            [this](QString project,QString node,QString revision,QString operation,QString installation,std::function<bool()> authorized,QString actor,identity::audit::AuditContext audit){
                using Result=persistence::DbResult<AlarmObservationInstallResult>;
                if(!m_alarmPipeline)return QtFuture::makeReadyValueFuture(Result::failure({persistence::DbErrorCode::Unavailable,{},"RECOVERY_PIPELINE_UNAVAILABLE",false}));
                return m_alarmPipeline->installObservationRecovery(std::move(project),std::move(node),std::move(revision),std::move(operation),std::move(installation),std::move(authorized),std::move(actor),std::move(audit));
            });
        m_transport->addAsyncRoute("GET","/api/v1/alarms/observation-recovery/boundaries",[this](const auto &r){return m_observationRecoveryHttpApi->boundaries(r);});
        m_transport->addAsyncRoute("POST","/api/v1/alarms/observation-recovery/prepare",[this](const auto &r){return m_observationRecoveryHttpApi->prepare(r);});
        m_transport->addAsyncRoute("POST","/api/v1/alarms/observation-recovery/install",[this](const auto &r){return m_observationRecoveryHttpApi->install(r);});
        m_transport->addAsyncRoute("GET","/api/v1/alarms/observation-recovery/operation",[this](const auto &r){return m_observationRecoveryHttpApi->operation(r);});
        m_transport->addAsyncRoute("GET","/api/v1/alarms/observation-recovery/installation",[this](const auto &r){return m_observationRecoveryHttpApi->installation(r);});
        m_calculationHttpApi = std::make_unique<CalculationHttpApi>(*m_authentication, policy,
            createMySqlCalculationHttpBackendFactory(m_config.identity, m_secrets));
        m_calculationRuntime = std::make_unique<CalculationRuntime>(
            [this](QStringView node,QStringView project){return m_forwardIngress?m_forwardIngress->pointView(node,project):nullptr;},
            [this](QStringView project,QStringView revision){const auto stamp=m_scopeRuntime?m_scopeRuntime->currentStamp(project):std::nullopt;
                return stamp&&stamp->revisionId==revision&&m_scopeRuntime->isOpen(project);},
            createMySqlCalculationLoader(m_config.identity,m_secrets));
        if(m_forwardIngress)connect(m_forwardIngress.get(),&ForwardIngress::pointValuesChanged,m_calculationRuntime.get(),&CalculationRuntime::observe);
        m_calculationHttpApi->setPreviewReader([this](const rules::CalculationConfiguration &draft){return m_calculationRuntime->preview(draft);});
        m_transport->addAsyncRoute("POST", "/api/v1/calculations/preview",
            [this](const auto &request){return m_calculationHttpApi->preview(request);});
        m_derivedOutputs=std::make_unique<DerivedOutputCoordinator>(*m_calculationRuntime,m_forwardIngress.get(),m_scopeRuntime,
            createMySqlDerivedOutputLoader(m_config.identity,m_secrets));
        m_health.addCheck("derived-outputs",[this]{return HealthCheckResult{
            m_derivedOutputs&&m_derivedOutputs->healthy()?QStringLiteral("ok"):QStringLiteral("degraded"),
            QStringLiteral("rejected=%1").arg(m_derivedOutputs?m_derivedOutputs->rejectedCount():0)};});
        m_calculatedAlarms=std::make_unique<CalculatedAlarmPipeline>(m_config.identity,m_secrets);
        connect(m_calculationRuntime.get(),&CalculationRuntime::changed,this,[this](const QString &project,const QString &point){
            const auto view=m_calculationRuntime->point(project,point);if(!view||!m_calculatedAlarms)return;
            const auto proof=m_calculationRuntime->executionGuard(project,view->revisionId,view->executionId,point);
            m_calculatedAlarms->observe(calculatedPointJson(*view),[proof,scopes=m_scopeRuntime,project,revision=view->revisionId]{
                const auto stamp=scopes?scopes->currentStamp(project):std::nullopt;return proof()&&stamp&&stamp->revisionId==revision&&scopes->isOpen(project);
            },view->boundary);
        });
        m_health.addCheck("calculated-alarms",[this]{return HealthCheckResult{
            m_calculatedAlarms&&!m_calculatedAlarms->failureCount()&&!m_calculatedAlarms->rejectedCount()?QStringLiteral("ok"):QStringLiteral("degraded"),
            QStringLiteral("rejected=%1; failed=%2").arg(m_calculatedAlarms?m_calculatedAlarms->rejectedCount():0).arg(m_calculatedAlarms?m_calculatedAlarms->failureCount():0)};});
        m_calculationHistoryWriter=std::make_unique<CalculationHistoryWriter>(m_config.identity,m_secrets);
        connect(m_calculationHistoryWriter.get(),&CalculationHistoryWriter::sampleRejected,this,
            [](const QString &project,const QString &point,const QString &code){
                qCWarning(lcApp).noquote()<<QStringLiteral("计算历史样本被明确拒绝：工程 %1，点 %2，原因 %3").arg(project,point,code);
            });
        connect(m_calculationRuntime.get(),&CalculationRuntime::changed,this,[this](const QString &project,const QString &point){
            const auto value=m_calculationRuntime->point(project,point);
            if(value&&m_calculationHistoryWriter)m_calculationHistoryWriter->submit(calculatedPointJson(*value));
        });
        m_health.addCheck("calculation-history",[this]{return HealthCheckResult{
            m_calculationHistoryWriter&&m_calculationHistoryWriter->healthy()?QStringLiteral("ok"):QStringLiteral("degraded"),
            QStringLiteral("rejected=%1; last=%2; stats=%3").arg(m_calculationHistoryWriter?m_calculationHistoryWriter->rejectedCount():0)
                .arg(m_calculationHistoryWriter?m_calculationHistoryWriter->lastFailureCode():QString{})
                .arg(QString::fromUtf8(QJsonDocument(m_calculationHistoryWriter?m_calculationHistoryWriter->statistics():QJsonObject{}).toJson(QJsonDocument::Compact)))};});
        m_calculatedPointWebSocketApi=std::make_unique<CalculatedPointWebSocketApi>(*m_calculationHttpApi,*m_calculationRuntime,allowedOrigins);
        m_transport->addWebSocketRoute("/api/v1/calculations/subscribe",
            [this](const transport::HttpRequest &r){return m_calculatedPointWebSocketApi->canAccept(r);},
            [this](const transport::HttpRequest &r,transport::IWebSocketPeer *peer){m_calculatedPointWebSocketApi->accept(r,peer);});
        m_transport->addWebSocketRoute("/api/v1/calculations/points/subscribe",
            [this](const transport::HttpRequest &r){return m_calculatedPointWebSocketApi->canAcceptSet(r);},
            [this](const transport::HttpRequest &r,transport::IWebSocketPeer *peer){m_calculatedPointWebSocketApi->acceptSet(r,peer);});
        m_health.addCheck("calculations",[this]{return HealthCheckResult{
            m_calculationRuntime&&m_calculationRuntime->healthy()?QStringLiteral("ok"):QStringLiteral("degraded"),
            QStringLiteral("rejected=%1").arg(m_calculationRuntime?m_calculationRuntime->rejectedCount():0)};});
        m_transport->addAsyncRoute("GET", "/api/v1/calculations/point",
            [this](const auto &request) { return m_calculationHttpApi->latest(request); });
        m_transport->addAsyncRoute("GET", "/api/v1/calculations/draft",
            [this](const auto &request) { return m_calculationHttpApi->draft(request); });
        m_transport->addAsyncRoute("PUT", "/api/v1/calculations/draft",
            [this](const auto &request) { return m_calculationHttpApi->saveDraft(request); });
        m_transport->addAsyncRoute("GET", "/api/v1/calculations/published",
            [this](const auto &request) { return m_calculationHttpApi->published(request); });
        m_transport->addAsyncRoute("GET", "/api/v1/calculations/sources",
            [this](const auto &request) { return m_calculationHttpApi->sources(request); });
        m_transport->addAsyncRoute("GET", "/api/v1/calculations/operations",
            [this](const auto &request) { return m_calculationHttpApi->operation(request); });
        }
        m_transport->addAsyncRoute(QStringLiteral("GET"), QStringLiteral("/api/v1/forwarding/draft"),
            [this](const transport::HttpRequest &request) { return m_forwardingHttpApi->draft(request); });
        m_transport->addAsyncRoute(QStringLiteral("PUT"), QStringLiteral("/api/v1/forwarding/draft"),
            [this](const transport::HttpRequest &request) { return m_forwardingHttpApi->saveDraft(request); });
        m_transport->addAsyncRoute(QStringLiteral("POST"), QStringLiteral("/api/v1/forwarding/inspect-rcd"),
            [this](const transport::HttpRequest &request) { return m_forwardingHttpApi->inspectRcd(request); });
        m_transport->addAsyncRoute(QStringLiteral("GET"), QStringLiteral("/api/v1/forwarding/sources"),
            [this](const transport::HttpRequest &request) { return m_forwardingHttpApi->sources(request); });
        m_transport->addAsyncRoute(QStringLiteral("POST"), QStringLiteral("/api/v1/forwarding/sources/page"),
            [this](const transport::HttpRequest &request) { return m_forwardingHttpApi->sourcePage(request); });
        m_transport->addAsyncRoute("GET", "/api/v1/forwarding/runtime", [this](const auto &request){return m_forwardingHttpApi->runtime(request);});
        m_transport->addAsyncRoute(QStringLiteral("GET"), QStringLiteral("/api/v1/forwarding/published"),
            [this](const transport::HttpRequest &request) { return m_forwardingHttpApi->published(request); });
        m_transport->addAsyncRoute(QStringLiteral("GET"), QStringLiteral("/api/v1/forwarding/operations"),
            [this](const transport::HttpRequest &request) { return m_forwardingHttpApi->operation(request); });
        m_health.addCheck(QStringLiteral("forwarding-tasks"), [this] {
            return HealthCheckResult{m_forwardingHttpApi->rejectedCount() ? QStringLiteral("degraded") : QStringLiteral("ok"),
                QStringLiteral("inFlight=%1; rejected=%2").arg(m_forwardingHttpApi->inFlight()).arg(m_forwardingHttpApi->rejectedCount())};
        });
        if (m_businessProfile.fullScada()) {
        const auto controlRuntime=[this](QStringView project,const control::ControlTarget &target){
            auto state=readControlRuntime(m_forwardIngress.get(),project,target);
            if(m_scopeRuntime&&!m_scopeRuntime->isOpen(project))return decltype(state){};
            if(state)state->feedbackMonitoring=m_controlFeedback&&m_controlFeedback->healthy();return state;
        };
        m_controlFeedback=std::make_unique<ControlFeedbackPipeline>(createMySqlControlHttpBackendFactory(m_config.identity,m_secrets),controlRuntime,m_config.controlEnabled);
        m_health.addCheck("control-feedback",[this]{return HealthCheckResult{m_controlFeedback->healthy()?QStringLiteral("ok"):QStringLiteral("degraded"),QStringLiteral("rejected=%1; protocolEnabled=%2").arg(m_controlFeedback->rejectedCount()).arg(m_config.protocolControlEnabled&&m_config.controlEnabled)};});
        const auto controlBackendFactory=createMySqlControlHttpBackendFactory(m_config.identity,m_secrets);
        const auto persistExecution=[controlBackendFactory](const control::ControlCommand &command,const QJsonObject &request,std::function<bool()> authorize){
            auto backend=controlBackendFactory();return backend&&bool(backend->repository().saveExecutionEvidence(command,request,std::move(authorize)));
        };
        const auto controlDispatch=[this,persistExecution](const control::ControlCommand &command,std::function<bool()> authorize){
            if(m_scopeRuntime&&!m_scopeRuntime->isOpen(command.projectId))return QJsonObject{{"accepted",false},{"code","SCOPE_CLOSED"}};
            auto before=[persistExecution,authorize](const auto &c,const auto &request){return persistExecution(c,request,authorize);};
            auto guard=m_scopeRuntime?m_scopeRuntime->guard(m_scopeRuntime->generation(),command.projectId,true):transport::OutboundGuard{};
            return dispatchControl(m_forwardIngress.get(),command,std::move(authorize),std::move(before),std::move(guard));
        };
        m_automaticScenes = std::make_unique<AutomaticScenePipeline>(
            createMySqlControlHttpBackendFactory(m_config.identity,m_secrets),
            controlRuntime,
            controlDispatch,m_config.controlEnabled,
            [this](const alarm::AlarmTransition &transition){return m_alarmPipeline?m_alarmPipeline->automationPermit(transition):QString{};},m_config.automaticProtocolControlEnabled,
            [this](const alarm::AlarmTransition &transition,QStringView permit){return m_alarmPipeline?m_alarmPipeline->automationDependencies(transition,permit):QSet<realtime::PointDependencySource>{};});
        m_health.addCheck("automatic-scenes",[this]{return HealthCheckResult{m_automaticScenes->rejectedCount()?QStringLiteral("degraded"):QStringLiteral("ok"),
            QStringLiteral("enabled=%1; protocolEnabled=%4; completed=%2; rejected=%3").arg(m_config.controlEnabled).arg(m_automaticScenes->completedCount()).arg(m_automaticScenes->rejectedCount()).arg(m_config.automaticProtocolControlEnabled)};});
        m_controlHttpApi = std::make_unique<ControlHttpApi>(*m_authentication, policy,
            createMySqlControlHttpBackendFactory(m_config.identity,m_secrets),
            controlRuntime,controlDispatch,m_config.controlEnabled,m_config.protocolControlEnabled,m_config.automaticProtocolControlEnabled,m_config.protocolControlReleaseEnabled,
            [this](const auto &command,const auto &fields,std::function<bool()> authorize){
                auto guard=m_scopeRuntime?m_scopeRuntime->guard(m_scopeRuntime->generation(),command.projectId,!fields.isEmpty()):transport::OutboundGuard{};
                return exchangeControlRecovery(m_forwardIngress.get(),command,fields,std::move(authorize),std::move(guard));});
        m_transport->addAsyncRoute("GET", "/api/v1/control/targets", [this](const auto &r){return m_controlHttpApi->targets(r);});
        m_transport->addAsyncRoute("GET", "/api/v2/control/targets", [this](const auto &r){return m_controlHttpApi->targetPage(r);});
        m_transport->addAsyncRoute("POST", "/api/v2/control/targets/patch", [this](const auto &r){return m_controlHttpApi->patchTargets(r);});
        m_transport->addAsyncRoute("GET", "/api/v2/control/target-operations", [this](const auto &r){return m_controlHttpApi->patchOperation(r);});
        m_transport->addAsyncRoute("PUT", "/api/v1/control/targets", [this](const auto &r){return m_controlHttpApi->saveTargets(r);});
        m_transport->addAsyncRoute("GET", "/api/v1/control/target-operations", [this](const auto &r){return m_controlHttpApi->targetOperation(r);});
        m_transport->addAsyncRoute("GET", "/api/v1/control/published-targets", [this](const auto &r){return m_controlHttpApi->published(r);});
        m_transport->addAsyncRoute("GET", "/api/v1/control/commands", [this](const auto &r){return m_controlHttpApi->commands(r);});
        m_transport->addAsyncRoute("POST", "/api/v1/control/scene-step", [this](const auto &r){return m_controlHttpApi->sceneStep(r);});
        m_transport->addAsyncRoute("POST", "/api/v1/control/commands", [this](const auto &r){return m_controlHttpApi->request(r);});
        m_transport->addAsyncRoute("POST", "/api/v1/control/approve", [this](const auto &r){return m_controlHttpApi->approve(r);});
        m_transport->addAsyncRoute("POST", "/api/v1/control/cancel", [this](const auto &r){return m_controlHttpApi->cancel(r);});
        m_transport->addAsyncRoute("GET","/api/v1/control/investigation",[this](const auto&r){return m_controlHttpApi->investigation(r);});
        m_transport->addAsyncRoute("POST","/api/v1/control/release-request",[this](const auto&r){return m_controlHttpApi->releaseRequest(r);});
        m_transport->addAsyncRoute("POST","/api/v1/control/release-approve",[this](const auto&r){return m_controlHttpApi->releaseApprove(r);});
        m_transport->addAsyncRoute("GET","/api/v1/control/release-operation",[this](const auto&r){return m_controlHttpApi->releaseOperation(r);});
        m_health.addCheck("control-tasks",[this]{return HealthCheckResult{m_controlHttpApi->rejectedCount()?QStringLiteral("degraded"):QStringLiteral("ok"),
            QStringLiteral("enabled=%1; protocolEnabled=%2; inFlight=%3; rejected=%4").arg(m_config.controlEnabled).arg(m_config.protocolControlEnabled).arg(m_controlHttpApi->inFlight()).arg(m_controlHttpApi->rejectedCount())};});
        }
        m_engineeringHttpApi = std::make_unique<EngineeringHttpApi>(*m_authentication, policy,
            createMySqlEngineeringBackendFactory(m_config.identity,m_secrets),
            [registrations=m_config.forwardIngress.registrations,enabled=m_config.forwardIngress.enabled](QStringView projectId) {
                QStringList nodes;
                if (enabled) for (const auto &registration:registrations)
                    if (registration.projectIds.contains(projectId.toString())) nodes.append(registration.nodeId);
                nodes.removeDuplicates();nodes.sort();return nodes;
            },m_config.cadConversion.enabled?integration::cad::createOdaDwgConverter({m_config.cadConversion.converterPath,m_config.cadConversion.xvfbRunPath,m_config.cadConversion.bubblewrapPath}):integration::cad::DwgConverter{},
            m_config.pdfImport.enabled?integration::cad::createPdfReader({m_config.pdfImport.pythonEnvironmentPath,m_config.pdfImport.workerPath,m_config.pdfImport.bubblewrapPath}):integration::cad::PdfReader{},m_config.businessPresentation,
            [this]{return m_businessSelectionHttpApi?m_businessSelectionHttpApi->fixedBusiness():m_config.businessPresentation;},runtimeAudit);
        m_transport->addAsyncRoute("POST","/api/v1/engineering/pdf-upload",[this](const auto &r){return m_engineeringHttpApi->uploadPdf(r);});
        m_transport->addAsyncRoute("POST","/api/v1/engineering/cad-convert",[this](const auto &r){return m_engineeringHttpApi->convertCad(r);});
        m_transport->addAsyncRoute("GET","/api/v1/engineering/setup",[this](const auto &r){return m_engineeringHttpApi->setup(r);});
        m_transport->addAsyncRoute("GET","/api/v1/engineering/forward-backup",[this](const auto &r){return m_engineeringHttpApi->forwardBackup(r);});
        m_transport->addAsyncRoute("POST","/api/v1/engineering/forward-backup/preview",[this](const auto &r){return m_engineeringHttpApi->forwardBackupPreview(r);});
        m_transport->addAsyncRoute("POST","/api/v1/engineering/forward-backup/import",[this](const auto &r){return m_engineeringHttpApi->forwardBackupImport(r);});
        m_transport->addAsyncRoute("GET","/api/v1/engineering/published/page",[this](const auto &r){return m_engineeringHttpApi->publishedPage(r);});
        m_transport->addAsyncRoute("POST","/api/v1/engineering/initialize",[this](const auto &r){return m_engineeringHttpApi->initialize(r);});
        m_transport->addAsyncRoute("POST","/api/v1/engineering/setup",[this](const auto &r){return m_engineeringHttpApi->save(r);});
        m_transport->addAsyncRoute("POST","/api/v1/engineering/state-defaults/page",[this](const auto &r){return m_engineeringHttpApi->stateDefaultsPage(r);});
        m_transport->addAsyncRoute("POST","/api/v1/engineering/plan",[this](const auto &r){return m_engineeringHttpApi->plan(r);});
        m_transport->addAsyncRoute("POST","/api/v1/engineering/check-point-file",[this](const auto &r){return m_engineeringHttpApi->checkPointFile(r);});
        m_transport->addAsyncRoute("POST","/api/v1/engineering/generate",[this](const auto &r){return m_engineeringHttpApi->generate(r);});
        m_transport->addAsyncRoute("GET","/api/v1/engineering/operation",[this](const auto &r){return m_engineeringHttpApi->operation(r);});
        m_transport->addAsyncRoute("GET","/api/v1/engineering/staging",[this](const auto &r){return m_engineeringHttpApi->staging(r);});
        m_transport->addAsyncRoute("GET","/api/v1/engineering/staging/owners",[this](const auto &r){return m_engineeringHttpApi->stagingOwners(r);});
        m_transport->addAsyncRoute("POST","/api/v1/engineering/staging/decision",[this](const auto &r){return m_engineeringHttpApi->decideStaging(r);});
        m_transport->addAsyncRoute("POST","/api/v1/engineering/staging/review",[this](const auto &r){return m_engineeringHttpApi->reviewStaging(r);});
        m_transport->addAsyncRoute("POST","/api/v1/engineering/staging/prepare",[this](const auto &r){return m_engineeringHttpApi->prepareStaging(r);});
        m_transport->addAsyncRoute("POST","/api/v1/engineering/staging/commit",[this](const auto &r){return m_engineeringHttpApi->commitStaging(r);});
        m_transport->addAsyncRoute("POST","/api/v1/engineering/staging/verify",[this](const auto &r){return m_engineeringHttpApi->verifyStaging(r);});
        m_transport->addAsyncRoute("GET","/api/v1/engineering/staging/page",[this](const auto &r){return m_engineeringHttpApi->stagingPage(r);});
        m_transport->addAsyncRoute("POST","/api/v1/engineering/staging/start",[this](const auto &r){return m_engineeringHttpApi->startStaging(r);});
        m_transport->addAsyncRoute("POST","/api/v1/engineering/staging/step",[this](const auto &r){return m_engineeringHttpApi->stepStaging(r);});
        m_transport->addAsyncRoute("POST","/api/v1/engineering/staging/cancel",[this](const auto &r){return m_engineeringHttpApi->cancelStaging(r);});
        m_transport->addAsyncRoute("POST","/api/v1/engineering/staging/purge",[this](const auto &r){return m_engineeringHttpApi->purgeStaging(r);});
        m_transport->addAsyncRoute("GET","/api/v1/engineering/inspection",[this](const auto &r){return m_engineeringHttpApi->inspection(r);});
        m_transport->addAsyncRoute("POST","/api/v1/engineering/inspection/start",[this](const auto &r){return m_engineeringHttpApi->startInspection(r);});
        m_transport->addAsyncRoute("POST","/api/v1/engineering/inspection/step",[this](const auto &r){return m_engineeringHttpApi->stepInspection(r);});
        m_transport->addAsyncRoute("POST","/api/v1/engineering/inspection/cancel",[this](const auto &r){return m_engineeringHttpApi->cancelInspection(r);});
        m_transport->addAsyncRoute("GET","/api/v1/engineering/file",[this](const auto &r){return m_engineeringHttpApi->file(r);});
        m_health.addCheck("engineering-tasks",[this]{const auto cache=project::engineeringSetupReadCacheMetrics();return HealthCheckResult{m_engineeringHttpApi->rejectedCount()?QStringLiteral("degraded"):QStringLiteral("ok"),
            QStringLiteral("inFlight=%1; rejected=%2; summaryEntries=%3; summaryChargedBytes=%4; summaryHits=%5; summaryMisses=%6; summaryEvictions=%7")
                .arg(m_engineeringHttpApi->inFlight()).arg(m_engineeringHttpApi->rejectedCount()).arg(cache.entries).arg(cache.chargedBytes).arg(cache.hits).arg(cache.misses).arg(cache.evictions)};});
        m_health.addCheck(QStringLiteral("forward-connection-journal"),[this] {
            if (!m_config.forwardIngress.enabled) return HealthCheckResult{QStringLiteral("ok"),QStringLiteral("Forward入口未启用")};
            if (!m_connectionJournal) return HealthCheckResult{QStringLiteral("degraded"),QStringLiteral("连接日志未运行")};
            const auto stats=m_connectionJournal->stats();
            return HealthCheckResult{stats.healthy()?QStringLiteral("ok"):QStringLiteral("degraded"),stats.description()};
        });
        if (m_businessProfile.fullScada()) {
        m_equipmentScopeHttpApi=std::make_unique<EquipmentScopeHttpApi>(*m_authentication,policy,m_config.identity,m_secrets,m_scopeRuntime,
            [this](const project::PublicationTask &task){return m_forwardIngress&&m_forwardIngress->adoptCommittedSingleNode(task);});
        for(const auto &path:QStringList{"catalog","detail","point-assignments","scope-change-plans","scope-installation","operations"})
            m_transport->addAsyncRoute("GET","/api/v2/equipment/"+path,[this](const auto&r){return m_equipmentScopeHttpApi->handle(r);});
        for(const auto &path:QStringList{"scope-change-plans","scope-change-confirmations","scope-installation"})
            m_transport->addAsyncRoute("POST","/api/v2/equipment/"+path,[this](const auto&r){return m_equipmentScopeHttpApi->handle(r);});
        m_transport->addAsyncRoute("PUT","/api/v2/equipment/point-assignments",[this](const auto&r){return m_equipmentScopeHttpApi->handle(r);});
        m_health.addCheck("equipment-scope",[this]{
            return HealthCheckResult{m_scopeRuntime?QStringLiteral("ok"):QStringLiteral("failed"),QStringLiteral("trusted-scope runtime installed; per-project readiness is reported separately")};
        });
        m_equipmentHttpApi = std::make_unique<EquipmentHttpApi>(*m_authentication, policy,
            createMySqlEquipmentHttpBackendFactory(m_config.identity, m_secrets));
        m_transport->addAsyncRoute(QStringLiteral("GET"), QStringLiteral("/api/v1/equipment/draft"),
            [this](const transport::HttpRequest &request) { return m_equipmentHttpApi->draft(request); });
        m_transport->addAsyncRoute(QStringLiteral("PUT"), QStringLiteral("/api/v1/equipment/draft"),
            [this](const transport::HttpRequest &request) { return m_equipmentHttpApi->saveDraft(request); });
        m_transport->addAsyncRoute(QStringLiteral("GET"), QStringLiteral("/api/v1/equipment/published"),
            [this](const transport::HttpRequest &request) { return m_equipmentHttpApi->published(request); });
        m_transport->addAsyncRoute(QStringLiteral("GET"), QStringLiteral("/api/v1/equipment/operations"),
            [this](const transport::HttpRequest &request) { return m_equipmentHttpApi->operation(request); });
        m_health.addCheck(QStringLiteral("equipment-tasks"), [this] {
            return HealthCheckResult{m_equipmentHttpApi->rejectedCount() ? QStringLiteral("degraded") : QStringLiteral("ok"),
                QStringLiteral("inFlight=%1; rejected=%2").arg(m_equipmentHttpApi->inFlight()).arg(m_equipmentHttpApi->rejectedCount())};
        });
        m_alarmHttpApi = std::make_unique<AlarmHttpApi>(*m_authentication, policy,
            createMySqlAlarmHttpBackendFactory(m_config.identity, m_secrets),
            [this](alarm::AlarmRule rule, alarm::AlarmAcknowledgement ack, quint64 expected, std::function<bool()> authorize) {
                using Result = persistence::DbResult<alarm::AlarmRuntimeRecord>;
                if (!m_alarmPipeline) return QtFuture::makeReadyValueFuture(Result::failure({
                    persistence::DbErrorCode::Unavailable, QStringLiteral("告警工作线程未运行"), QStringLiteral("ALARM_PIPELINE_UNAVAILABLE"), true}));
                if(rule.calculation&&m_calculatedAlarms)return m_calculatedAlarms->acknowledge(std::move(rule),std::move(ack),expected,std::move(authorize));
                return m_alarmPipeline->acknowledge(std::move(rule), std::move(ack), expected, std::move(authorize));
            }, [this](const alarm::AlarmRule &rule) {
                if(rule.calculation)return m_calculatedAlarms&&m_calculatedAlarms->current(rule);
                if(m_forwardIngress){const auto route=m_forwardIngress->partitionedPointRoute(rule.nodeId,rule.projectId);
                    if(route){if(!*route||(*route)->revisionId()!=rule.configRevision)return false;
                        const auto read=(*route)->read({rule.pointId},1);
                        if(!read||read->points.size()!=1||!read->points[0].value
                            ||read->points[0].view.availability()!=realtime::PartitionAvailability::Current
                            ||read->points[0].value->bindingId!=rule.bindingId||read->points[0].value->channelId!=rule.channelId)return false;}}
                return m_alarmPipeline&&m_alarmPipeline->current(rule);
            },
            [this](const alarm::AlarmRule &rule) { return m_forwardIngress ? m_forwardIngress->nodeConnection(rule.nodeId) : ForwardNodeConnectionObservation{}; },
            [this](const alarm::AlarmRule &rule) { return m_alarmPipeline ? m_alarmPipeline->inhibitionStatus(rule) : alarm::AlarmInhibitionStatus::Unknown; },
            [this](const alarm::AlarmRule &rule) { return m_forwardIngress ? m_forwardIngress->channelState(rule.nodeId,rule.projectId,rule.configRevision,rule.channelId) : ForwardChannelStateMonitor::unknown(); });
        m_transport->addAsyncRoute(QStringLiteral("GET"), QStringLiteral("/api/v1/alarms/draft"),
            [this](const transport::HttpRequest &request) { return m_alarmHttpApi->draft(request); });
        m_transport->addAsyncRoute(QStringLiteral("PUT"), QStringLiteral("/api/v1/alarms/draft"),
            [this](const transport::HttpRequest &request) { return m_alarmHttpApi->saveDraft(request); });
        m_transport->addAsyncRoute(QStringLiteral("POST"), QStringLiteral("/api/v2/alarms/shelve"),
            [this](const transport::HttpRequest &request) { return m_alarmHttpApi->maintenance(request); });
        m_transport->addAsyncRoute(QStringLiteral("POST"), QStringLiteral("/api/v1/alarms/shelve"),
            [this](const transport::HttpRequest &request) { return m_alarmHttpApi->shelve(request); });
        m_transport->addAsyncRoute(QStringLiteral("GET"), QStringLiteral("/api/v1/alarms/states"),
            [this](const transport::HttpRequest &request) { return m_alarmHttpApi->states(request); });
        m_transport->addAsyncRoute(QStringLiteral("GET"), QStringLiteral("/api/v1/alarms/events"),
            [this](const transport::HttpRequest &request) { return m_alarmHttpApi->events(request); });
        m_transport->addAsyncRoute(QStringLiteral("GET"), QStringLiteral("/api/v2/alarms/history-export"),
            [this](const transport::HttpRequest &request) { return m_alarmHttpApi->historySnapshotExport(request); });
        m_transport->addAsyncRoute(QStringLiteral("GET"), QStringLiteral("/api/v1/alarms/history-export"),
            [this](const transport::HttpRequest &request) { return m_alarmHttpApi->historyExport(request); });
        m_transport->addAsyncRoute(QStringLiteral("GET"), QStringLiteral("/api/v1/alarms/history"),
            [this](const transport::HttpRequest &request) { return m_alarmHttpApi->history(request); });
        m_transport->addAsyncRoute(QStringLiteral("GET"), QStringLiteral("/api/v1/alarms/recovery"),
            [this](const transport::HttpRequest &request) { return m_alarmHttpApi->recovery(request); });
        m_transport->addAsyncRoute(QStringLiteral("GET"), QStringLiteral("/api/v1/alarms/anchors"),
            [this](const transport::HttpRequest &request) { return m_alarmHttpApi->anchors(request); });
        m_transport->addAsyncRoute(QStringLiteral("GET"), QStringLiteral("/api/v1/alarms/anchor-replay"),
            [this](const transport::HttpRequest &request) { return m_alarmHttpApi->anchorReplay(request); });
        m_transport->addAsyncRoute(QStringLiteral("GET"), QStringLiteral("/api/v2/alarms/anchor-replay"),
            [this](const transport::HttpRequest &request) { return m_alarmHttpApi->checkpointReplay(request); });
        m_health.addCheck(QStringLiteral("alarm-anchor-ingress"),[this] {
            if (!m_forwardIngress) return HealthCheckResult{QStringLiteral("ok"),QStringLiteral("Forward 入口未启用")};
            return HealthCheckResult{m_forwardIngress->rejectedAlarmAnchors() || m_forwardIngress->failedAlarmAnchors()
                ? QStringLiteral("degraded") : QStringLiteral("ok"),
                QStringLiteral("pending=%1; rejected=%2; failed=%3").arg(m_forwardIngress->pendingAlarmAnchors())
                    .arg(m_forwardIngress->rejectedAlarmAnchors()).arg(m_forwardIngress->failedAlarmAnchors())};
        });
        m_transport->addAsyncRoute(QStringLiteral("POST"), QStringLiteral("/api/v1/alarms/ack"),
            [this](const transport::HttpRequest &request) { return m_alarmHttpApi->acknowledge(request); });
        m_health.addCheck(QStringLiteral("alarm-pipeline"), [this] {
            return HealthCheckResult{m_alarmPipeline && m_alarmPipeline->failureCount() == 0
                && m_alarmPipeline->rejectedCount() == 0 ? QStringLiteral("ok") : QStringLiteral("degraded"),
                m_alarmPipeline ? QStringLiteral("pending=%1; committed=%2; failures=%3; rejected=%4")
                    .arg(m_alarmPipeline->pendingJobs()).arg(m_alarmPipeline->committedCount())
                    .arg(m_alarmPipeline->failureCount()).arg(m_alarmPipeline->rejectedCount())
                    : QStringLiteral("告警处理未运行")};
        });
        m_health.addCheck(QStringLiteral("alarm-event-recovery"), [this] {
            if (!m_alarmEventRecovery)
                return HealthCheckResult{QStringLiteral("failed"), QStringLiteral("告警隔离重建未启动")};
            return HealthCheckResult{m_alarmEventRecovery->healthy() ? QStringLiteral("ok") : QStringLiteral("degraded"),
                QStringLiteral("processedEvents=%1; recordedEvidence=%2; failureCount=%3")
                    .arg(m_alarmEventRecovery->processedEvents())
                    .arg(m_alarmEventRecovery->recordedSamples())
                    .arg(m_alarmEventRecovery->failureCount())};
        });
        m_transport->addAsyncRoute(QStringLiteral("GET"), QStringLiteral("/api/v1/screens/draft"),
            [this](const transport::HttpRequest &request) { return m_screenHttpApi->draft(request); });
        m_transport->addAsyncRoute(QStringLiteral("PUT"), QStringLiteral("/api/v1/screens/draft"),
            [this](const transport::HttpRequest &request) { return m_screenHttpApi->saveDraft(request); });
        for(const auto &method:{QStringLiteral("GET"),QStringLiteral("POST")})
            m_transport->addAsyncRoute(method,QStringLiteral("/api/v1/screens/batch"),[this](const transport::HttpRequest &request){return m_screenHttpApi->batch(request);});
        m_transport->addAsyncRoute(QStringLiteral("GET"), QStringLiteral("/api/v1/screens/published"),
            [this](const transport::HttpRequest &request) { return m_screenHttpApi->published(request); });
        m_transport->addAsyncRoute(QStringLiteral("GET"), QStringLiteral("/api/v1/screens/points"),
            [this](const transport::HttpRequest &request) { return m_screenHttpApi->pointOptions(request); });
        for (const auto &method : {QStringLiteral("GET"), QStringLiteral("PUT")})
            m_transport->addAsyncRoute(method, QStringLiteral("/api/v1/history/selection"),
                [this](const transport::HttpRequest &request) { return m_screenHttpApi->historySelection(request); });
        m_health.addCheck(QStringLiteral("screen-tasks"), [this] {
            return HealthCheckResult{m_screenHttpApi->rejectedCount() ? QStringLiteral("degraded") : QStringLiteral("ok"),
                QStringLiteral("inFlight=%1; rejected=%2").arg(m_screenHttpApi->inFlight()).arg(m_screenHttpApi->rejectedCount())};
        });
        }
        if(m_publicationBatches){
            m_publicationBatchHttpApi=std::make_unique<PublicationBatchHttpApi>(*m_publicationBatches,*m_authentication,policy);
            m_transport->addAsyncRoute("GET","/api/v1/publication-batches/sources",[this](const auto &r){return m_publicationBatchHttpApi->sources(r);});
            m_transport->addAsyncRoute("POST","/api/v1/publication-batches",[this](const auto &r){return m_publicationBatchHttpApi->create(r);});
            m_transport->addAsyncRoute("GET","/api/v1/publication-batches",[this](const auto &r){return m_publicationBatchHttpApi->find(r);});
            m_transport->addAsyncRoute("GET","/api/v1/publication-batches/operations",[this](const auto &r){return m_publicationBatchHttpApi->operation(r);});
            m_transport->addAsyncRoute("POST","/api/v1/publication-batches/dispatch",[this](const auto &r){return m_publicationBatchHttpApi->dispatch(r);});
            m_transport->addAsyncRoute("POST","/api/v1/publication-batches/reconcile",[this](const auto &r){return m_publicationBatchHttpApi->reconcile(r);});
            m_transport->addAsyncRoute("POST","/api/v1/publication-batches/retry-known-old",[this](const auto &r){return m_publicationBatchHttpApi->retryKnownOld(r);});
        }
        m_projectHttpApi = std::make_unique<ProjectHttpApi>(
            *m_authentication, std::move(policy),
            m_publicationPreparation.get(),
            [this](project::PublicationTask task, QString rawSessionToken) {
                if (!m_publicationDispatch)
                    return QtFuture::makeReadyValueFuture(
                        PublicationDispatchStartResult::Unavailable);
                return m_publicationDispatch->start(
                    std::move(task), std::move(rawSessionToken));
            }, m_draftArtifacts.get(),
            [this](project::PublicationTask task, QString rawSessionToken) {
                if (!m_publicationDispatch)
                    return QtFuture::makeReadyValueFuture(PublicationDispatchStartResult::Unavailable);
                return m_publicationDispatch->reconcile(std::move(task), std::move(rawSessionToken));
            }, [this](QString projectId, QString nodeId) {
                if (!m_publicationDispatch) return QtFuture::makeReadyValueFuture(false);
                return m_publicationDispatch->nodeOnline(std::move(projectId), std::move(nodeId));
            });
        m_historyQueryHttpApi = std::make_unique<HistoryQueryHttpApi>(
            *m_authentication,
            [settings = m_config.identity, secrets = m_secrets](
                const HistoryQuery &query)
                -> persistence::DbResult<QVector<history::HistorySample>> {
                using Result = persistence::DbResult<QVector<history::HistorySample>>;
                auto repository = connectHistoryRepository(settings, secrets);
                if (!repository) return Result::failure(repository.error());
                return repository.value()->query(query.projectId, query.pointId,
                    query.from, query.through, query.limit, query.after);
            });
        if (m_businessProfile.fullScada()) {
        m_reportHttpApi = std::make_unique<ReportHttpApi>(*m_authentication, AuthenticationHttpPolicy{allowedOrigins}, m_config.identity, m_secrets);
        for(const auto &path:{"/api/v1/reports","/api/v1/reports/task","/api/v1/reports/catalog","/api/v1/reports/catalog/projects","/api/v1/reports/rows","/api/v1/reports/download","/api/v1/reports/print"})
            m_transport->addAsyncRoute("GET",QString::fromLatin1(path),[this](const auto &request){return m_reportHttpApi->handle(request);});
        m_transport->addAsyncRoute("POST","/api/v1/reports",[this](const auto &request){return m_reportHttpApi->handle(request);});
        }
        m_historyQueryHttpApi->setEventReader(createMySqlEventHistoryReader(m_config.identity, m_secrets));
        m_historyQueryHttpApi->setSnapshotReaders(
            createMySqlHistorySnapshotReader(m_config.identity, m_secrets),
            createMySqlEventHistorySnapshotReader(m_config.identity, m_secrets));
        m_historyQueryHttpApi->setExportAuditor(createMySqlHistoryExportAuditor(m_config.identity, m_secrets));
        m_historyQueryHttpApi->setRetentionBackend(createMySqlHistoryRetentionBackend(m_config.identity, m_secrets), allowedOrigins);
        m_historyQueryHttpApi->setRetentionTaskBackend(createMySqlHistoryRetentionTaskBackend(m_config.identity,m_secrets));
        m_transport->addAsyncRoute("GET","/api/v1/history/retention/tasks",[this](const auto &request){return m_historyQueryHttpApi->retentionTasks(request);});
        m_transport->addAsyncRoute("POST","/api/v1/history/retention/tasks",[this](const auto &request){return m_historyQueryHttpApi->retentionTasks(request);});
        m_transport->addAsyncRoute("GET", "/api/v1/history/retention",
            [this](const auto &request) { return m_historyQueryHttpApi->retention(request); });
        m_transport->addAsyncRoute("POST", "/api/v1/history/retention",
            [this](const auto &request) { return m_historyQueryHttpApi->retention(request); });
        m_transport->addAsyncRoute("GET", "/api/v1/history/points-export",
            [this](const auto &request) { return m_historyQueryHttpApi->exportPoints(request); });
        m_transport->addAsyncRoute("GET", "/api/v1/history/events-export",
            [this](const auto &request) { return m_historyQueryHttpApi->exportEvents(request); });
        m_transport->addAsyncRoute("GET", "/api/v1/history/aggregate",
            [this](const auto &request) { return m_historyQueryHttpApi->aggregate(request); });
        m_transport->addAsyncRoute(QStringLiteral("GET"), QStringLiteral("/api/v1/history/events"),
            [this](const transport::HttpRequest &request) {
                return m_historyQueryHttpApi->queryEvents(request);
            });
        m_health.addCheck(QStringLiteral("event-history-recovery"), [this] {
            if (!m_eventHistoryRecovery)
                return HealthCheckResult{QStringLiteral("failed"), QStringLiteral("事件历史恢复未启动")};
            return HealthCheckResult{m_eventHistoryRecovery->healthy() ? QStringLiteral("ok") : QStringLiteral("degraded"),
                QStringLiteral("processedEvents=%1; recordedSamples=%2; failureCount=%3")
                    .arg(m_eventHistoryRecovery->processedEvents())
                    .arg(m_eventHistoryRecovery->recordedSamples())
                    .arg(m_eventHistoryRecovery->failureCount())};
        });
        m_health.addCheck(QStringLiteral("history-queries"), [this] {
            if (!m_historyQueryHttpApi)
                return HealthCheckResult{QStringLiteral("failed"),
                    QStringLiteral("历史查询入口未装配")};
            return HealthCheckResult{
                m_historyQueryHttpApi->rejectedCount() > 0
                    ? QStringLiteral("degraded") : QStringLiteral("ok"),
                QStringLiteral("inFlight=%1; rejected=%2")
                    .arg(m_historyQueryHttpApi->inFlight())
                    .arg(m_historyQueryHttpApi->rejectedCount())};
        });
        m_transport->addAsyncRoute(QStringLiteral("GET"), kHistoryPointPath,
            [this](const transport::HttpRequest &request) {
                return m_historyQueryHttpApi->query(request);
            });
        m_transport->addAsyncRoute(QStringLiteral("GET"), kHistoryTrendsPath,
            [this](const transport::HttpRequest &request) {
                return m_historyQueryHttpApi->trends(request);
            });
        {
            m_realtimePointSetHttpApi = std::make_unique<RealtimePointSetHttpApi>(
                *m_authentication, [this](QStringView nodeId, QStringView projectId) {
                    return m_forwardIngress ? m_forwardIngress->displayPointView(nodeId, projectId)
                        : realtime::PointPartitionView{};
                });
            m_realtimePointSetHttpApi->setPartitionedReader([this](QStringView node, QStringView project) {
                return m_forwardIngress ? m_forwardIngress->partitionedPointRoute(node, project)
                    : std::optional<std::shared_ptr<realtime::PartitionedPointStore>>{};
            });
        if (m_businessProfile.fullScada()) {
            m_screenWebSocketApi=std::make_unique<ScreenWebSocketApi>(*m_screenHttpApi,*m_realtimePointSetHttpApi,allowedOrigins);
            m_transport->addWebSocketRoute(QStringLiteral("/api/v1/screens/subscribe"),
                [this](const transport::HttpRequest &r){return m_screenWebSocketApi->canAccept(r);},
                [this](const transport::HttpRequest &r,transport::IWebSocketPeer *p){m_screenWebSocketApi->accept(r,p);});
        }
            m_transport->addAsyncRoute(QStringLiteral("GET"), QStringLiteral("/api/v1/realtime/points/summary"),
                [this](const transport::HttpRequest &request) { return m_realtimePointSetHttpApi->summarize(request); });
            m_realtimePointSetWebSocketApi = std::make_unique<RealtimePointSetWebSocketApi>(
                *m_realtimePointSetHttpApi, m_forwardIngress.get(), allowedOrigins);
            m_transport->addAsyncRoute(QStringLiteral("GET"), QStringLiteral("/api/v1/realtime/points/set"),
                [this](const transport::HttpRequest &request) { return m_realtimePointSetHttpApi->latestPoints(request); });
            m_transport->addWebSocketRoute(QStringLiteral("/api/v1/realtime/points/set/subscribe"),
                [this](const transport::HttpRequest &request) { return m_realtimePointSetWebSocketApi->canAccept(request); },
                [this](const transport::HttpRequest &request, transport::IWebSocketPeer *peer) {
                    m_realtimePointSetWebSocketApi->accept(request, peer);
                });
            m_health.addCheck(QStringLiteral("realtime-point-sets"), [this] {
                return HealthCheckResult{QStringLiteral("ok"),
                    QStringLiteral("active=%1; resyncRequired=%2")
                        .arg(m_realtimePointSetWebSocketApi->activeSubscriptions())
                        .arg(m_realtimePointSetWebSocketApi->resyncCount())};
            });
        }
        if (m_forwardIngress) {
            m_realtimePointHttpApi = std::make_unique<RealtimePointHttpApi>(
                *m_authentication,
                [this](QStringView nodeId, QStringView projectId) {
                    return m_forwardIngress->displayPointView(nodeId, projectId);
                });
            m_realtimePointHttpApi->setPartitionedReader([this](QStringView node, QStringView project) {
                return m_forwardIngress->partitionedPointRoute(node, project);
            });
            m_transport->addAsyncRoute(
                QStringLiteral("GET"), kRealtimePointPath,
                [this](const transport::HttpRequest &request) {
                    return m_realtimePointHttpApi->latestPoint(request);
                });
            m_realtimePointWebSocketApi =
                std::make_unique<RealtimePointWebSocketApi>(
                    *m_realtimePointHttpApi, *m_forwardIngress);
            m_health.addCheck(QStringLiteral("realtime-subscriptions"), [this] {
                return HealthCheckResult{QStringLiteral("ok"),
                    QStringLiteral("active=%1; resyncRequired=%2")
                        .arg(m_realtimePointWebSocketApi->activeSubscriptions())
                        .arg(m_realtimePointWebSocketApi->resyncCount())};
            });
            m_transport->addWebSocketRoute(
                kRealtimeSubscribePath,
                [allowedOrigins](const transport::HttpRequest &request) {
                    const QString origin = request.headers.value(
                        QStringLiteral("origin")).trimmed();
                    return request.method == QStringLiteral("GET")
                        && !origin.isEmpty() && !origin.contains(u',')
                        && request.query.size() <= 240
                        && request.headers.value(QStringLiteral("cookie")).size()
                               <= 8192
                        && allowedOrigins.contains(origin);
                },
                [this](const transport::HttpRequest &request,
                       transport::IWebSocketPeer *peer) {
                    m_realtimePointWebSocketApi->accept(request, peer);
                });
        }
        m_transport->addAsyncRoute(
            QStringLiteral("GET"), kProjectDirectoryPath,
            [this](const transport::HttpRequest &request) {
                return m_projectHttpApi->listProjects(request);
            });
        m_transport->addAsyncRoute(
            QStringLiteral("GET"), kPublicationTaskPath,
            [this](const transport::HttpRequest &request) {
                return m_projectHttpApi->publicationTask(request);
            });
        m_transport->addAsyncRoute(
            QStringLiteral("GET"), kPublicationSourcePath,
            [this](const transport::HttpRequest &request) {
                return m_projectHttpApi->publicationSource(request);
            });
        m_transport->addAsyncRoute(
            QStringLiteral("GET"), kDraftArtifactPath,
            [this](const transport::HttpRequest &request) {
                return m_projectHttpApi->draftArtifactVersions(request);
            });
        m_transport->addAsyncRoute(
            QStringLiteral("POST"), kDraftArtifactPath,
            [this](const transport::HttpRequest &request) {
                return m_projectHttpApi->saveDraftArtifact(request);
            });
        m_transport->addAsyncRoute(
            QStringLiteral("POST"), kDraftRevisionPath,
            [this](const transport::HttpRequest &request) {
                return m_projectHttpApi->createDraftRevision(request);
            });
        m_transport->addAsyncRoute(
            QStringLiteral("GET"), kDraftRevisionPath,
            [this](const transport::HttpRequest &request) {
                return m_projectHttpApi->draftRevision(request);
            });
        m_transport->addAsyncRoute(
            QStringLiteral("GET"), QStringLiteral("/api/v1/draft-revisions/list"),
            [this](const transport::HttpRequest &request) {
                return m_projectHttpApi->draftRevisionList(request);
            });
        m_transport->addAsyncRoute(
            QStringLiteral("POST"), kDraftChannelPath,
            [this](const transport::HttpRequest &request) {
                return m_projectHttpApi->createDraftChannel(request);
            });
        m_transport->addAsyncRoute(
            QStringLiteral("PUT"), kDraftChannelPath,
            [this](const transport::HttpRequest &request) {
                return m_projectHttpApi->updateDraftChannel(request);
            });
        m_transport->addAsyncRoute(
            QStringLiteral("DELETE"), kDraftChannelPath,
            [this](const transport::HttpRequest &request) {
                return m_projectHttpApi->deleteDraftChannel(request);
            });
        m_transport->addAsyncRoute(
            QStringLiteral("GET"), QStringLiteral("/api/v1/draft-channels/list"),
            [this](const transport::HttpRequest &request) {
                return m_projectHttpApi->draftChannelList(request);
            });
        m_transport->addAsyncRoute(
            QStringLiteral("GET"), kDraftChannelPath,
            [this](const transport::HttpRequest &request) {
                return m_projectHttpApi->draftChannel(request);
            });
        m_transport->addAsyncRoute(
            QStringLiteral("GET"), kDraftChannelRevisionPath,
            [this](const transport::HttpRequest &request) {
                return m_projectHttpApi->draftChannelRevision(request);
            });
        m_transport->addAsyncRoute(
            QStringLiteral("POST"), kDraftPointPath,
            [this](const transport::HttpRequest &request) {
                return m_projectHttpApi->createDraftPoint(request);
            });
        m_transport->addAsyncRoute(
            QStringLiteral("PUT"), kDraftPointPath,
            [this](const transport::HttpRequest &request) {
                return m_projectHttpApi->updateDraftPoint(request);
            });
        m_transport->addAsyncRoute(
            QStringLiteral("DELETE"), kDraftPointPath,
            [this](const transport::HttpRequest &request) {
                return m_projectHttpApi->deleteDraftPoint(request);
            });
        m_transport->addAsyncRoute(
            QStringLiteral("GET"), kDraftPointListPath,
            [this](const transport::HttpRequest &request) {
                return m_projectHttpApi->draftPointList(request);
            });
        m_transport->addAsyncRoute(
            QStringLiteral("GET"), kDraftPointPath,
            [this](const transport::HttpRequest &request) {
                return m_projectHttpApi->draftPoint(request);
            });
        m_transport->addAsyncRoute(
            QStringLiteral("GET"), kDraftPointRevisionPath,
            [this](const transport::HttpRequest &request) {
                return m_projectHttpApi->draftPointRevision(request);
            });
        m_transport->addAsyncRoute(
            QStringLiteral("POST"), kPublicationTaskPath,
            [this](const transport::HttpRequest &request) {
                return m_projectHttpApi->createPublicationTask(request);
            });
        m_transport->addAsyncRoute(
            QStringLiteral("POST"), kActivationTaskPath,
            [this](const transport::HttpRequest &request) {
                return m_projectHttpApi->createActivationTask(request);
            });
        m_transport->addAsyncRoute(QStringLiteral("POST"), QStringLiteral("/api/v1/publication-tasks/cancel"),
            [this](const transport::HttpRequest &request){return m_projectHttpApi->cancelPublicationTask(request);});
        m_transport->addAsyncRoute(
            QStringLiteral("POST"), kPublicationDispatchPath,
            [this](const transport::HttpRequest &request) {
                return m_projectHttpApi->dispatchPublicationTask(request);
            });
        m_transport->addAsyncRoute(
            QStringLiteral("POST"), QStringLiteral("/api/v1/publication-tasks/reconcile"),
            [this](const transport::HttpRequest &request) {
                return m_projectHttpApi->reconcilePublicationTask(request);
            });
    }
}

}  // namespace powercommscada::app
