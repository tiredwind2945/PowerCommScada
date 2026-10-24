#pragma once
#include "powercommscada/history/EventHistorySample.h"
#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"
#include <memory>
namespace powercommscada::persistence::mysql {
class MySqlEventHistorySampleRepository final : public history::IEventHistorySampleRepository {
public:
    ~MySqlEventHistorySampleRepository() override;
    static DbResult<std::unique_ptr<MySqlEventHistorySampleRepository>> connect(const MySqlProbeConfig &, QStringView password);
    // Owner-thread read-only RR transaction; rolled back when this repository is destroyed.
    DbResult<void> beginReadSnapshot();
    DbResult<void> appendBatch(const QVector<history::EventHistorySample> &) override;
    DbResult<QVector<history::EventHistorySample>> query(QStringView projectId, QStringView pointId,
        realtime::UtcInstant from, realtime::UtcInstant through, int limit,
        std::optional<history::EventHistoryCursor> after = std::nullopt) override;
private:
    class Impl;
    explicit MySqlEventHistorySampleRepository(std::unique_ptr<Impl>);
    std::unique_ptr<Impl> m_impl;
};
}
