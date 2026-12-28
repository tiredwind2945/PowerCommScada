#pragma once
#include "powercommscada/history/RetentionTask.h"
#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"
#include <memory>
#include <optional>
namespace powercommscada::persistence::mysql {
class MySqlRetentionTaskRepository final:public history::IRetentionTaskRepository {
public:
    ~MySqlRetentionTaskRepository() override;
    static DbResult<std::unique_ptr<MySqlRetentionTaskRepository>> connect(const MySqlProbeConfig &,QStringView password);
    DbResult<QJsonObject> inspect(const history::RetentionTarget &) override;
    DbResult<QJsonObject> configure(const history::RetentionTarget &,quint64,bool,quint32,quint32,const history::HistoryRetentionAuthorizer &,QString operationId={}) override;
    DbResult<QJsonObject> create(QString,const history::RetentionTarget &,quint64,const history::HistoryRetentionAuthorizer &) override;
    DbResult<QJsonObject> task(QStringView,QStringView) override;
    DbResult<QJsonObject> prepareChunk(QStringView,QStringView,quint64,const history::HistoryRetentionAuthorizer &) override;
    DbResult<QJsonObject> commitChunk(QStringView,QStringView,QStringView,const history::HistoryRetentionAuthorizer &) override;
    DbResult<QJsonObject> transition(QStringView,QStringView,QStringView,quint64,const history::HistoryRetentionAuthorizer &,QString operationId={}) override;
    DbResult<history::RetentionCommandResult> transitionCommand(QStringView,QStringView,QStringView,quint64,const history::HistoryRetentionAuthorizer &,QString operationId={}) override;
    DbResult<QJsonObject> command(QStringView,QStringView) override;
    // Background project policy. A reconciliation call only reads the original batch.
    DbResult<QJsonObject> automaticCleanup(QStringView batchId, bool reconcile = false);
    DbResult<QString> automaticCleanupDataDirectory();
    DbResult<QJsonObject> producerBegin(QString runId);
    // One admission may span several statements under a single producer
    // lock and COMMIT. SQL pages and FIFO retirements retain their old limit.
    static constexpr qsizetype MaximumProducerAdmission = 128;
    static constexpr qsizetype MaximumProducerBatch = 32;
    struct ProducerRetirement { QString inputId, disposition, errorCode; };
    // Taken under the same producer lock as enqueue. Only a confirmed
    // transaction may hand its ordered pending records to the writer.
    struct ProducerAdmission {
        quint64 pendingCount=0,pendingBytes=0;
        bool entirePendingBatch=false;
    };
    DbResult<QJsonObject> producerEnqueue(QStringView runId,const QJsonObject &sample);
    DbResult<QVector<QJsonObject>> producerEnqueueBatch(QStringView runId,const QVector<QJsonObject> &samples,
        ProducerAdmission *admission=nullptr);
    // The ordered admission floor, receipt expiry, and this bounded input
    // batch commit together. This never advances protectedFrom.
    DbResult<QVector<QJsonObject>> producerBarrierAndEnqueueBatch(QStringView runId,
        realtime::UtcInstant minimumAcceptedAt,const QVector<QJsonObject> &samples,ProducerAdmission *admission=nullptr);
    DbResult<QVector<QJsonObject>> producerPending(int limit=256);
    DbResult<void> producerRetire(QStringView runId,QStringView inputId,QStringView disposition,QString errorCode={});
    DbResult<void> producerRetireBatch(QStringView runId,const QVector<ProducerRetirement> &inputs);
    // Retire normally. Return true only when the last input was retired and
    // protectedFrom advanced to the already installed owner admission floor.
    DbResult<bool> producerRetireAndAdvanceIfDrained(QStringView runId,
        const QVector<ProducerRetirement> &inputs,realtime::UtcInstant minimumAcceptedAt);
    DbResult<QJsonObject> producerState(QStringView runId);
    // Admission barrier comes from the ordered QObject thread, never a worker wall clock.
    DbResult<void> producerBarrier(QStringView runId,realtime::UtcInstant minimumAcceptedAt);
    // False means another input or state change requires the ordinary drain
    // path. No barrier or receipt deletion was committed in that case.
    DbResult<bool> producerAdvanceIfIdle(QStringView runId,realtime::UtcInstant minimumAcceptedAt);
    DbResult<void> producerAdvance(QStringView runId,realtime::UtcInstant minimumAcceptedAt,bool seal=false);
    DbResult<void> producerFault(QStringView runId,QString code);
    DbResult<void> pin(QString pinId,const history::RetentionTarget &,QString ownerKind,QString ownerId,QJsonValue from,QJsonValue through);
    DbResult<void> releasePin(QStringView pinId,QStringView ownerId);
private:
    enum class Advance { Normal, Seal, IdleBarrier };
    DbResult<bool> producerAdvanceImpl(QStringView,realtime::UtcInstant,Advance);
    DbResult<QVector<QJsonObject>> producerEnqueueBatchImpl(QStringView,const QVector<QJsonObject> &,
        std::optional<realtime::UtcInstant> minimumAcceptedAt,ProducerAdmission *);
    DbResult<bool> producerRetireBatchImpl(QStringView,const QVector<ProducerRetirement> &,
        std::optional<realtime::UtcInstant> minimumAcceptedAt);
    DbResult<QJsonObject> transitionImpl(QStringView,QStringView,QStringView,quint64,const history::HistoryRetentionAuthorizer &,QString,bool *replayed);
    class Impl;
    explicit MySqlRetentionTaskRepository(std::unique_ptr<Impl>);
    std::unique_ptr<Impl> m_impl;
};
}
