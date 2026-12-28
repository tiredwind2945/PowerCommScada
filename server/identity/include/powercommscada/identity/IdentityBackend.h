#pragma once

#include "powercommscada/identity/AuthenticationService.h"
#include "powercommscada/identity/IdentityAdministration.h"
#include "powercommscada/identity/SessionService.h"
#include "powercommscada/identity/PasswordChangeService.h"
#include "powercommscada/identity/UserLookupService.h"
#include "powercommscada/identity/ProjectDirectoryService.h"

#include <cstdint>
#include <functional>

namespace powercommscada::identity {

// An optional second reader. Its factory, lookups and destruction all run
// on one dedicated thread. Neither closure may borrow the primary SQL session.
using ReadOnlySessionLookup = std::function<CurrentSessionResult(CurrentSessionRequest)>;
using SessionReaderFactory = std::function<ReadOnlySessionLookup()>;

/// 身份工作线程中的统一同步后端。实现负责让所持 Repository 的完整生命周期
/// 都留在同一线程中。
class IIdentityBackend
{
public:
    virtual ~IIdentityBackend() = default;
    virtual void setAuthorizationMutationFence(AuthorizationMutationFence fence) { Q_UNUSED(fence); }
    virtual void setAuthorizationLeaseLostHandler(std::function<void()> handler) { Q_UNUSED(handler); }
    // Only a successful owner-thread lease query may report its monotonic
    // start time. Returning false forbids continuing the backend operation.
    virtual void setAuthorizationLeaseObservation(std::function<bool(std::int64_t)> observer) { Q_UNUSED(observer); }
    // If true, the owner already published the SQL observation. Never
    // overwrite it with an older timestamp from the submitting thread.
    virtual bool reportsAuthorizationLeaseObservation() const { return false; }
    virtual bool verifyAuthorizationLease() { return true; }
    virtual SessionReaderFactory sessionReaderFactory() const { return {}; }
    virtual AuthenticationResult authenticate(AuthenticationRequest request) = 0;
    virtual CurrentSessionResult currentSession(CurrentSessionRequest request) = 0;
    virtual LogoutResult logout(LogoutRequest request) = 0;
    virtual PasswordChangeResult changePassword(PasswordChangeRequest request)
    {
        Q_UNUSED(request);
        return {PasswordChangeOutcome::ServiceUnavailable};
    }
    virtual UserLookupResult lookupUser(UserLookupRequest request)
    {
        Q_UNUSED(request);
        return {UserLookupOutcome::ServiceUnavailable, std::nullopt};
    }
    virtual UserDirectoryResult listUsers(UserDirectoryRequest request)
    {
        Q_UNUSED(request);
        return {UserLookupOutcome::ServiceUnavailable, {}, {}};
    }
    virtual AdministrationResult administer(AdministrationRequest request)
    {
        Q_UNUSED(request);
        return {};
    }
    virtual ProjectDirectoryResult listProjects(ProjectDirectoryRequest request)
    {
        Q_UNUSED(request);
        return {ProjectDirectoryOutcome::ServiceUnavailable, {}, {}};
    }
};

}  // namespace powercommscada::identity
