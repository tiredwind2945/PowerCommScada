#include "powercommscada/identity/SessionService.h"

#include "powercommscada/persistence/DbContracts.h"

#include <utility>

namespace powercommscada::identity {
namespace {

void wipe(QString &value)
{
    value.detach();
    for (QChar &character : value)
        character = QChar{};
    value.clear();
}

class ScopedStringWipe final
{
public:
    explicit ScopedStringWipe(QString &value)
        : m_value(value)
    {
    }
    ~ScopedStringWipe() { wipe(m_value); }

private:
    QString &m_value;
};

bool validServerTime(const QDateTime &time)
{
    return time.isValid() && time.timeSpec() == Qt::UTC;
}

}  // namespace

SessionService::SessionService(
    IIdentityRepository &identities,
    IAuthorizationRepository &authorizations,
    ISessionRepository &sessions,
    QVector<WorkspaceDefinition> registeredWorkspaces,
    SessionTokenService sessionTokens)
    : m_identities(identities)
    , m_authorizations(authorizations)
    , m_sessions(sessions)
    , m_registeredWorkspaces(std::move(registeredWorkspaces))
    , m_sessionTokens(std::move(sessionTokens))
{
}

CurrentSessionResult SessionService::invalid(
    CurrentSessionDiagnostic diagnostic) const
{
    return {CurrentSessionOutcome::InvalidSession, diagnostic, std::nullopt};
}

CurrentSessionResult SessionService::unavailable(
    CurrentSessionDiagnostic diagnostic) const
{
    return {CurrentSessionOutcome::ServiceUnavailable, diagnostic, std::nullopt};
}

CurrentSessionResult SessionService::currentSession(CurrentSessionRequest request)
{
    ScopedStringWipe tokenWipe(request.rawToken);
    if (!validServerTime(request.nowUtc))
        return invalid(CurrentSessionDiagnostic::RequestInvalid);

    const auto tokenHash = SessionTokenService::hashToken(request.rawToken);
    if (!tokenHash)
        return invalid(CurrentSessionDiagnostic::RequestInvalid);

    const auto found = m_sessions.findByTokenHash(*tokenHash);
    if (!found)
        return unavailable(CurrentSessionDiagnostic::SessionReadFailed);
    if (!found.value())
        return invalid(CurrentSessionDiagnostic::SessionNotFound);

    return evaluateRecord(*found.value(), request.nowUtc,
                          request.recordActivity, *tokenHash);
}

CurrentSessionResult SessionService::evaluateRecord(
    SessionRecord session, const QDateTime &nowUtc, bool recordActivity,
    QByteArrayView tokenHash)
{
    auto identity = m_identities.findById(session.userId);
    if (!identity)
        return unavailable(CurrentSessionDiagnostic::UserReadFailed);
    if (!identity.value())
        return invalid(CurrentSessionDiagnostic::UserMissing);

    UserAccount user = identity.value()->user;
    if (m_sessionTokens.evaluate(session, user, nowUtc) != SessionState::Active)
        return invalid(CurrentSessionDiagnostic::SessionInactive);

    AuthorizationSnapshot authorization{user.authzVersion, {}};
    if (!user.passwordChangeRequired) {
        auto loaded = m_authorizations.loadForHumanUser(user.userId);
        if (!loaded)
            return unavailable(CurrentSessionDiagnostic::AuthorizationReadFailed);
        if (loaded.value().authzVersion != user.authzVersion)
            return invalid(CurrentSessionDiagnostic::AuthorizationChanged);
        authorization = loaded.takeValue();
    }

    if (recordActivity) {
        for (int attempt = 0; attempt < 2; ++attempt) {
            const QDateTime idleExpiry =
                m_sessionTokens.nextIdleExpiry(session, nowUtc);
            if (!idleExpiry.isValid())
                return invalid(CurrentSessionDiagnostic::SessionInactive);

            auto updated = m_sessions.recordActivity(
                session.sessionId, session.rowVersion, nowUtc, idleExpiry);
            if (updated) {
                session = updated.takeValue();
                break;
            }
            if (updated.error().code != persistence::DbErrorCode::Conflict)
                return unavailable(CurrentSessionDiagnostic::ActivityWriteFailed);
            if (attempt != 0)
                return unavailable(CurrentSessionDiagnostic::ActivityConflict);

            auto refreshed = m_sessions.findByTokenHash(tokenHash);
            if (!refreshed)
                return unavailable(CurrentSessionDiagnostic::SessionReadFailed);
            if (!refreshed.value())
                return invalid(CurrentSessionDiagnostic::SessionNotFound);
            session = *refreshed.value();
            if (session.userId != user.userId
                || m_sessionTokens.evaluate(session, user, nowUtc)
                       != SessionState::Active) {
                return invalid(CurrentSessionDiagnostic::SessionInactive);
            }
        }
    }

    CurrentSessionSuccess success;
    success.session = std::move(session);
    success.user = std::move(user);
    success.authorization = std::move(authorization);
    success.workspaceAccess = m_workspaceAccess.evaluate(
        success.user.userId, success.authorization.bindings,
        m_registeredWorkspaces, nowUtc);
    return {CurrentSessionOutcome::Success, CurrentSessionDiagnostic::None,
            std::move(success), nowUtc};
}

LogoutResult SessionService::logout(LogoutRequest request)
{
    ScopedStringWipe tokenWipe(request.rawToken);
    if (!validServerTime(request.nowUtc))
        return {LogoutOutcome::InvalidRequest, LogoutDiagnostic::RequestInvalid};

    const auto tokenHash = SessionTokenService::hashToken(request.rawToken);
    if (!tokenHash)
        return {LogoutOutcome::InvalidRequest, LogoutDiagnostic::RequestInvalid};

    auto present = m_sessions.findByTokenHash(*tokenHash);
    if (!present) return {LogoutOutcome::ServiceUnavailable, LogoutDiagnostic::SessionRevokeFailed};
    if (!present.value()) return {LogoutOutcome::Success, LogoutDiagnostic::SessionAlreadyAbsent};
    auto mutationLease = m_mutationFence ? m_mutationFence() : std::shared_ptr<void>{};
    if (m_mutationFence && !mutationLease) return {LogoutOutcome::ServiceUnavailable, LogoutDiagnostic::SessionRevokeFailed};
    auto revoked = m_sessions.revokeByTokenHash(
        *tokenHash, request.nowUtc, QStringLiteral("user_logout"));
    if (revoked)
        return {LogoutOutcome::Success, LogoutDiagnostic::None};
    if (revoked.error().code == persistence::DbErrorCode::NotFound) {
        return {LogoutOutcome::Success,
                LogoutDiagnostic::SessionAlreadyAbsent};
    }
    return {LogoutOutcome::ServiceUnavailable,
            LogoutDiagnostic::SessionRevokeFailed};
}

}  // namespace powercommscada::identity
