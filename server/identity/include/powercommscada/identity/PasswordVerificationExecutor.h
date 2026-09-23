#pragma once

#include "powercommscada/identity/PasswordHasher.h"

#include <QString>

#include <future>
#include <memory>

namespace powercommscada::identity {

enum class PasswordVerificationSubmitStatus
{
    Accepted,
    CapacityExceeded,
    ShuttingDown,
    InvalidConfiguration,
};

struct PasswordVerificationSubmission
{
    PasswordVerificationSubmitStatus status =
        PasswordVerificationSubmitStatus::InvalidConfiguration;
    std::future<PasswordVerification> result;

    bool accepted() const
    {
        return status == PasswordVerificationSubmitStatus::Accepted
               && result.valid();
    }
};

struct PasswordHashSubmission
{
    PasswordVerificationSubmitStatus status = PasswordVerificationSubmitStatus::InvalidConfiguration;
    std::future<PasswordHashCreation> result;
    bool accepted() const { return status == PasswordVerificationSubmitStatus::Accepted && result.valid(); }
};

class IPasswordVerificationExecutor
{
public:
    virtual ~IPasswordVerificationExecutor() = default;

    virtual PasswordVerificationSubmission submit(
        QString password, StoredPasswordHash record) = 0;
    virtual PasswordHashSubmission submitCreate(QString password)
    {
        Q_UNUSED(password);
        return {};
    }
};

/// 固定工作线程数并限制“运行中+排队中”总量。peppers 必须比执行器存活更久，
/// resolve 本身必须线程安全且有界返回，不能在此任务池内无限阻塞。
class BoundedPasswordVerificationExecutor final
    : public IPasswordVerificationExecutor
{
public:
    BoundedPasswordVerificationExecutor(
        PasswordHasher hasher, const IPasswordPepperProvider &peppers,
        int workerCount = 2, qsizetype maximumInFlight = 8);
    ~BoundedPasswordVerificationExecutor() override;

    BoundedPasswordVerificationExecutor(
        const BoundedPasswordVerificationExecutor &) = delete;
    BoundedPasswordVerificationExecutor &operator=(
        const BoundedPasswordVerificationExecutor &) = delete;

    PasswordVerificationSubmission submit(
        QString password, StoredPasswordHash record) override;
    PasswordHashSubmission submitCreate(QString password) override;

private:
    class Impl;
    std::unique_ptr<Impl> m_impl;
};

}  // namespace powercommscada::identity
