#pragma once

#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"
#include "powercommscada/project/IChannelRepository.h"

#include <memory>

namespace powercommscada::persistence::mysql {

class MySqlChannelRepository final : public project::IChannelRepository
{
public:
    ~MySqlChannelRepository() override;
    MySqlChannelRepository(const MySqlChannelRepository &) = delete;
    MySqlChannelRepository &operator=(const MySqlChannelRepository &) = delete;

    static DbResult<std::unique_ptr<MySqlChannelRepository>> connect(
        const MySqlProbeConfig &config, QStringView password);

    DbResult<project::Channel> createInDraft(
        const project::Channel &candidate,
        quint64 expectedRevisionRowVersion) override;
    DbResult<std::optional<project::Channel>> find(
        QStringView revisionId, QStringView channelId) override;
    DbResult<QList<project::Channel>> list(
        QStringView revisionId, QStringView afterChannelId, int limit) override;
    DbResult<project::Channel> updateInDraft(
        const project::Channel &candidate,
        quint64 expectedRevisionRowVersion,
        quint64 expectedChannelRowVersion) override;
    DbResult<quint64> deleteInDraft(
        QStringView projectId, QStringView revisionId, QStringView channelId,
        quint64 expectedRevisionRowVersion, quint64 expectedChannelRowVersion) override;

private:
    class Impl;
    explicit MySqlChannelRepository(std::unique_ptr<Impl> impl);
    DbResult<void> lockDraft(const project::Channel &channel,
                             quint64 expectedRevisionRowVersion);
    DbResult<void> bumpRevision(QStringView revisionId,
                                quint64 expectedRevisionRowVersion);
    DbResult<project::Channel> finishWrite(QStringView revisionId,
                                            QStringView channelId);
    std::unique_ptr<Impl> m_impl;
};

}  // namespace powercommscada::persistence::mysql
