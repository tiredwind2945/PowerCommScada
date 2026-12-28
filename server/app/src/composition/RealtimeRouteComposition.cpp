#include "powercommscada/app/Application.h"
#include "powercommscada/app/ForwardIngress.h"
#include "powercommscada/app/PointCheckpointService.h"
#include "powercommscada/app/RealtimePointHttpApi.h"
#include "powercommscada/app/RealtimePointSetHttpApi.h"
#include "powercommscada/app/RealtimePointSetWebSocketApi.h"
#include "powercommscada/app/RealtimePointWebSocketApi.h"
#include "powercommscada/app/ScreenHttpApi.h"
#include "powercommscada/app/ScreenWebSocketApi.h"
#include "powercommscada/app/SessionHttpSecurity.h"
#include "powercommscada/transport/IHttpTransport.h"
#include <QPointer>

namespace powercommscada::app {

void Application::registerRealtimeHealthChecks()
{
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
}

void Application::registerRealtimeRoutes(const QSet<QString> &allowedOrigins)
{
    // Recheck only the current immutable root at enqueue. A newly installed
    // partitioned route (including its tombstone) supersedes the legacy view.
    const auto outboundView = [ingress = QPointer<ForwardIngress>(m_forwardIngress.get())](
            QStringView node, QStringView project) -> realtime::PointPartitionView {
        if (!ingress || ingress->partitionedPointRoute(node, project)) return {};
        return ingress->displayPointView(node, project);
    };
    m_realtimePointSetHttpApi = std::make_unique<RealtimePointSetHttpApi>(
        *m_authentication, [this](QStringView nodeId, QStringView projectId) {
            return m_forwardIngress ? m_forwardIngress->displayPointView(nodeId, projectId)
                : realtime::PointPartitionView{};
        });
    m_realtimePointSetHttpApi->setOutboundViewReader(outboundView);
    m_realtimePointSetHttpApi->setPartitionedReader([this](QStringView node, QStringView project) {
        return m_forwardIngress ? m_forwardIngress->partitionedPointRoute(node, project)
            : std::optional<std::shared_ptr<realtime::PartitionedPointStore>>{};
    });
    if (m_businessProfile.graphicalScreens()) {
        m_screenWebSocketApi = std::make_unique<ScreenWebSocketApi>(
            *m_screenHttpApi, *m_realtimePointSetHttpApi, allowedOrigins);
        m_transport->addWebSocketRoute(QStringLiteral("/api/v1/screens/subscribe"),
            [this](const transport::HttpRequest &request) { return m_screenWebSocketApi->canAccept(request); },
            [this](const transport::HttpRequest &request, transport::IWebSocketPeer *peer) {
                m_screenWebSocketApi->accept(request, peer);
            });
    }
    m_transport->addAsyncRoute(QStringLiteral("GET"), QStringLiteral("/api/v1/realtime/points/summary"),
        [this](const transport::HttpRequest &request) { return m_realtimePointSetHttpApi->summarize(request); });
    m_transport->addAsyncRoute(QStringLiteral("POST"), QStringLiteral("/api/v1/realtime/points/summary"),
        [this, policy = AuthenticationHttpPolicy{allowedOrigins}](const transport::HttpRequest &request) {
            return m_realtimePointSetHttpApi->summarizeHome(request, policy);
        });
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

    if (m_forwardIngress) {
        m_realtimePointHttpApi = std::make_unique<RealtimePointHttpApi>(
            *m_authentication,
            [this](QStringView nodeId, QStringView projectId) {
                return m_forwardIngress->displayPointView(nodeId, projectId);
            });
        m_realtimePointHttpApi->setOutboundViewReader(outboundView);
        m_realtimePointHttpApi->setPartitionedReader([this](QStringView node, QStringView project) {
            return m_forwardIngress->partitionedPointRoute(node, project);
        });
        m_transport->addAsyncRoute(
            QStringLiteral("GET"), QStringLiteral("/api/v1/realtime/points/latest"),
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
            QStringLiteral("/api/v1/realtime/points/subscribe"),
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
}

}  // namespace powercommscada::app
