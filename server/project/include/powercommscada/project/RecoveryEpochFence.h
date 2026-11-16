#pragma once

#include <QByteArray>
#include <QString>
#include <memory>

namespace powercommscada::project {

// Linux local-host building block; not yet connected to any production path.
// The private directory and its parent filesystems are outside the database
// backup/restore domain and must be protected against rollback or replacement.
// All writers must hold a shared lease until their DB transaction ends. A
// controlled restore takes an exclusive lease, durably rotates, and holds it
// through restore. Process exit or an unknown commit can release a lease
// before the database server has finished its transaction: restore must also
// block new DB connections and independently prove all old DB sessions and
// transactions have ended (or stop and verify the database). Uncoordinated
// DB restores and other hosts are not fenced.
class RecoveryEpochFence {
public:
    enum class Mode { SharedWrite, ExclusiveRecovery };
    ~RecoveryEpochFence();
    RecoveryEpochFence(const RecoveryEpochFence &) = delete;
    RecoveryEpochFence &operator=(const RecoveryEpochFence &) = delete;

    // Explicit first-time provisioning only. Never call automatically when
    // existing fence state is missing, or after restoring a database. An
    // interrupted initialization is fenced by a durable marker. If the final
    // directory sync and the attempt to persist that marker both fail, local
    // storage cannot establish the post-crash state; trusted offline recovery
    // must resolve that uncertainty before starting any writer.
    static bool provision(const QString &directory, QString *error = nullptr);
    // Nonblocking. Missing/invalid state, inaccessible storage, or busy locks
    // fail closed. Compare the returned epoch with the request's epoch while
    // retaining this object until the transaction is definitively finished.
    static std::unique_ptr<RecoveryEpochFence> acquire(const QString &directory,
        Mode mode, QString *error = nullptr);
    QByteArray epoch() const;
    // Re-resolve the original protected path and check directory/lock identity
    // and epoch immediately before submitting. The caller must keep the lease
    // through the transaction and ensure trusted processes cannot replace the
    // authority directory during the whole window (a check is not a lock on
    // its parent directory entry). Once a check fails, the lease is invalid
    // even if the original path is subsequently restored.
    bool isCurrent(QByteArrayView expected, QString *error = nullptr) const;
    // Only an exclusive lease can rotate. Returns true only after the new
    // 32-byte epoch and parent directory are synced. A durable interruption
    // marker blocks other leases if rotation stops before that point. A false
    // or unknown result must abort the restore. A retained marker requires
    // explicit trusted offline repair, including another durable epoch change
    // before admission; it must never be cleared automatically.
    bool rotate(QString *error = nullptr);
private:
    struct Impl;
    explicit RecoveryEpochFence(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> m_impl;
};
}
