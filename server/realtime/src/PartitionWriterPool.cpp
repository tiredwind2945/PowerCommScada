#include "powercommscada/realtime/PartitionWriterPool.h"
#include <condition_variable>
#include <deque>
#include <limits>
#include <mutex>
#include <thread>
#include <variant>
#include <vector>

namespace powercommscada::realtime {
namespace {
using Clock = std::chrono::steady_clock;
using Payload = std::variant<PointPartitionSnapshot, PointPartitionBatch, PartitionSynchronizationProof>;
qsizetype textBytes(const QString &s) { return s.size() * qsizetype(sizeof(QChar)); }
qsizetype pointBytes(const PointState &p)
{
    qsizetype result = sizeof(PointState) + 128 + textBytes(p.pointId) + textBytes(p.bindingId) + textBytes(p.channelId);
    if (const auto *s = std::get_if<QString>(&p.value)) result += textBytes(*s);
    if (const auto *e = std::get_if<EnumerationValue>(&p.value)) result += textBytes(e->code);
    if (p.quality.raw) result += textBytes(p.quality.raw->protocol);
    return result;
}
qsizetype identityBytes(const PointPartitionIdentity &id)
{
    return textBytes(id.projectId) + textBytes(id.nodeId) + textBytes(id.instanceId)
        + textBytes(id.configRevision) + textBytes(id.streamId);
}
qsizetype charge(const Payload &payload)
{
    qsizetype result = 1024;
    std::visit([&](const auto &value) {
        using T = std::decay_t<decltype(value)>;
        if constexpr (std::is_same_v<T, PartitionSynchronizationProof>) {
            result += textBytes(value.streamId) + textBytes(value.snapshotId);
        } else if constexpr (std::is_same_v<T, PointPartitionSnapshot>) {
            result += identityBytes(value.identity);
            result += textBytes(value.snapshotId);
            for (auto it = value.points.cbegin(); it != value.points.cend(); ++it)
                result += textBytes(it.key()) + pointBytes(it.value());
            for (auto it = value.sourceGenerations.cbegin(); it != value.sourceGenerations.cend(); ++it)
                result += 128 + textBytes(it.key());
        } else {
            result += identityBytes(value.identity);
            for (const auto &update : value.updates) result += sizeof(update.sequence) + pointBytes(update.point);
        }
    }, payload);
    return result;
}
}
bool PartitionWriterBudget::valid() const
{
    return workers >= 1 && workers <= 16 && partitionTasks >= 1 && partitionTasks <= 64
        && nodeTasks >= partitionTasks && nodeTasks <= 4096
        && partitionBytes >= 1024 && partitionBytes <= 128 * 1024 * 1024
        && nodeBytes >= partitionBytes && nodeBytes <= 256 * 1024 * 1024;
}
struct PartitionWriterPool::Impl {
    struct Task {
        quint64 ticket;
        RuntimePartitionCursor cursor;
        Payload payload;
        qsizetype bytes;
        Clock::time_point submitted;
    };
    struct Done {
        PartitionWriteResult result;
        qsizetype bytes;
        Clock::time_point submitted;
    };
    struct Usage { qsizetype tasks = 0, bytes = 0; };
    std::shared_ptr<PartitionedPointStore> store;
    PartitionWriterBudget budget;
    mutable std::mutex mutex;
    std::condition_variable available;
    std::vector<std::deque<Task>> queues;
    std::vector<std::thread> threads;
    std::deque<Done> results;
    QHash<QString, Usage> usage;
    QHash<quint64, Clock::time_point> pending;
    qsizetype bytes = 0;
    quint64 nextTicket = 1, rejected = 0;
    bool running = false;

