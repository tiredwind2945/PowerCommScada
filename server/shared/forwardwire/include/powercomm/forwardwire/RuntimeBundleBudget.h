#pragma once

#include <QtCore/QtGlobal>
#include <memory>

namespace PowerComm::ForwardWire {

class RuntimeBundleBudget;
struct RuntimeBundleBudgetState;

// One acquisition is shared by every owner of the same retained bundle. Its
// credit is returned only when the final owner releases this object.
class RuntimeBundleLease final {
public:
    ~RuntimeBundleLease();
    RuntimeBundleLease(const RuntimeBundleLease &) = delete;
    RuntimeBundleLease &operator=(const RuntimeBundleLease &) = delete;
    qsizetype bytes() const noexcept { return m_bytes; }
private:
    friend class RuntimeBundleBudget;
    RuntimeBundleLease(std::shared_ptr<RuntimeBundleBudgetState>, qsizetype);
    std::shared_ptr<RuntimeBundleBudgetState> m_state;
    qsizetype m_bytes = 0;
    bool m_charged = false;
};

struct RuntimeBundleBudgetSnapshot {
    qsizetype bytes = 0;
    qsizetype leases = 0;
    quint64 rejected = 0;
};

// Construct once per node and share this budget across validation, publication
// and transport. owns() rejects leases issued by another node's budget.
class RuntimeBundleBudget final {
public:
    static constexpr qsizetype MaximumBytes = 512 * 1024 * 1024;
    explicit RuntimeBundleBudget(qsizetype maximumBytes, qsizetype maximumLeases = 1);
    bool valid() const noexcept;
    std::shared_ptr<const RuntimeBundleLease> tryAcquire(qsizetype bytes) const;
    bool owns(const std::shared_ptr<const RuntimeBundleLease> &) const noexcept;
    RuntimeBundleBudgetSnapshot snapshot() const;
private:
    std::shared_ptr<RuntimeBundleBudgetState> m_state;
};
} // namespace PowerComm::ForwardWire
