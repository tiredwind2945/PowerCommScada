#include "powercommscada/identity/PasswordVerificationExecutor.h"

#include <QMutex>
#include <QMutexLocker>
#include <QThreadPool>

#include <atomic>
#include <exception>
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

}  // namespace

class BoundedPasswordVerificationExecutor::Impl
{
public:
    Impl(PasswordHasher hasher, const IPasswordPepperProvider &peppers,
         int workerCount, qsizetype maximumInFlight)
        : hasher(std::move(hasher))
        , peppers(peppers)
        , maximumInFlight(maximumInFlight)
        , valid(workerCount > 0 && workerCount <= 64
                && maximumInFlight >= workerCount
                && maximumInFlight <= 100000)
    {
        if (valid) {
            pool.setMaxThreadCount(workerCount);
            pool.setExpiryTimeout(-1);
        }
    }

    PasswordHasher hasher;
    const IPasswordPepperProvider &peppers;
    qsizetype maximumInFlight = 0;
    bool valid = false;
    bool accepting = true;
    std::atomic<qsizetype> inFlight{0};
    QMutex stateMutex;
    QThreadPool pool;
};

BoundedPasswordVerificationExecutor::BoundedPasswordVerificationExecutor(
    PasswordHasher hasher, const IPasswordPepperProvider &peppers,
    int workerCount, qsizetype maximumInFlight)
    : m_impl(std::make_unique<Impl>(std::move(hasher), peppers, workerCount,
                                    maximumInFlight))
{
}

BoundedPasswordVerificationExecutor::~BoundedPasswordVerificationExecutor()
{
    {
        QMutexLocker locker(&m_impl->stateMutex);
        m_impl->accepting = false;
    }
    m_impl->pool.waitForDone();
}

PasswordVerificationSubmission BoundedPasswordVerificationExecutor::submit(
    QString password, StoredPasswordHash record)
{
    QMutexLocker locker(&m_impl->stateMutex);
    if (!m_impl->valid) {
        wipe(password);
        return {PasswordVerificationSubmitStatus::InvalidConfiguration, {}};
    }
    if (!m_impl->accepting) {
        wipe(password);
        return {PasswordVerificationSubmitStatus::ShuttingDown, {}};
    }
    if (m_impl->inFlight.load(std::memory_order_relaxed)
        >= m_impl->maximumInFlight) {
        wipe(password);
        return {PasswordVerificationSubmitStatus::CapacityExceeded, {}};
    }

    auto promise = std::make_shared<std::promise<PasswordVerification>>();
    std::future<PasswordVerification> future = promise->get_future();
    m_impl->inFlight.fetch_add(1, std::memory_order_relaxed);
    Impl *impl = m_impl.get();
    impl->pool.start(
        [impl, password = std::move(password), record = std::move(record),
         promise = std::move(promise)]() mutable {
            try {
                promise->set_value(
                    impl->hasher.verify(password, record, impl->peppers));
            } catch (...) {
                promise->set_exception(std::current_exception());
            }
            wipe(password);
            impl->inFlight.fetch_sub(1, std::memory_order_relaxed);
        });
    return {PasswordVerificationSubmitStatus::Accepted, std::move(future)};
}

PasswordHashSubmission BoundedPasswordVerificationExecutor::submitCreate(
    QString password)
{
    QMutexLocker locker(&m_impl->stateMutex);
    if (!m_impl->valid) {
        wipe(password);
        return {};
    }
    if (!m_impl->accepting) {
        wipe(password);
        return {PasswordVerificationSubmitStatus::ShuttingDown, {}};
    }
    if (m_impl->inFlight.load(std::memory_order_relaxed)
        >= m_impl->maximumInFlight) {
        wipe(password);
        return {PasswordVerificationSubmitStatus::CapacityExceeded, {}};
    }
    auto promise = std::make_shared<std::promise<PasswordHashCreation>>();
    std::future<PasswordHashCreation> future = promise->get_future();
    m_impl->inFlight.fetch_add(1, std::memory_order_relaxed);
    Impl *impl = m_impl.get();
    impl->pool.start([impl, password = std::move(password),
                      promise = std::move(promise)]() mutable {
        try {
            promise->set_value(impl->hasher.create(password, impl->peppers));
        } catch (...) {
            promise->set_exception(std::current_exception());
        }
        wipe(password);
        impl->inFlight.fetch_sub(1, std::memory_order_relaxed);
    });
    return {PasswordVerificationSubmitStatus::Accepted, std::move(future)};
}

}  // namespace powercommscada::identity
