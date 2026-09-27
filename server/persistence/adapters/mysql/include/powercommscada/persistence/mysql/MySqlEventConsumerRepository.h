#pragma once
#include "powercommscada/event/IEventConsumerRepository.h"
#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"
#include <memory>
namespace powercommscada::persistence::mysql {
class MySqlEventConsumerRepository final : public event::IEventConsumerRepository {
public:
    ~MySqlEventConsumerRepository() override;
    static DbResult<std::unique_ptr<MySqlEventConsumerRepository>> connect(const MySqlProbeConfig &, QStringView password);
    DbResult<QVector<event::EventStreamId>> pendingStreams(QStringView consumerId, std::optional<event::EventStreamId> after, int limit) override;
    DbResult<event::EventConsumerPage> loadPage(QStringView consumerId, const event::EventStreamId &, int limit) override;
    DbResult<event::EventConsumerCheckpoint> commit(const event::EventConsumerCheckpoint &, quint64 nextSequence, const QByteArray &stateBytes) override;
private:
    class Impl;
    explicit MySqlEventConsumerRepository(std::unique_ptr<Impl>);
    std::unique_ptr<Impl> m_impl;
};
}
