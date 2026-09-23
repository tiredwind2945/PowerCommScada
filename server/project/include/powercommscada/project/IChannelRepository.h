#pragma once

#include "powercommscada/persistence/DbContracts.h"
#include "powercommscada/project/Channel.h"

#include <optional>

namespace powercommscada::project {

class IChannelRepository
{
public:
    virtual ~IChannelRepository() = default;
    virtual persistence::DbResult<Channel> createInDraft(
        const Channel &candidate, quint64 expectedRevisionRowVersion) = 0;
    virtual persistence::DbResult<std::optional<Channel>> find(
        QStringView revisionId, QStringView channelId) = 0;
    virtual persistence::DbResult<Channel> updateInDraft(
        const Channel &candidate, quint64 expectedRevisionRowVersion,
        quint64 expectedChannelRowVersion) = 0;
};

}  // namespace powercommscada::project
