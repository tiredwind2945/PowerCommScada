#include "powercommscada/app/Application.h"
#include "powercommscada/app/CalculationHistoryWriter.h"
#include "powercommscada/app/HistoryEventComposition.h"
#include "powercommscada/app/HistoryReadComposition.h"
#include "powercommscada/app/ReportHttpApi.h"
#include "powercommscada/app/ScreenHttpApi.h"
#include "powercommscada/history/HistoryBatchQueue.h"
#include "powercommscada/transport/IHttpTransport.h"

#include <QDir>
#include <QJsonDocument>

namespace powercommscada::app {

void Application::registerHistoryBatchHealthCheck()
{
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
}

void Application::registerCalculationHistoryHealthCheck()
{
    m_health.addCheck(QStringLiteral("calculation-history"), [this] {
        const auto *writer = m_calculationHistoryWriter.get();
        return HealthCheckResult{
            writer && writer->healthy() ? QStringLiteral("ok") : QStringLiteral("degraded"),
            QStringLiteral("rejected=%1; last=%2; stats=%3")
                .arg(writer ? writer->rejectedCount() : 0)
                .arg(writer ? writer->lastFailureCode() : QString{})
                .arg(QString::fromUtf8(QJsonDocument(writer ? writer->statistics() : QJsonObject{})
                    .toJson(QJsonDocument::Compact)))};
    });
}

void Application::registerHistorySelectionRoutes()
{
    for (const auto &method : {QStringLiteral("GET"), QStringLiteral("PUT")})
        m_transport->addAsyncRoute(method, QStringLiteral("/api/v1/history/selection"),
            [this](const transport::HttpRequest &request) { return m_screenHttpApi->historySelection(request); });
}

void Application::registerHistoryRoutes(const QSet<QString> &allowedOrigins)
{
    m_historyQueryHttpApi = std::make_unique<HistoryQueryHttpApi>(
        *m_authentication, createMySqlHistoryReader(m_config.identity, m_secrets));
    if (m_businessProfile.fullScada()) {
        m_reportHttpApi = std::make_unique<ReportHttpApi>(
            *m_authentication, AuthenticationHttpPolicy{allowedOrigins}, m_config.identity, m_secrets);
        for (const auto *path : {"/api/v1/reports", "/api/v1/reports/task",
                                 "/api/v1/reports/catalog", "/api/v1/reports/catalog/projects",
                                 "/api/v1/reports/rows", "/api/v1/reports/download", "/api/v1/reports/print"}) {
            m_transport->addAsyncRoute("GET", QString::fromLatin1(path),
                [this](const auto &request) { return m_reportHttpApi->handle(request); });
        }
        m_transport->addAsyncRoute("POST", "/api/v1/reports",
            [this](const auto &request) { return m_reportHttpApi->handle(request); });
    }
    m_historyQueryHttpApi->setEventReader(createMySqlEventHistoryReader(m_config.identity, m_secrets));
    m_historyQueryHttpApi->setSnapshotReaders(
        createMySqlHistorySnapshotReader(m_config.identity, m_secrets),
        createMySqlEventHistorySnapshotReader(m_config.identity, m_secrets));
    m_historyQueryHttpApi->setExportAuditor(createMySqlHistoryExportAuditor(m_config.identity, m_secrets));
    m_historyQueryHttpApi->setRetentionBackend(createMySqlHistoryRetentionBackend(m_config.identity, m_secrets), allowedOrigins);
    const auto managedDirectory = m_config.instanceControl.directory.isEmpty()
        ? QString{} : QDir(m_config.instanceControl.directory).filePath(QStringLiteral("mysql"));
    m_automaticHistoryCleanup = std::make_unique<AutomaticHistoryCleanup>(
        createMySqlAutomaticHistoryCleanup(m_config.identity,m_secrets,managedDirectory));
    m_health.addCheck(QStringLiteral("history-automatic-cleanup"),[this] {
        const auto status = m_automaticHistoryCleanup->status();
        const auto state = status.value("state").toString();
        const auto disk = status.value("mysqlDisk").toObject().value("state").toString();
        const bool degraded = state==u"blocked" || state==u"reconciling" || disk==u"warning" || disk==u"critical";
        return HealthCheckResult{degraded ? QStringLiteral("degraded") : QStringLiteral("ok"),
            QStringLiteral("state=%1; lastSuccess=%2; overdueSeconds=%3; reason=%4; mysqlDisk=%5")
                .arg(state,status.value("lastSuccessAt").toString(),status.value("overdueSeconds").toString(),
                     status.value("reason").toString(),disk)};
    });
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
    m_transport->addAsyncRoute(QStringLiteral("GET"), QStringLiteral("/api/v1/history/points"),
        [this](const transport::HttpRequest &request) {
            return m_historyQueryHttpApi->query(request);
        });
    m_transport->addAsyncRoute(QStringLiteral("GET"), QStringLiteral("/api/v1/history/trends"),
        [this](const transport::HttpRequest &request) {
            return m_historyQueryHttpApi->trends(request);
        });
}

}  // namespace powercommscada::app
