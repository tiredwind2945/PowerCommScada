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
    /// Internal authorization lookup by stable session UUID; never returns a token.
    virtual persistence::DbResult<std::optional<SessionRecord>> findById(QStringView)
    {
        return persistence::DbResult<std::optional<SessionRecord>>::failure({
            persistence::DbErrorCode::Unavailable, QStringLiteral("会话 ID 查证不可用"),
            QStringLiteral("SESSION_ID_LOOKUP_UNAVAILABLE"), false});
    }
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
