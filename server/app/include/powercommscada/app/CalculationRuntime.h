#pragma once
#include "powercommscada/realtime/PointPartitionStore.h"
#include "powercommscada/rules/Calculation.h"
#include "powercommscada/persistence/DbContracts.h"
#include "WorkerPollLoader.h"
#include <QObject>
#include <QElapsedTimer>
#include <QQueue>
#include <QSet>
#include <QThreadPool>
#include <QTimer>
#include <atomic>
#include <functional>
#include <memory>

namespace powercommscada::app {
struct CalculatedPointView {
    QString projectId, revisionId;
    rules::CalculationResult result;
    QString executionId;
    quint64 sequence = 0;
    bool boundary = false;
};
QJsonObject calculatedPointJson(const CalculatedPointView &);
QJsonObject calculatedPointSummaryJson(const CalculatedPointView &);
class CalculationRuntime final : public QObject {
    Q_OBJECT
public:
    using Reader = std::function<realtime::PointPartitionView(QStringView,QStringView)>;
    using Admission = std::function<bool(QStringView,QStringView)>;
    using Loader = WorkerPollLoader<persistence::DbResult<QVector<rules::CalculationConfiguration>>>;
    CalculationRuntime(Reader,Admission,Loader,QObject *parent=nullptr);
    ~CalculationRuntime() override;
    void start();
    void stop();
    void invalidate(QStringView projectId = {});
    std::function<bool()> executionGuard(QStringView projectId,QStringView revisionId,QStringView executionId,QStringView pointId = {}) const;
    void observe(const realtime::PointPartitionBatch &);
    // Called on the owner thread with the trusted view immediately preceding
    // this batch. False requires the ingress to close the relevant stream.
    bool evidence(const realtime::PointEvidenceBatch &, const realtime::PointPartitionView &before,std::shared_ptr<realtime::EvidenceCommit> commit = {});
    std::optional<CalculatedPointView> point(QStringView projectId,QStringView pointId) const;
    QVector<CalculatedPointView> preview(const rules::CalculationConfiguration &) const;
    bool healthy() const { return m_loaded && !m_overflow; }
    quint64 rejectedCount() const { return m_rejected; }
signals:
    void changed(const QString &projectId,const QString &pointId);
private:
    void reload();
    void refreshBaselines();
    void drain();
    void calculate(QStringView projectId);
    void calculate(QStringView projectId, const QSet<realtime::PointDependencySource> &changed);
    void resetOutputs(const QString &projectId, const QSet<QString> &outputs);
    bool refreshInput(const rules::CalculationConfiguration &, const QString &node,
        const QString &point, const realtime::PointPartitionView &, qint64 acceptedAt);
    void loseQueue();
    void drainEvidence();
    Reader m_reader;
    Admission m_admit;
    Loader m_loader;
    QThreadPool m_pool;
    QTimer m_reloadTimer,m_expiryTimer;
    QElapsedTimer m_clock;
    QHash<QString,rules::CalculationConfiguration> m_configs;
    QHash<QString,rules::CalculationPlan> m_plans;
    QHash<QString,QByteArray> m_configDigests;
    // Physical leaves from every definition, including definitions referenced
    // by other calculations. Retired together with the loaded configuration.
    QHash<QString,QHash<QString,QSet<QString>>> m_dependencies;
    QHash<QString,QHash<QString,rules::CalculationObservation>> m_inputs;
    QHash<QString,QHash<QString,rules::CalculationResult>> m_results;
    QHash<QString,QString> m_baselines;
    QHash<QString,quint64> m_baselineNext;
    QHash<QString,QSet<QString>> m_baselineOutputs;
    QHash<QString,QHash<QString,bool>> m_resultBoundaries;
    QHash<QString,quint64> m_sequences;
    QString m_executionId;
    struct OutputExecution { QString id; std::shared_ptr<std::atomic_bool> fence; };
    QHash<QString,QHash<QString,OutputExecution>> m_outputExecutions;
    QHash<QString,std::shared_ptr<std::atomic_bool>> m_executionFences;
    struct PendingBatch {
        realtime::PointPartitionBatch batch;
        qint64 acceptedAt=0;
        qsizetype bytes=0;
        std::optional<realtime::PointEvidenceBatch> evidence;
        std::shared_ptr<realtime::EvidenceCommit> commit;
        qsizetype remaining() const { return evidence ? evidence->changes.size() : batch.updates.size(); }
    };
    struct CoverageCursor {
        std::shared_ptr<realtime::PointPartitionStore> admitted, consumed;
    };
    QHash<QString,QHash<QString,CoverageCursor>> m_coverage;
    QHash<QString,QHash<QString,qsizetype>> m_pendingBoundaries;
    QQueue<PendingBatch> m_pending;
    qsizetype m_pendingUpdates=0,m_pendingBytes=0;
    quint64 m_generation=0,m_rejected=0;
    bool m_running=false,m_loading=false,m_loaded=false,m_draining=false,m_overflow=false;
    bool m_workerStateUsed=false;
};
}
