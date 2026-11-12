#pragma once

#include "powercommscada/identity/IdentityAccount.h"

#include <QByteArray>
#include <QDateTime>
#include <QString>
#include <QStringView>

#include <optional>

namespace powercommscada::identity {

struct SessionPolicy
{
    qint64 idleTimeoutSeconds = 30 * 60;
    qint64 absoluteTimeoutSeconds = 8 * 60 * 60;
    qsizetype tokenBytes = 32;
};

struct SessionRecord
{
    static constexpr bool RestorableFromPackage = false;

    QString sessionId;
    QString userId;
    QByteArray tokenHash;
    quint64 authzVersionAtIssue = 0;
    QDateTime createdAtUtc;
    QDateTime lastActivityAtUtc;
    QDateTime idleExpiresAtUtc;
    QDateTime absoluteExpiresAtUtc;
    QDateTime revokedAtUtc;
    QString revokeReason;
    quint64 rowVersion = 1;
};

struct IssuedSession
{
    SessionRecord record;
    QString rawToken;
};

enum class SessionState
{
    Active,
    Invalid,
    Revoked,
    IdleExpired,
    AbsoluteExpired,
    UserDisabled,
    AuthzChanged,
};

class SessionTokenService
{
public:
    explicit SessionTokenService(SessionPolicy policy = {});

    std::optional<IssuedSession> issue(const UserAccount &user,
                                       const QDateTime &nowUtc) const;
    static std::optional<QByteArray> hashToken(QStringView rawToken);
    // Compatibility marker for the temporary pre-release no-timeout policy.
    static QDateTime noTimeoutMarker();
    SessionState evaluate(const SessionRecord &session, const UserAccount &user,
                          const QDateTime &nowUtc) const;
    QDateTime nextIdleExpiry(const SessionRecord &session,
                             const QDateTime &activityUtc) const;

private:
    bool policyIsValid() const;
    SessionPolicy policy_;
};

bool validateSessionRecord(const SessionRecord &session, QString *error = nullptr);

}  // namespace powercommscada::identity
