#pragma once
#include "powercommscada/statistics/IStatisticsRepository.h"
#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"
namespace powercommscada::persistence::mysql {
class MySqlStatisticsRepository final : public statistics::IStatisticsRepository {
public:
    static DbResult<std::unique_ptr<MySqlStatisticsRepository>> connect(const MySqlProbeConfig &, QStringView password);
    ~MySqlStatisticsRepository();
    DbResult<std::optional<statistics::PublishedPlan>> publishedPumpPlan(
        QStringView projectId, QStringView revisionId, QStringView nodeId = {}) override;
    DbResult<statistics::RunRecord> begin(const statistics::Plan &, QString runId, qint64 enabledFromNanos) override;
    DbResult<std::optional<statistics::RunRecord>> find(QStringView projectId, QStringView runId) override;
    DbResult<statistics::CommitReceipt> commit(const statistics::Plan &, QString runId,
        const statistics::EvidenceBatch &, quint64 expectedRowVersion) override;
    DbResult<std::optional<statistics::CommitReceipt>> receipt(QStringView projectId, QStringView runId,
        QStringView nodeId, QStringView streamId, quint64 fromSequence) override;
    DbResult<bool> hasInputStream(QStringView projectId, QStringView runId, QStringView nodeId, QStringView streamId);
    DbResult<QJsonArray> totals(QStringView projectId, const QStringList &equipmentIds,
        std::optional<QDate> fromDate, std::optional<QDate> throughDate) override;
    DbResult<statistics::PumpDay> pumpDay(const statistics::Plan &,QStringView runId,QStringView equipmentId,
        qint64 enabledFromNanos,QDate date,qint64 asOfNanos) override;
private:
    class Impl;
    explicit MySqlStatisticsRepository(std::unique_ptr<Impl>);
    std::unique_ptr<Impl> m;
};
}
