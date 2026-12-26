#pragma once
#include "powercommscada/identity/audit/AuditEvent.h"
#include <QElapsedTimer>
#include <QMutex>
#include <array>
#include <memory>
#include <functional>
#include <QJsonObject>
namespace powercommscada::transport {class IHttpTransport;}
namespace powercommscada::app {
class HttpPerformanceMonitor final {
public:
    static constexpr quint64 MaximumSamples=1000000;
    static constexpr qsizetype MaximumSlowRecords=20;
    static constexpr quint64 MaximumDurationMs=86400000;
    using NetworkSampler = std::function<QJsonObject()>;
    explicit HttpPerformanceMonitor(NetworkSampler network = {});
    void networkStarted();
    void observe(QString method,QString registeredRoute,QString requestId,int status,quint64 elapsedMs);
    QVector<identity::audit::AuditEvent> take(bool rotateWindow);
private:
    mutable QMutex m_mutex;
    QString m_generation;
    NetworkSampler m_network;
    QString m_listenerGeneration;
    QJsonObject m_lastNetwork;
    QDateTime m_startedAt;
    QElapsedTimer m_elapsed;
    quint64 m_count=0,m_total=0,m_maximum=0,m_errors=0,m_denied=0,m_slow=0,m_suppressed=0,m_capped=0,m_excluded=0;
    qsizetype m_retainedSlow=0;
    std::array<quint64,14> m_histogram{};
    QVector<identity::audit::AuditEvent> m_pending;
};
std::unique_ptr<transport::IHttpTransport> observeHttpPerformance(
    std::unique_ptr<transport::IHttpTransport> transport,std::shared_ptr<HttpPerformanceMonitor> monitor);
}
