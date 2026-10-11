#pragma once

#include "../runtime/forwardruntimehost.h"
#include "../infrastructure/durableeventqueue.h"
#include "../integration/scada/soeeventcollector.h"
#include "runtimemetrics.h"
#include <QJsonObject>
#include <QObject>
#include <QTimer>
#include <QSet>
#include <QElapsedTimer>
#include <memory>

namespace PowerCommForwarder {

class LocalConfigurationRepository;
class PointImportJobs;
class StorageAutoMaintenance;

struct ManagementReply {
    int status = 200;
    QJsonObject body;
};

// Lives on one application thread: SQLite and runtime ownership never cross threads.
class ManagementService final : public QObject {
    Q_OBJECT
public:
    explicit ManagementService(QString dataDirectory, QObject *parent = nullptr);
    ~ManagementService() override;
    bool initialize(QString *error);
    ManagementReply request(const QString &method, const QString &path,
                            const QJsonObject &body, int offset, int limit,
                            const QString &traceId, const QJsonObject &query = {});
    void shutdown();
    DurableEventQueue *eventQueue() const { return m_eventQueue.get(); }
signals:
    void event(const QJsonObject &event);
    void stopped();
private:
    enum class Phase { Idle, StoppingOld, StartingNew, StoppingNew, RestoringOld, Error };
    ManagementReply failure(int status, const QString &code, const QString &message,
                            const QString &resource, const QString &traceId) const;
    ManagementReply success(const QJsonObject &data, int status = 200) const;
    QString meta(const QString &key) const;
    QJsonObject configuration(bool includeProject = true) const;
    QJsonObject system() const;
    QJsonObject metrics() const;
    QStringList storageQueueFiles() const;
    bool storageProtectedRevisions(QStringList *ids, QString *error) const;
    ManagementReply storageStatus(const QString &trace);
    ManagementReply updateStoragePolicy(const QJsonObject &body, const QString &trace);
    ManagementReply maintainStorage(const QJsonObject &body, const QString &trace);
    void sampleMetrics();
    void checkStorageHealth();
    QByteArray projectBytes(const QString &revision) const;
    void audit(const QString &action, const QString &resource,
               const QString &result, const QString &traceId);
    void runtimeLog(const QString &level, const QString &resource, const QString &message);
    qint64 m_logWindow = -1;
    int m_logsInWindow = 0;
    quint64 m_suppressedLogs = 0;
    void publish(const QString &type, const QString &resource = {});
    void watchRuntime(ForwardRuntimeHost *host);
    void runtimeChanged(ForwardRuntimeHost *host, PowerComm::App::ProjectRuntimeState state);
    ManagementReply apply(const QString &revision, const QString &expectedActive,
                          const QString &traceId, bool rollback = false);
    void startCandidate();
    void commitCandidate();
    void recover(const QString &message);
    void restoreOld();
    void finish(bool succeeded, const QString &message = {});
    QString m_directory;
    QString m_storageEventFile;
    std::unique_ptr<LocalConfigurationRepository> m_repository;
    std::unique_ptr<ForwardRuntimeHost> m_current;
    QSet<quint64> m_readRequests;
    std::unique_ptr<ForwardRuntimeHost> m_candidate;
    std::unique_ptr<DurableEventQueue> m_eventQueue;
    std::shared_ptr<DurableForwardQueue> m_forwardQueue;
    std::unique_ptr<PointImportJobs> m_pointImports;
    std::unique_ptr<StorageAutoMaintenance> m_autoMaintenance;
    Scada::SoeEventCollector m_collector;
    QTimer m_deadline;
    QElapsedTimer m_uptime;
    QTimer m_metricsTimer;
    QTimer m_storageHealthTimer;
    int m_diskWarning = -1;
    RuntimeMetrics m_metrics;
    const QString m_serviceInstanceId;
    Phase m_phase = Phase::Idle;
    QString m_operation;
    QString m_target;
    QString m_trace;
    QString m_error;
    bool m_restoringStartup = false;
    bool m_shuttingDown = false;
    quint64 m_eventSequence = 0;
};

} // namespace PowerCommForwarder
