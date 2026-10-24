#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>

namespace powercommscada::identity {

/// A bounded proof of the identity backend's single-instance lease. SQL stays
/// on its owner thread; final outbound guards only read these atomic values.
/// Expiry/loss cannot be renewed without beginning a new worker epoch.
class AuthorizationLeaseProof final {
public:
    using Epoch = std::uint64_t;
    static constexpr unsigned long ProbeIntervalMilliseconds = 250;
    static constexpr unsigned long LifetimeMilliseconds = 1500;
    static std::int64_t observationStarted() { return steadyMilliseconds(); }

    Epoch stamp() const { return m_epoch.load(); }
    bool usable(Epoch expected) const {
        if (!expected || expected != m_epoch.load() || m_lost.load()) return false;
        const auto until=m_validUntil.load();
        return until>steadyMilliseconds() && !m_lost.load() && expected==m_epoch.load();
    }
    bool usable() const { return usable(stamp()); }
    bool invalidate() {
        const bool first=!m_lost.exchange(true);
        m_validUntil.store(0);
        if(first)m_epoch.fetch_add(1);
        return first;
    }
    void beginEpoch() {
        m_lost.store(true);m_validUntil.store(0);m_epoch.fetch_add(1);m_lost.store(false);
    }
    bool renew(unsigned long lifetime=LifetimeMilliseconds) {
        return renewFrom(observationStarted(),lifetime);
    }
    bool renewFrom(std::int64_t observationStart,unsigned long lifetime=LifetimeMilliseconds) {
        if(m_lost.load() || !lifetime || lifetime>LifetimeMilliseconds)return false;
        const auto now=steadyMilliseconds();
        if(observationStart<=0||observationStart>now||now-observationStart>=static_cast<std::int64_t>(lifetime)) {
            invalidate();return false;
        }
        const auto previous=m_validUntil.load();
        // A blocked owner cannot revive a proof after its already-issued
        // evidence expired, even if the next SQL query eventually succeeds.
        if(previous && previous<=now){invalidate();return false;}
        m_validUntil.store(observationStart+static_cast<std::int64_t>(lifetime));
        return !m_lost.load();
    }
private:
    static std::int64_t steadyMilliseconds() {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    std::atomic<Epoch> m_epoch{1};
    std::atomic<std::int64_t> m_validUntil{0};
    std::atomic<bool> m_lost{true};
};

} // namespace powercommscada::identity
