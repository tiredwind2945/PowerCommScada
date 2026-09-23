#include "powercommscada/identity/PasswordChangeService.h"

#include "powercommscada/identity/Authorization.h"

#include <chrono>
#include <exception>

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
    IPasswordVerificationExecutor &passwords)
    : m_identities(identities), m_sessions(sessions), m_passwords(passwords)
{
}

PasswordChangeResult PasswordChangeService::change(PasswordChangeRequest request)
{
    SensitiveRequestWipe cleanup{request};
    if (request.currentPassword.isEmpty() || request.newPassword.size() < 12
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
    AuthorizationEvaluator evaluator;
    const bool canChangeSelf = evaluator.allowsInAnyScope(
        active.user.userId, active.authorization.bindings,
        QStringLiteral("identity.password.change_self"), request.nowUtc);
    const bool canManageUsers = evaluator.allowsInAnyScope(
        active.user.userId, active.authorization.bindings,
        QStringLiteral("iam.user.manage"), request.nowUtc);
    if (!canChangeSelf && !canManageUsers) {
        return {PasswordChangeOutcome::Forbidden};
    }
    const auto found = m_identities.findById(active.user.userId);
    if (!found || !found.value())
        return {PasswordChangeOutcome::ServiceUnavailable};
    const LoginIdentityRecord identity = *found.value();
    if (identity.user.rowVersion != active.user.rowVersion)
        return {PasswordChangeOutcome::Conflict};

    auto verification = m_passwords.submit(
        std::move(request.currentPassword), identity.password);
    if (!verification.accepted())
        return {PasswordChangeOutcome::ServiceBusy};
    if (verification.result.wait_for(kPasswordJobTimeout)
        != std::future_status::ready) {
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

    auto creation = m_passwords.submitCreate(std::move(request.newPassword));
    if (!creation.accepted())
        return {PasswordChangeOutcome::ServiceBusy};
    if (creation.result.wait_for(kPasswordJobTimeout) != std::future_status::ready)
        return {PasswordChangeOutcome::ServiceUnavailable};
    try {
        auto generated = creation.result.get();
        if (!generated.succeeded())
            return {PasswordChangeOutcome::ServiceUnavailable};
        auto updated = m_identities.changePassword(
            active.user.userId, identity.user.rowVersion, *generated.record,
            request.nowUtc);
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
