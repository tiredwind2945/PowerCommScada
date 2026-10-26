#pragma once
#include "powercommscada/app/AppConfig.h"
#include "powercommscada/app/SecretProvider.h"
#include "powercommscada/realtime/PointPartitionStore.h"
#include "powercommscada/rules/Calculation.h"
#include "powercommscada/persistence/DbContracts.h"
#include <QObject>
#include <QElapsedTimer>
#include <QQueue>
#include <QSet>
#include <QThreadPool>
#include <QTimer>
#include <atomic>

namespace powercommscada::app {
struct CalculatedPointView {
    QString projectId, revisionId;
    rules::CalculationResult result;
    QString executionId;
    quint64 sequence = 0;
    bool boundary = false;
};
QJsonObject calculatedPointJson(const CalculatedPointView &);
class CalculationRuntime final : public QObject {
    Q_OBJECT
public:
    using Reader = std::function<realtime::PointPartitionView(QStringView,QStringView)>;
    using Admission = std::function<bool(QStringView,QStringView)>;
    using Loader = std::function<persistence::DbResult<QVector<rules::CalculationConfiguration>>() >;
    CalculationRuntime(AppConfig::IdentitySettings,std::shared_ptr<const ISecretProvider>,Reader,Admission,Loader = {},QObject *parent=nullptr);
    ~CalculationRuntime() override;
    void start();
    void stop();
    void invalidate(QStringView projectId = {});
    std::function<bool()> executionGuard(QStringView projectId,QStringView revisionId,QStringView executionId) const;
    void observe(const realtime::PointPartitionBatch &);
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
    AppConfig::IdentitySettings m_settings;
    std::shared_ptr<const ISecretProvider> m_secrets;
    Reader m_reader;
    Admission m_admit;
    Loader m_loader;
    QThreadPool m_pool;
    QTimer m_reloadTimer,m_expiryTimer;
    QElapsedTimer m_clock;
    QHash<QString,rules::CalculationConfiguration> m_configs;
    // Physical leaves from every definition, including definitions referenced
    // by other calculations. Retired together with the loaded configuration.
    QHash<QString,QHash<QString,QSet<QString>>> m_dependencies;
    QHash<QString,QHash<QString,rules::CalculationObservation>> m_inputs;
    QHash<QString,QHash<QString,rules::CalculationResult>> m_results;
    QHash<QString,QString> m_baselines;
    QHash<QString,quint64> m_baselineNext;
    QSet<QString> m_baselineProjects;
    QHash<QString,QHash<QString,bool>> m_resultBoundaries;
    QHash<QString,quint64> m_sequences;
    QString m_executionId;
    QHash<QString,QString> m_projectExecutions;
    QHash<QString,std::shared_ptr<std::atomic_bool>> m_executionFences;
    struct PendingBatch { realtime::PointPartitionBatch batch; qint64 acceptedAt=0; qsizetype bytes=0; };
    QQueue<PendingBatch> m_pending;
    qsizetype m_pendingUpdates=0,m_pendingBytes=0;
    quint64 m_generation=0,m_rejected=0;
    bool m_running=false,m_loading=false,m_loaded=false,m_draining=false,m_overflow=false;
};
}
