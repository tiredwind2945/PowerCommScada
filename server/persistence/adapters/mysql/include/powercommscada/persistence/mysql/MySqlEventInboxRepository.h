#pragma once
#include "powercommscada/event/IEventInboxRepository.h"
#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"
#include <memory>
namespace powercommscada::persistence::mysql {
class MySqlEventInboxRepository final : public event::IEventInboxRepository {
public:
    ~MySqlEventInboxRepository() override;
    static DbResult<std::unique_ptr<MySqlEventInboxRepository>> connect(const MySqlProbeConfig &, QStringView password);
    DbResult<event::EventReceipt> persist(const event::EventInputBatch &) override;
    DbResult<QJsonArray> read(QStringView project, QStringView node, QStringView stream, quint64 after, int limit) override;
private:
    class Impl;
    explicit MySqlEventInboxRepository(std::unique_ptr<Impl>);
    std::unique_ptr<Impl> m_impl;
};
}
