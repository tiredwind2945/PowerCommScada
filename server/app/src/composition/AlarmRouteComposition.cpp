#include "powercommscada/app/Application.h"
#include "powercommscada/app/AlarmHttpApi.h"
#include "powercommscada/app/AlarmPipeline.h"
#include "powercommscada/app/CalculatedAlarmPipeline.h"
#include "powercommscada/app/ForwardIngress.h"
#include "powercommscada/app/HistoryEventComposition.h"
#include "powercommscada/app/ObservationRecoveryHttpApi.h"
#include "powercommscada/transport/IHttpTransport.h"

namespace powercommscada::app {

void Application::registerAlarmObservationRecoveryRoutes(const AuthenticationHttpPolicy &policy)
{
    m_observationRecoveryHttpApi = std::make_unique<ObservationRecoveryHttpApi>(
        *m_authentication, policy, m_config.identity, m_secrets,
        [this](QString project, QString node, QString revision, QString operation, QString installation,
               std::function<bool()> authorized, QString actor, identity::audit::AuditContext audit) {
            using Result = persistence::DbResult<AlarmObservationInstallResult>;
            if (!m_alarmPipeline)
                return QtFuture::makeReadyValueFuture(Result::failure({
                    persistence::DbErrorCode::Unavailable, {}, "RECOVERY_PIPELINE_UNAVAILABLE", false}));
            return m_alarmPipeline->installObservationRecovery(
                std::move(project), std::move(node), std::move(revision), std::move(operation),
                std::move(installation), std::move(authorized), std::move(actor), std::move(audit));
        });
    m_transport->addAsyncRoute("GET", "/api/v1/alarms/observation-recovery/boundaries",
        [this](const auto &request) { return m_observationRecoveryHttpApi->boundaries(request); });
    m_transport->addAsyncRoute("POST", "/api/v1/alarms/observation-recovery/prepare",
        [this](const auto &request) { return m_observationRecoveryHttpApi->prepare(request); });
    m_transport->addAsyncRoute("POST", "/api/v1/alarms/observation-recovery/install",
        [this](const auto &request) { return m_observationRecoveryHttpApi->install(request); });
    m_transport->addAsyncRoute("GET", "/api/v1/alarms/observation-recovery/operation",
        [this](const auto &request) { return m_observationRecoveryHttpApi->operation(request); });
    m_transport->addAsyncRoute("GET", "/api/v1/alarms/observation-recovery/installation",
        [this](const auto &request) { return m_observationRecoveryHttpApi->installation(request); });
}

void Application::registerCalculatedAlarmHealthCheck()
{
    m_health.addCheck(QStringLiteral("calculated-alarms"), [this] {
        const auto *alarms = m_calculatedAlarms.get();
        return HealthCheckResult{
            alarms && !alarms->failureCount() && !alarms->rejectedCount()
                ? QStringLiteral("ok") : QStringLiteral("degraded"),
            QStringLiteral("rejected=%1; failed=%2")
                .arg(alarms ? alarms->rejectedCount() : 0)
                .arg(alarms ? alarms->failureCount() : 0)};
    });
}

void Application::registerAlarmRoutes(const AuthenticationHttpPolicy &policy)
{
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
    m_transport->addAsyncRoute(QStringLiteral("GET"), QStringLiteral("/api/v1/alarms/published"),
        [this](const transport::HttpRequest &request) { return m_alarmHttpApi->published(request); });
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
}

}  // namespace powercommscada::app
