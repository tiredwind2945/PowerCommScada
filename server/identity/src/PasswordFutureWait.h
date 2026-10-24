#pragma once

#include "powercommscada/identity/AuthorizationLeaseProof.h"

#include <algorithm>
#include <chrono>
#include <functional>
#include <future>

namespace powercommscada::identity::detail {

enum class PasswordFutureWaitResult { Ready, TimedOut, Unavailable };

// Called only on the identity Repository's owning thread. The injected verifier
// must observe the real SQL lease; successful KDF work alone is never evidence.
// Its existing renewal guard rejects an expired proof or a delayed SQL reply.
template<typename Result>
PasswordFutureWaitResult waitForPasswordFuture(
    std::future<Result> &future, std::chrono::milliseconds timeout,
    const std::function<bool()> &verifyLease)
{
    using Clock = std::chrono::steady_clock;
    const auto deadline = Clock::now() + timeout;
    const auto interval = std::chrono::milliseconds(
        AuthorizationLeaseProof::ProbeIntervalMilliseconds);
    if (timeout <= std::chrono::milliseconds::zero())
        return PasswordFutureWaitResult::TimedOut;
    try {
        if (verifyLease && !verifyLease())
            return PasswordFutureWaitResult::Unavailable;
        for (;;) {
            const auto now = Clock::now();
            if (now >= deadline)
                return PasswordFutureWaitResult::TimedOut;
            const auto status = future.wait_until(std::min(deadline, now + interval));
            // Includes an immediately-ready result. Recheck before the caller
            // consumes it or performs any subsequent session/password mutation.
            if (verifyLease && !verifyLease())
                return PasswordFutureWaitResult::Unavailable;
            if (Clock::now() >= deadline)
                return PasswordFutureWaitResult::TimedOut;
            if (status == std::future_status::ready)
                return PasswordFutureWaitResult::Ready;
            // The bounded executor supplies promise futures, never deferred jobs.
            if (status == std::future_status::deferred)
                return PasswordFutureWaitResult::Unavailable;
        }
    } catch (...) {
        return PasswordFutureWaitResult::Unavailable;
    }
}

} // namespace powercommscada::identity::detail
