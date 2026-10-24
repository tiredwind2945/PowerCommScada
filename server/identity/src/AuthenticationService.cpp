#include "powercommscada/identity/AuthenticationService.h"
#include "PasswordFutureWait.h"

#include <chrono>
#include <exception>
#include <utility>

namespace powercommscada::identity {
namespace {

AuthenticationResult failure(AuthenticationOutcome outcome,
                             AuthenticationDiagnostic diagnostic)
{
    return AuthenticationResult{outcome, diagnostic, std::nullopt};
}

bool utc(const QDateTime &value)
{
    return value.isValid() && value.timeSpec() == Qt::UTC;
}

void wipe(QString &value)
{
    value.detach();
    for (QChar &character : value)
        character = QChar{};
    value.clear();
}

class ScopedPasswordWipe
{
public:
    explicit ScopedPasswordWipe(QString &password)
        : m_password(password)
    {
    }

    ~ScopedPasswordWipe() { wipe(m_password); }

private:
    QString &m_password;
};

bool safeReturnPath(QStringView value, qsizetype maximumCharacters)
{
    if (value.isEmpty())
        return true;
    if (value.size() > maximumCharacters || !value.startsWith(u'/')
        || value.startsWith(QStringLiteral("//")) || value.contains(u'\\')) {
        return false;
    }
    for (const QChar character : value) {
        if (character.category() == QChar::Other_Control)
            return false;
    }
    return true;
}

AuthenticationDiagnostic verificationDiagnostic(PasswordVerification result)
{
    switch (result) {
    case PasswordVerification::Match:
    case PasswordVerification::Mismatch:
    case PasswordVerification::InvalidPassword:
        return AuthenticationDiagnostic::CredentialsRejected;
    case PasswordVerification::UnsupportedRecord:
    case PasswordVerification::PepperUnavailable:
    case PasswordVerification::DerivationFailed:
        return AuthenticationDiagnostic::CredentialBackendUnavailable;
    }
    return AuthenticationDiagnostic::CredentialBackendUnavailable;
}

}  // namespace

AuthenticationService::AuthenticationService(
    IIdentityRepository &identities,
    IAuthorizationRepository &authorizations,
    ISessionRepository &sessions,
    IPasswordVerificationExecutor &passwords,
    ILoginAttemptLimiter &attempts,
    StoredPasswordHash dummyPasswordRecord,
    QVector<WorkspaceDefinition> registeredWorkspaces,
    PasswordHasher policyHasher,
    SessionTokenService sessionTokens,
    AuthenticationPolicy policy)
    : m_identities(identities)
    , m_authorizations(authorizations)
    , m_sessions(sessions)
    , m_passwords(passwords)
    , m_attempts(attempts)
    , m_dummyPasswordRecord(std::move(dummyPasswordRecord))
    , m_registeredWorkspaces(std::move(registeredWorkspaces))
    , m_policyHasher(std::move(policyHasher))
    , m_sessionTokens(std::move(sessionTokens))
    , m_policy(policy)
{
}

AuthenticationResult AuthenticationService::authenticate(
    AuthenticationRequest request)
{
    ScopedPasswordWipe passwordWipe(request.password);
    if (!policyIsValid()) {
        return failure(AuthenticationOutcome::ServiceUnavailable,
                       AuthenticationDiagnostic::CredentialBackendUnavailable);
    }
    QString normalizedUsername;
    if (!requestIsValid(request, &normalizedUsername)) {
        return failure(AuthenticationOutcome::InvalidRequest,
                       AuthenticationDiagnostic::RequestInvalid);
    }

    const LoginAttemptDecision preflight = m_attempts.check(
        normalizedUsername, request.sourceKey, request.nowUtc);
    if (preflight == LoginAttemptDecision::AccountLimited) {
        return failure(AuthenticationOutcome::RateLimited,
                       AuthenticationDiagnostic::AccountLimited);
    }
    if (preflight == LoginAttemptDecision::SourceLimited) {
        return failure(AuthenticationOutcome::RateLimited,
                       AuthenticationDiagnostic::SourceLimited);
    }
    if (preflight == LoginAttemptDecision::InvalidInput) {
        return failure(AuthenticationOutcome::InvalidRequest,
                       AuthenticationDiagnostic::RequestInvalid);
    }
    if (preflight != LoginAttemptDecision::Allowed) {
        return failure(AuthenticationOutcome::ServiceUnavailable,
                       AuthenticationDiagnostic::LimiterCapacityExceeded);
    }

    const auto identityResult = m_identities.findForLogin(request.username);
    if (!identityResult) {
        return failure(AuthenticationOutcome::ServiceUnavailable,
                       AuthenticationDiagnostic::IdentityReadFailed);
    }
    const std::optional<LoginIdentityRecord> identity = identityResult.value();
    const StoredPasswordHash verificationRecord = identity.has_value()
        ? identity->password
        : m_dummyPasswordRecord;

    PasswordVerificationSubmission verification = m_passwords.submit(
        std::move(request.password), verificationRecord);
    if (!verification.accepted()) {
        return failure(AuthenticationOutcome::ServiceBusy,
                       AuthenticationDiagnostic::PasswordQueueFull);
    }
    const auto waitStatus = detail::waitForPasswordFuture(verification.result,
        std::chrono::milliseconds(m_policy.passwordVerificationTimeoutMilliseconds),
        m_leaseVerifier);
    if (waitStatus != detail::PasswordFutureWaitResult::Ready) {
        return failure(AuthenticationOutcome::ServiceUnavailable,
            waitStatus == detail::PasswordFutureWaitResult::TimedOut
                ? AuthenticationDiagnostic::PasswordVerificationTimedOut
                : AuthenticationDiagnostic::CredentialBackendUnavailable);
    }

    PasswordVerification passwordResult = PasswordVerification::DerivationFailed;
    try {
        passwordResult = verification.result.get();
    } catch (const std::exception &) {
        return failure(AuthenticationOutcome::ServiceUnavailable,
                       AuthenticationDiagnostic::CredentialBackendUnavailable);
    } catch (...) {
        return failure(AuthenticationOutcome::ServiceUnavailable,
                       AuthenticationDiagnostic::CredentialBackendUnavailable);
    }

    if (passwordResult == PasswordVerification::UnsupportedRecord
        || passwordResult == PasswordVerification::PepperUnavailable
        || passwordResult == PasswordVerification::DerivationFailed) {
        return failure(AuthenticationOutcome::InvalidCredentials,
                       AuthenticationDiagnostic::CredentialBackendUnavailable);
    }

    if (!identity.has_value() || passwordResult != PasswordVerification::Match
        || !identity->user.enabled) {
        const LoginAttemptDecision recorded = m_attempts.recordFailure(
            normalizedUsername, request.sourceKey, request.nowUtc);
        if (recorded == LoginAttemptDecision::CapacityExceeded
            || recorded == LoginAttemptDecision::InvalidInput) {
            return failure(AuthenticationOutcome::ServiceUnavailable,
                           AuthenticationDiagnostic::LimiterCapacityExceeded);
        }
        AuthenticationDiagnostic diagnostic = verificationDiagnostic(passwordResult);
        if (passwordResult == PasswordVerification::Match && identity.has_value()
            && !identity->user.enabled) {
            diagnostic = AuthenticationDiagnostic::AccountDisabled;
        }
        return failure(AuthenticationOutcome::InvalidCredentials, diagnostic);
    }

    m_attempts.recordSuccess(normalizedUsername, request.nowUtc);
    const auto refreshedResult = m_identities.findById(identity->user.userId);
    if (!refreshedResult || !refreshedResult.value().has_value()) {
        return failure(AuthenticationOutcome::ServiceUnavailable,
                       AuthenticationDiagnostic::IdentityReadFailed);
    }
    const LoginIdentityRecord refreshed = *refreshedResult.value();
    if (!refreshed.user.enabled
        || !passwordRecordsEqual(identity->password, refreshed.password)) {
        return failure(AuthenticationOutcome::InvalidCredentials,
                       AuthenticationDiagnostic::IdentityChangedDuringLogin);
    }
    // A temporary password proves identity only. Issue a session for the self-change
    // endpoint, while withholding all role bindings and workspace access.
    AuthorizationSnapshot authorization{refreshed.user.authzVersion, {}};
    if (!refreshed.user.passwordChangeRequired) {
        const auto authorizationResult =
            m_authorizations.loadForHumanUser(refreshed.user.userId);
        if (!authorizationResult) {
            return failure(AuthenticationOutcome::ServiceUnavailable,
                           AuthenticationDiagnostic::AuthorizationReadFailed);
        }
        authorization = authorizationResult.value();
        if (authorization.authzVersion != refreshed.user.authzVersion) {
            return failure(AuthenticationOutcome::ServiceUnavailable,
                           AuthenticationDiagnostic::AuthorizationChangedDuringLogin);
        }
    }

    auto issued = m_sessionTokens.issue(refreshed.user, request.nowUtc);
    if (!issued.has_value()) {
        return failure(AuthenticationOutcome::ServiceUnavailable,
                       AuthenticationDiagnostic::SessionIssueFailed);
    }
    const auto storedSession = m_sessions.create(issued->record);
    if (!storedSession) {
        wipe(issued->rawToken);
        return failure(AuthenticationOutcome::ServiceUnavailable,
                       AuthenticationDiagnostic::SessionWriteFailed);
    }

    AuthenticationSuccess success;
    success.user = refreshed.user;
    success.authorization = authorization;
    success.issuedSession = std::move(*issued);
    success.issuedSession.record = storedSession.value();
    success.workspaceAccess = m_workspaceAccess.evaluate(
        refreshed.user.userId, authorization.bindings,
        m_registeredWorkspaces, request.nowUtc);
    success.validatedReturnPath = refreshed.user.passwordChangeRequired
        ? QStringLiteral("/password") : request.returnPath;
    success.passwordRehashRequired =
        m_policyHasher.needsRehash(refreshed.password);
    return AuthenticationResult{AuthenticationOutcome::Success,
                                AuthenticationDiagnostic::None,
                                std::move(success)};
}

bool AuthenticationService::policyIsValid() const
{
    return m_policy.passwordVerificationTimeoutMilliseconds > 0
           && m_policy.passwordVerificationTimeoutMilliseconds <= 2 * 60 * 1000
           && m_policy.maximumUsernameCharacters > 0
           && m_policy.maximumUsernameCharacters <= 1024
           && m_policy.maximumPasswordCharacters > 0
           && m_policy.maximumPasswordCharacters <= 4096
           && m_policy.maximumReturnPathCharacters > 0
           && m_policy.maximumReturnPathCharacters <= 8192
           && m_policyHasher.supports(m_dummyPasswordRecord);
}

bool AuthenticationService::requestIsValid(
    const AuthenticationRequest &request, QString *normalizedUsername) const
{
    if (!normalizedUsername || !utc(request.nowUtc)
        || request.username.isEmpty()
        || request.username.size() > m_policy.maximumUsernameCharacters
        || request.password.isEmpty()
        || request.password.size() > m_policy.maximumPasswordCharacters
        || !safeReturnPath(request.returnPath,
                           m_policy.maximumReturnPathCharacters)) {
        return false;
    }
    *normalizedUsername = normalizeUsername(request.username);
    return !normalizedUsername->isEmpty()
           && normalizedUsername->size() <= m_policy.maximumUsernameCharacters;
}

bool AuthenticationService::passwordRecordsEqual(
    const StoredPasswordHash &left, const StoredPasswordHash &right)
{
    return left.algorithm == right.algorithm
           && left.formatVersion == right.formatVersion
           && left.iterations == right.iterations
           && left.salt == right.salt
           && left.derivedKey == right.derivedKey
           && left.pepperRef == right.pepperRef;
}

}  // namespace powercommscada::identity
