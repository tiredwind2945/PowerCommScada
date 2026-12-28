#pragma once
#include "AppConfig.h"
#include "SecretProvider.h"
#include "powercommscada/history/HistorySample.h"
#include "powercommscada/persistence/DbContracts.h"
#include "powercommscada/history/HistoryRecordSelector.h"
#include <QObject>
#include <functional>
#include <QMutex>
#include <QQueue>
#include <QThreadPool>
#include <QTimer>
#include <limits>
#include <memory>
#include <optional>
namespace powercommscada::persistence::mysql {
class MySqlHistorySampleRepository;
class MySqlLogicalPointRepository;
class MySqlRetentionTaskRepository;
}
namespace powercommscada::app {
class CalculationHistoryWriter final : public QObject {
    Q_OBJECT
public:
    static constexpr qsizetype MaximumRecords=256,MaximumBytes=16*1024*1024,MaximumBatch=32;
    using Writer=std::function<persistence::DbResult<void>(const QJsonObject &)>;
    CalculationHistoryWriter(AppConfig::IdentitySettings,std::shared_ptr<const ISecretProvider>,QObject *parent=nullptr,Writer = {});
    ~CalculationHistoryWriter() override;
    bool submit(QJsonObject);
    void resume();void stop();
    bool pointAckPressure(bool held) const;
    bool healthy() const;
    quint64 rejectedCount() const;
    QString lastFailureCode() const;
    QJsonObject statistics() const;
signals:
    void sampleRejected(const QString &projectId,const QString &pointId,const QString &code);
private:
    void dispatch();
    void scheduleDispatch();
    void setAdmissionFloorLocked();
    struct Rejection {QJsonObject sample;QString code;};
    struct DurableCycle {
        persistence::DbResult<void> result;
        qsizetype accepted=0,removed=0,released=0,retired=0,committed=0,filtered=0;
        QVector<Rejection> rejected;
        bool more=false,statusKnown=false;
        quint64 pending=0,pendingBytes=0;
        std::optional<realtime::UtcInstant> oldestDurableAt;
    };
    DurableCycle durableCycle(const QVector<QJsonObject> &,bool seal=false);
    void finishCycle(const DurableCycle &);
    AppConfig::IdentitySettings m_settings;std::shared_ptr<const ISecretProvider> m_secrets;
    struct QueuedSample {QJsonObject value;qsizetype bytes;};
    mutable QMutex m_mutex;QQueue<QueuedSample> m_queue;qsizetype m_bytes=0;bool m_stopping=false,m_busy=false,m_failed=false,m_dispatchScheduled=false;
    Writer m_writer;QString m_lastFailureCode;
    QString m_runId,m_localLossCode;bool m_clockRegressed=false;realtime::UtcInstant m_minimumAcceptedAt{std::numeric_limits<qint64>::min(),0};
    quint64 m_rejected=0,m_accepted=0,m_durablyAccepted=0,m_retired=0,m_committed=0,m_filtered=0,m_failedCycles=0;
    quint64 m_durablePending=0,m_durableBytes=0;bool m_durableStatusKnown=false;
    std::optional<realtime::UtcInstant> m_oldestDurableAt;
    QThreadPool m_pool;QTimer m_retry;
    // One non-sliding window on an otherwise empty writer. No second queue.
    QTimer m_collect;
    // Created, used and released on the single non-expiring worker.
    std::unique_ptr<persistence::mysql::MySqlRetentionTaskRepository> m_producer;
    std::unique_ptr<persistence::mysql::MySqlLogicalPointRepository> m_points;
    std::unique_ptr<persistence::mysql::MySqlHistorySampleRepository> m_history;
    void resetRepositories();
    struct Previous {history::HistorySample sample;history::HistoryRecordPolicy policy;};
    QHash<QString,Previous> m_previous; // Accessed only by the one serial writer.
    struct Retirement { QString inputId,disposition,errorCode; };
    struct WritePlan {
        QVector<QJsonObject> records;
        QVector<history::HistorySample> samples;
        QVector<Retirement> retirements;
        QVector<Rejection> rejected;
        QHash<QString,Previous> previous;
        bool appended=false;
    };
    std::optional<WritePlan> m_writePlan; // Exact retry evidence; worker only.
    persistence::DbResult<WritePlan> prepareWrite(const QVector<QJsonObject> &,QJsonObject *timing);
};
}
