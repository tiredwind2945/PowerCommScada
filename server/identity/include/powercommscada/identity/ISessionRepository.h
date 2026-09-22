#pragma once

#include "powercommscada/identity/Session.h"
#include "powercommscada/persistence/DbContracts.h"

#include <optional>

namespace powercommscada::identity {

class ISessionRepository
{
public:
    virtual ~ISessionRepository() = default;
    virtual persistence::DbResult<SessionRecord> create(const SessionRecord &session) = 0;
    virtual persistence::DbResult<std::optional<SessionRecord>> findByTokenHash(
        QByteArrayView tokenHash) = 0;
    virtual persistence::DbResult<SessionRecord> recordActivity(
        QStringView sessionId, quint64 expectedRowVersion,
        const QDateTime &activityUtc, const QDateTime &idleExpiresAtUtc) = 0;
    virtual persistence::DbResult<SessionRecord> revokeByTokenHash(
        QByteArrayView tokenHash, const QDateTime &revokedAtUtc,
        QStringView reason) = 0;
    virtual persistence::DbResult<quint64> revokeAllForUser(
        QStringView userId, const QDateTime &revokedAtUtc,
        QStringView reason) = 0;
};

}  // namespace powercommscada::identity
