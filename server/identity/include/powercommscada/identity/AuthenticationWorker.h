#pragma once

#include "powercommscada/identity/IdentityBackend.h"
#include "powercommscada/identity/AuthorizationLeaseProof.h"

#include <QFuture>
#include <QString>

#include <functional>
#include <memory>

namespace powercommscada::identity {

struct AuthenticationWorkerPolicy
{
    qsizetype maximumInFlightRequests = 64;
    unsigned long initializationTimeoutMilliseconds = 30 * 1000;
    unsigned long shutdownTimeoutMilliseconds = 30 * 1000;
};

enum class AuthenticationSubmitStatus
{
    Accepted,
    CapacityExceeded,
    NotRunning,
    ShuttingDown,
};

struct AuthenticationSubmission
{
    AuthenticationSubmitStatus status = AuthenticationSubmitStatus::NotRunning;
    QFuture<AuthenticationResult> result;

    bool accepted() const
    {
        return status == AuthenticationSubmitStatus::Accepted && result.isValid();
    }
};

struct CurrentSessionSubmission
{
    AuthenticationSubmitStatus status = AuthenticationSubmitStatus::NotRunning;
    QFuture<CurrentSessionResult> result;

    bool accepted() const
    {
        return status == AuthenticationSubmitStatus::Accepted && result.isValid();
    }
};

struct LogoutSubmission
{
    AuthenticationSubmitStatus status = AuthenticationSubmitStatus::NotRunning;
    QFuture<LogoutResult> result;

    bool accepted() const
    {
        return status == AuthenticationSubmitStatus::Accepted && result.isValid();
    }
};

struct PasswordChangeSubmission
{
    AuthenticationSubmitStatus status = AuthenticationSubmitStatus::NotRunning;
    QFuture<PasswordChangeResult> result;
    bool accepted() const
    {
        return status == AuthenticationSubmitStatus::Accepted && result.isValid();
    }
};

struct UserLookupSubmission
{
    AuthenticationSubmitStatus status = AuthenticationSubmitStatus::NotRunning;
    QFuture<UserLookupResult> result;
    bool accepted() const
    {
        return status == AuthenticationSubmitStatus::Accepted && result.isValid();
    }
};

struct UserDirectorySubmission
{
    AuthenticationSubmitStatus status = AuthenticationSubmitStatus::NotRunning;
    QFuture<UserDirectoryResult> result;
    bool accepted() const
    {
        return status == AuthenticationSubmitStatus::Accepted && result.isValid();
    }
};

struct AdministrationSubmission
{
    AuthenticationSubmitStatus status = AuthenticationSubmitStatus::NotRunning;
    QFuture<AdministrationResult> result;
    bool accepted() const { return status == AuthenticationSubmitStatus::Accepted && result.isValid(); }
};

struct ProjectDirectorySubmission
{
    AuthenticationSubmitStatus status = AuthenticationSubmitStatus::NotRunning;
    QFuture<ProjectDirectoryResult> result;
    bool accepted() const
    {
        return status == AuthenticationSubmitStatus::Accepted && result.isValid();
    }
};

/// 必须在调用线程中创建完整后端对象。该对象应拥有或间接拥有认证所需的
/// Repository/数据库连接，使它们的创建、使用和销毁都发生在认证线程。
using AuthenticationBackendFactory =
    std::function<std::unique_ptr<IIdentityBackend>(QString *error)>;

/// 单工作线程、有界队列的认证执行边界。transport 只提交值对象，不能持有或
/// 直接调用数据库 Repository。停止时允许正在执行的一项完成，并拒绝排队项。
class BoundedAuthenticationWorker final
{
public:
    explicit BoundedAuthenticationWorker(
        AuthenticationBackendFactory factory,
        AuthenticationWorkerPolicy policy = {});
    ~BoundedAuthenticationWorker();

    BoundedAuthenticationWorker(const BoundedAuthenticationWorker &) = delete;
    BoundedAuthenticationWorker &operator=(const BoundedAuthenticationWorker &) = delete;

    bool start(QString *error = nullptr);
    AuthenticationSubmission submit(AuthenticationRequest request);
    CurrentSessionSubmission submit(CurrentSessionRequest request);
    LogoutSubmission submit(LogoutRequest request);
    PasswordChangeSubmission submit(PasswordChangeRequest request);
    UserLookupSubmission submit(UserLookupRequest request);
    UserDirectorySubmission submit(UserDirectoryRequest request);
    ProjectDirectorySubmission submit(ProjectDirectoryRequest request);
    AdministrationSubmission submit(AdministrationRequest request);
    bool stop(QString *error = nullptr);
    bool isRunning() const;
    /// Copied to the backend on its owning worker thread before each request.
    void setAuthorizationMutationFence(AuthorizationMutationFence fence);
    void setAuthorizationLeaseLostHandler(std::function<void()> handler);
    std::shared_ptr<const AuthorizationLeaseProof> authorizationLeaseProof() const;

private:
    class Impl;
    std::unique_ptr<Impl> m_impl;
};

}  // namespace powercommscada::identity
