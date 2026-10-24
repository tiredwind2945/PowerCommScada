#include "powercommscada/identity/PasswordChangeService.h"
#include "PasswordFutureWait.h"

#include "powercommscada/identity/Authorization.h"

#include <chrono>
#include <exception>
#include <algorithm>

namespace powercommscada::identity {
namespace {

void wipe(QString &value)
{
    value.detach();
    for (QChar &character : value)
        character = QChar{};
    value.clear();
}

struct SensitiveRequestWipe
{
    PasswordChangeRequest &request;
    ~SensitiveRequestWipe()
    {
        wipe(request.rawToken);
        wipe(request.currentPassword);
        wipe(request.newPassword);
    }
};

constexpr auto kPasswordJobTimeout = std::chrono::seconds(20);

}  // namespace

PasswordChangeService::PasswordChangeService(
    IIdentityRepository &identities, SessionService &sessions,
    IPasswordVerificationExecutor &passwords, std::function<QDateTime()> now, PasswordPolicy policy)
    : m_identities(identities), m_sessions(sessions), m_passwords(passwords), m_now(std::move(now)), m_policy(policy)
{
}

PasswordChangeResult PasswordChangeService::change(PasswordChangeRequest request)
{
    SensitiveRequestWipe cleanup{request};
    if (request.currentPassword.isEmpty() || !m_policy.accepts(request.newPassword)
        || request.currentPassword.size() > 1024
        || request.newPassword.size() > 1024
        || request.currentPassword == request.newPassword
        || !request.nowUtc.isValid() || request.nowUtc.timeSpec() != Qt::UTC) {
        return {PasswordChangeOutcome::InvalidRequest};
    }

    auto session = m_sessions.currentSession(
        CurrentSessionRequest{request.rawToken, request.nowUtc, false});
    if (session.outcome == CurrentSessionOutcome::InvalidSession)
        return {PasswordChangeOutcome::InvalidSession};
    if (!session.succeeded())
        return {PasswordChangeOutcome::ServiceUnavailable};

    const auto &active = *session.success;
    if (!m_policy.accepts(request.newPassword, active.user.username))
        return {PasswordChangeOutcome::InvalidRequest};
    AuthorizationEvaluator evaluator;
    const bool canChangeSelf = evaluator.allowsInAnyScope(
        active.user.userId, active.authorization.bindings,
        QStringLiteral("identity.password.change_self"), request.nowUtc);
    const bool canManageUsers = evaluator.allowsInAnyScope(
        active.user.userId, active.authorization.bindings,
        QStringLiteral("iam.user.manage"), request.nowUtc);
    if (!active.user.passwordChangeRequired && !canChangeSelf && !canManageUsers) {
        return {PasswordChangeOutcome::Forbidden};
    }
    const auto found = m_identities.findById(active.user.userId);
    if (!found || !found.value())
        return {PasswordChangeOutcome::ServiceUnavailable};
    const LoginIdentityRecord identity = *found.value();
    if (!identity.user.enabled || identity.user.rowVersion != active.user.rowVersion
        || identity.user.authzVersion != active.user.authzVersion
        || identity.user.passwordChangeRequired != active.user.passwordChangeRequired)
        return {PasswordChangeOutcome::Conflict};

    if (m_leaseVerifier && !m_leaseVerifier())
        return {PasswordChangeOutcome::ServiceUnavailable};
    auto verification = m_passwords.submit(
        std::move(request.currentPassword), identity.password);
    if (!verification.accepted())
        return {PasswordChangeOutcome::ServiceBusy};
    if (detail::waitForPasswordFuture(verification.result, kPasswordJobTimeout,
            m_leaseVerifier) != detail::PasswordFutureWaitResult::Ready) {
        return {PasswordChangeOutcome::ServiceUnavailable};
    }
    try {
        if (verification.result.get() != PasswordVerification::Match)
            return {PasswordChangeOutcome::InvalidCurrentPassword};
    } catch (const std::exception &) {
        return {PasswordChangeOutcome::ServiceUnavailable};
    } catch (...) {
        return {PasswordChangeOutcome::ServiceUnavailable};
    }

    // Both KDF jobs run in the password pool. This owner thread observes the
    // real SQL lease during each wait and again between the jobs; no elapsed
    // job may revive an already expired proof.
    if (m_leaseVerifier && !m_leaseVerifier())
        return {PasswordChangeOutcome::ServiceUnavailable};
    auto creation = m_passwords.submitCreate(std::move(request.newPassword));
    if (!creation.accepted())
        return {PasswordChangeOutcome::ServiceBusy};
    if (detail::waitForPasswordFuture(creation.result, kPasswordJobTimeout,
            m_leaseVerifier) != detail::PasswordFutureWaitResult::Ready)
        return {PasswordChangeOutcome::ServiceUnavailable};
    try {
        auto generated = creation.result.get();
        if (!generated.succeeded())
            return {PasswordChangeOutcome::ServiceUnavailable};
        if (m_leaseVerifier && !m_leaseVerifier())
            return {PasswordChangeOutcome::ServiceUnavailable};
        // Password verification and creation can outlast the session or grant validity.
        const QDateTime serverNow = m_now();
        if (!serverNow.isValid() || serverNow.timeSpec() != Qt::UTC)
            return {PasswordChangeOutcome::ServiceUnavailable};
        const QDateTime commitTime = std::max(request.nowUtc, serverNow);
        auto refreshed = m_sessions.currentSession({request.rawToken, commitTime, false});
        if (refreshed.outcome == CurrentSessionOutcome::InvalidSession)
            return {PasswordChangeOutcome::InvalidSession};
        if (!refreshed.succeeded())
            return {PasswordChangeOutcome::ServiceUnavailable};
        const auto &fresh = *refreshed.success;
        if (!fresh.user.enabled || fresh.user.userId != active.user.userId
            || fresh.user.rowVersion != identity.user.rowVersion
            || fresh.user.authzVersion != active.user.authzVersion
            || fresh.user.passwordChangeRequired != active.user.passwordChangeRequired)
            return {PasswordChangeOutcome::Conflict};
        if (!fresh.user.passwordChangeRequired
            && !evaluator.allowsInAnyScope(fresh.user.userId, fresh.authorization.bindings,
                QStringLiteral("identity.password.change_self"), commitTime)
            && !evaluator.allowsInAnyScope(fresh.user.userId, fresh.authorization.bindings,
                QStringLiteral("iam.user.manage"), commitTime))
            return {PasswordChangeOutcome::Forbidden};
        auto auditContext = request.auditContext;
        auditContext.sessionId = fresh.session.sessionId;
        auditContext.authzVersion = fresh.user.authzVersion;
        auditContext.reasonCode = QStringLiteral("PASSWORD_CHANGED");
        if (m_leaseVerifier && !m_leaseVerifier())
            return {PasswordChangeOutcome::ServiceUnavailable};
        auto mutationLease = m_mutationFence ? m_mutationFence() : std::shared_ptr<void>{};
        if (m_mutationFence && !mutationLease) return {PasswordChangeOutcome::ServiceUnavailable};
        auto updated = m_identities.changePasswordAudited(
            active.user.userId, identity.user.rowVersion, *generated.record,
            commitTime,auditContext);
        if (!updated) {
            return {updated.error().code == persistence::DbErrorCode::Conflict
                        ? PasswordChangeOutcome::Conflict
                        : PasswordChangeOutcome::ServiceUnavailable};
        }
        return {PasswordChangeOutcome::Success};
    } catch (const std::exception &) {
        return {PasswordChangeOutcome::ServiceUnavailable};
    } catch (...) {
        return {PasswordChangeOutcome::ServiceUnavailable};
    }
}

}  // namespace powercommscada::identity