    void run(int owner)
    {
        for (;;) {
            std::unique_lock<std::mutex> lock(mutex);
            available.wait(lock, [&] { return !running || !queues[owner].empty(); });
            if (!running) return;
            auto task = std::move(queues[owner].front()); queues[owner].pop_front();
            lock.unlock();
            PartitionWriteResult result{task.ticket, task.cursor, false, {}};
            if (auto *snapshot = std::get_if<PointPartitionSnapshot>(&task.payload))
                result.applied = store->installSnapshot(task.cursor, std::move(*snapshot), &result.error);
            else if (auto *batch = std::get_if<PointPartitionBatch>(&task.payload))
                result.applied = store->apply(task.cursor, std::move(*batch), &result.error);
            else result.applied = store->completeSynchronization(task.cursor, std::get<PartitionSynchronizationProof>(task.payload), &result.error);
            lock.lock();
            results.push_back({std::move(result), task.bytes, task.submitted});
        }
    }
    std::optional<quint64> submit(RuntimePartitionCursor cursor, Payload payload)
    {
        const auto trusted = store ? store->cursor(cursor.partitionId) : std::nullopt;
        if (!trusted || trusted->planSha256 != cursor.planSha256 || trusted->sessionEpoch != cursor.sessionEpoch
            || trusted->incarnation != cursor.incarnation) return std::nullopt;
        const auto amount = charge(payload);
        std::unique_lock<std::mutex> lock(mutex);
        const auto used = usage.value(cursor.partitionId);
        if (!running || !nextTicket || used.tasks >= budget.partitionTasks || pending.size() >= budget.nodeTasks
            || amount > budget.partitionBytes - used.bytes || amount > budget.nodeBytes - bytes) {
            ++rejected;
            lock.unlock();
            // No stale/current lie after rejecting an authenticated current frame.
            store->resynchronize(cursor);
            return std::nullopt;
        }
        const auto ticket = nextTicket++;
        const auto time = Clock::now();
        auto &u = usage[cursor.partitionId]; ++u.tasks; u.bytes += amount;
        pending.insert(ticket, time); bytes += amount;
        const auto owner = qHash(cursor.partitionId, 0) % queues.size();
        queues[owner].push_back({ticket, std::move(cursor), std::move(payload), amount, time});
        lock.unlock(); available.notify_all(); return ticket;
    }
};
PartitionWriterPool::PartitionWriterPool(std::shared_ptr<PartitionedPointStore> store, PartitionWriterBudget budget)
    : m_impl(std::make_unique<Impl>())
{
    m_impl->store = std::move(store); m_impl->budget = budget;
    if (!m_impl->store || !m_impl->store->valid() || !budget.valid()) return;
    m_impl->queues.resize(size_t(budget.workers)); m_impl->running = true;
    for (int i = 0; i < budget.workers; ++i) m_impl->threads.emplace_back([this, i] { m_impl->run(i); });
}
PartitionWriterPool::~PartitionWriterPool() { stop(); }
bool PartitionWriterPool::valid() const { std::lock_guard<std::mutex> lock(m_impl->mutex); return m_impl->running; }
std::optional<quint64> PartitionWriterPool::submitSnapshot(RuntimePartitionCursor cursor, PointPartitionSnapshot snapshot)
{
    if (snapshot.points.size() > PointPartitionStore::MaximumPoints
        || snapshot.sourceGenerations.size() > PointPartitionStore::MaximumSourceBindings) {
        if (m_impl->store) m_impl->store->resynchronize(cursor);
        return std::nullopt;
    }
    return m_impl->submit(std::move(cursor), std::move(snapshot));
}
std::optional<quint64> PartitionWriterPool::submitBatch(RuntimePartitionCursor cursor, PointPartitionBatch batch)
{
    if (batch.updates.isEmpty() || batch.updates.size() > 1024) {
        if (m_impl->store) m_impl->store->resynchronize(cursor);
        return std::nullopt;
    }
    return m_impl->submit(std::move(cursor), std::move(batch));
}
std::optional<quint64> PartitionWriterPool::submitSynchronizationProof(RuntimePartitionCursor cursor, PartitionSynchronizationProof proof)
{
    if (proof.streamId.isEmpty() || proof.streamId.size() > 64 || proof.snapshotId.isEmpty()
        || proof.snapshotId.size() > 64 || !proof.nextSequence) {
        if (m_impl->store) m_impl->store->resynchronize(cursor);
        return std::nullopt;
    }
    return m_impl->submit(std::move(cursor), std::move(proof));
}
QVector<PartitionWriteResult> PartitionWriterPool::takeResults(qsizetype maximum)
{
    QVector<PartitionWriteResult> result;
    if (maximum < 1 || maximum > 512) return result;
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    while (!m_impl->results.empty() && result.size() < maximum) {
        auto done = std::move(m_impl->results.front()); m_impl->results.pop_front();
        auto &u = m_impl->usage[done.result.cursor.partitionId]; --u.tasks; u.bytes -= done.bytes;
        m_impl->bytes -= done.bytes; m_impl->pending.remove(done.result.ticket);
        result.append(std::move(done.result));
    }
    return result;
}
PartitionWriterStatus PartitionWriterPool::status() const
{
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    PartitionWriterStatus result{m_impl->pending.size(), m_impl->bytes, qsizetype(m_impl->results.size()), m_impl->rejected, 0};
    const auto now = Clock::now();
    for (const auto time : m_impl->pending)
        result.oldestMilliseconds = std::max(result.oldestMilliseconds,
            qint64(std::chrono::duration_cast<std::chrono::milliseconds>(now - time).count()));
    return result;
}
void PartitionWriterPool::stop()
{
    {
        std::lock_guard<std::mutex> lock(m_impl->mutex);
        m_impl->running = false;
    }
    m_impl->available.notify_all();
    for (auto &thread : m_impl->threads) if (thread.joinable()) thread.join();
    if (m_impl->store) m_impl->store->closeSession();
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    m_impl->queues.clear(); m_impl->results.clear(); m_impl->pending.clear(); m_impl->usage.clear(); m_impl->bytes = 0;
}
} // namespace powercommscada::realtime
