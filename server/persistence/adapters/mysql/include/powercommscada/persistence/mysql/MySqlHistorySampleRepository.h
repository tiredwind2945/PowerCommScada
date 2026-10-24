#pragma once

#include "powercommscada/history/IHistorySampleRepository.h"
#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"

#include <memory>

namespace powercommscada::persistence::mysql {

class MySqlHistorySampleRepository final : public history::IHistorySampleRepository
{
public:
    ~MySqlHistorySampleRepository() override;
    MySqlHistorySampleRepository(const MySqlHistorySampleRepository &) = delete;
    MySqlHistorySampleRepository &operator=(const MySqlHistorySampleRepository &) = delete;
    static DbResult<std::unique_ptr<MySqlHistorySampleRepository>> connect(
        const MySqlProbeConfig &config, QStringView password);
    // Owner-thread read-only RR transaction; rolled back when this repository is destroyed.
    DbResult<void> beginReadSnapshot();
    DbResult<void> appendBatch(const QVector<history::HistorySample> &samples) override;
    DbResult<QVector<history::HistorySample>> query(
        QStringView projectId, QStringView pointId,
        realtime::UtcInstant from, realtime::UtcInstant through,
        qsizetype limit,
        std::optional<history::HistorySampleCursor> after = std::nullopt) override;

private:
    class Impl;
    explicit MySqlHistorySampleRepository(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> m_impl;
};

}  // namespace powercommscada::persistence::mysql
