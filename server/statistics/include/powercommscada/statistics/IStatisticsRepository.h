#pragma once
#include "StatisticsConsumer.h"
#include "powercommscada/persistence/DbContracts.h"
#include <optional>

namespace powercommscada::statistics {
struct PublishedPlan {
    Plan plan;
    qint64 enabledFromNanos = 0;
};
struct RunRecord {
    QString projectId, revisionId, runId;
    QByteArray planSha256;
    qint64 enabledFromNanos = 0;
    quint64 rowVersion = 0;
    QJsonObject frozenPlan, checkpoint;
};
struct CommitReceipt {
    QString runId, nodeId, streamId;
    quint64 fromSequence = 0, nextSequence = 1, rowVersion = 0;
    QByteArray inputSha256;
    bool replayed = false;
};
struct PumpDay {
    Totals running;
    qint64 fromNanos=0, throughNanos=0;
    std::optional<qint64> evidenceThroughNanos;
    quint64 resultVersion=0;
};
/// Every implementation owns its connection on its worker thread. A commit
/// atomically stores raw input receipt, intervals, totals and consumer position.
/// CommitResultUnknown is resolved using the original run/stream/fromSequence.
class IStatisticsRepository {
public:
    virtual ~IStatisticsRepository() = default;
    virtual persistence::DbResult<std::optional<PublishedPlan>> publishedPumpPlan(
        QStringView projectId, QStringView revisionId, QStringView nodeId = {}) = 0;
    virtual persistence::DbResult<RunRecord> begin(const Plan &, QString runId, qint64 enabledFromNanos) = 0;
    virtual persistence::DbResult<std::optional<RunRecord>> find(QStringView projectId, QStringView runId) = 0;
    virtual persistence::DbResult<CommitReceipt> commit(const Plan &, QString runId, const EvidenceBatch &, quint64 expectedRowVersion) = 0;
    virtual persistence::DbResult<std::optional<CommitReceipt>> receipt(QStringView projectId, QStringView runId,
        QStringView nodeId, QStringView streamId, quint64 fromSequence) = 0;
    virtual persistence::DbResult<QJsonArray> totals(QStringView projectId, const QStringList &equipmentIds,
        std::optional<QDate> fromDate, std::optional<QDate> throughDate) = 0;
    virtual persistence::DbResult<PumpDay> pumpDay(const Plan &,QStringView runId,QStringView equipmentId,
        qint64 enabledFromNanos,QDate date,qint64 asOfNanos) {
        return persistence::DbResult<PumpDay>::failure({persistence::DbErrorCode::Unavailable,
            QStringLiteral("水泵日统计读取不可用"),QStringLiteral("PUMP_DAY_UNAVAILABLE")});
    }
};
} // namespace powercommscada::statistics
