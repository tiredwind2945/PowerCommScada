#include "powercommscada/realtime/GlobalPartitionWriterPool.h"

#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <variant>
#include <vector>

namespace powercommscada::realtime {
namespace {
using Clock = std::chrono::steady_clock;
using Payload = std::variant<PointPartitionSnapshot, PointPartitionBatch, PartitionSynchronizationProof>;
// Published identifiers cannot contain NUL. Length-prefixing also makes this
// safe if that policy is ever widened.
QString part(const QString &s) { return QString::number(s.size()) + ':' + s; }
QString nodeKey(QStringView node) { return part(node.toString()); }
QString routeKey(const PartitionWriterRoute &r) { return part(r.projectId) + nodeKey(r.nodeId) + part(r.revisionId); }
QString partitionKey(const PartitionWriterRoute &r, const QString &partition) { return routeKey(r) + part(partition); }
qsizetype textBytes(const QString &s) { return s.size() * qsizetype(sizeof(QChar)); }
qsizetype pointBytes(const PointState &p)
{
    qsizetype n = sizeof(PointState) + 128 + textBytes(p.pointId) + textBytes(p.bindingId) + textBytes(p.channelId);
    if (const auto *s = std::get_if<QString>(&p.value)) n += textBytes(*s);
    if (const auto *e = std::get_if<EnumerationValue>(&p.value)) n += textBytes(e->code);
    if (p.quality.raw) n += textBytes(p.quality.raw->protocol);
    return n;
}
qsizetype charge(const Payload &payload)
{
    qsizetype n = 1024;
    std::visit([&](const auto &v) {
        using T = std::decay_t<decltype(v)>;
        if constexpr (std::is_same_v<T, PartitionSynchronizationProof>) {
            n += textBytes(v.streamId) + textBytes(v.snapshotId);
        } else if constexpr (std::is_same_v<T, PointPartitionSnapshot>) {
            n += textBytes(v.identity.projectId) + textBytes(v.identity.nodeId) + textBytes(v.identity.instanceId)
                + textBytes(v.identity.configRevision) + textBytes(v.identity.streamId);
            n += textBytes(v.snapshotId);
            for (auto i = v.points.cbegin(); i != v.points.cend(); ++i)
                n += textBytes(i.key()) + pointBytes(i.value());
            for (auto i = v.sourceGenerations.cbegin(); i != v.sourceGenerations.cend(); ++i) n += 128 + textBytes(i.key());
        } else {
            n += textBytes(v.identity.projectId) + textBytes(v.identity.nodeId) + textBytes(v.identity.instanceId)
                + textBytes(v.identity.configRevision) + textBytes(v.identity.streamId);
            for (const auto &u : v.updates) n += sizeof(u.sequence) + pointBytes(u.point);
        }
    }, payload);
    return n;
}
bool sameCursor(const RuntimePartitionCursor &a, const RuntimePartitionCursor &b)
{
    return a.partitionId == b.partitionId && a.planSha256 == b.planSha256
        && a.sessionEpoch == b.sessionEpoch && a.incarnation == b.incarnation;
}
}

bool GlobalPartitionWriterBudget::valid() const
{
    return perNode.valid() && globalTasks >= perNode.nodeTasks && globalTasks <= 16384
        && globalBytes >= perNode.nodeBytes && globalBytes <= qsizetype(1024) * 1024 * 1024
        && routeSlots >= 1 && routeSlots <= 4096;
}
struct GlobalPartitionWriterPool::Impl {
    struct Route { quint64 version = 0; std::shared_ptr<PartitionedPointStore> store; };
    struct Usage { qsizetype tasks = 0, bytes = 0; quint64 rejected = 0; };
    struct Task {
        PartitionWriterRoute route;
        std::shared_ptr<PartitionedPointStore> store;
        quint64 ticket;
        RuntimePartitionCursor cursor;
        Payload payload;
        qsizetype bytes;
        Clock::time_point submitted;
    };
    struct Done { GlobalPartitionWriteResult result; qsizetype bytes; Clock::time_point submitted; };
    struct Pending { QString node; Clock::time_point submitted; };
    GlobalPartitionWriterBudget budget;
    mutable std::mutex mutex;
    std::condition_variable available;
    std::vector<std::deque<Task>> queues;
    std::vector<std::thread> threads;
    std::deque<Done> results;
    QHash<QString, Route> routes;
    QHash<QString, Usage> partitions, nodes;
    QHash<quint64, Pending> pending;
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
            const auto active = routes.value(routeKey(task.route));
            const bool current = active.store == task.store && active.version == task.route.version;
            lock.unlock();
            GlobalPartitionWriteResult result{task.route, {task.ticket, task.cursor, false, {}}};
            if (!current) result.write.error = QStringLiteral("PARTITION_ROUTE_CHANGED");
            else if (auto *snapshot = std::get_if<PointPartitionSnapshot>(&task.payload))
                result.write.applied = task.store->installSnapshot(task.cursor, std::move(*snapshot), &result.write.error);
            else if (auto *batch = std::get_if<PointPartitionBatch>(&task.payload))
                result.write.applied = task.store->apply(task.cursor, std::move(*batch), &result.write.error);
            else result.write.applied = task.store->completeSynchronization(task.cursor, std::get<PartitionSynchronizationProof>(task.payload), &result.write.error);
            lock.lock();
            results.push_back({std::move(result), task.bytes, task.submitted});
        }
    }
    std::optional<quint64> submit(const PartitionWriterRoute &route, RuntimePartitionCursor cursor,
                                  Payload payload, bool shapeValid)
    {
        std::unique_lock<std::mutex> lock(mutex);
        const auto r = routes.value(routeKey(route));
        if (!running || !r.store || !route.version || route.version != r.version) return std::nullopt;
        const auto trusted = r.store->cursor(cursor.partitionId);
        if (!trusted || !sameCursor(*trusted, cursor)) return std::nullopt;
        const auto amount = shapeValid ? charge(payload) : 0;
        const auto nk = nodeKey(route.nodeId), pk = partitionKey(route, cursor.partitionId);
        const auto pu = partitions.value(pk), nu = nodes.value(nk);
        const auto &b = budget.perNode;
        if (!shapeValid || !nextTicket || pu.tasks >= b.partitionTasks || nu.tasks >= b.nodeTasks
            || pending.size() >= budget.globalTasks || amount > b.partitionBytes - pu.bytes
            || amount > b.nodeBytes - nu.bytes || amount > budget.globalBytes - bytes) {
            ++rejected; ++nodes[nk].rejected;
            // Only the currently registered route can be invalidated by a rejection.
            r.store->resynchronize(cursor);
            return std::nullopt;
        }
        const auto ticket = nextTicket++;
        const auto now = Clock::now();
        auto &p = partitions[pk]; ++p.tasks; p.bytes += amount;
        auto &n = nodes[nk]; ++n.tasks; n.bytes += amount;
        pending.insert(ticket, {nk, now}); bytes += amount;
        const auto owner = qHash(pk, 0) % queues.size();
        queues[owner].push_back({route, r.store, ticket, std::move(cursor), std::move(payload), amount, now});
        lock.unlock(); available.notify_all(); return ticket;
    }
};

GlobalPartitionWriterPool::GlobalPartitionWriterPool(GlobalPartitionWriterBudget budget)
    : m_impl(std::make_unique<Impl>())
{
    m_impl->budget = budget;
    if (!budget.valid()) return;
    m_impl->queues.resize(size_t(budget.perNode.workers)); m_impl->running = true;
    for (int i = 0; i < budget.perNode.workers; ++i) m_impl->threads.emplace_back([this, i] { m_impl->run(i); });
}
GlobalPartitionWriterPool::~GlobalPartitionWriterPool() { stop(); }
bool GlobalPartitionWriterPool::valid() const { std::lock_guard<std::mutex> lock(m_impl->mutex); return m_impl->running; }
bool GlobalPartitionWriterPool::installRoute(PartitionWriterRoute route, std::shared_ptr<PartitionedPointStore> store)
{
    if (!store || !store->valid() || !route.version || route.projectId != store->projectId()
        || route.revisionId != store->revisionId() || route.nodeId != store->nodeId()) return false;
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    if (!m_impl->running) return false;
    const auto key = routeKey(route);
    auto it = m_impl->routes.find(key);
    if (it == m_impl->routes.end()) {
        if (m_impl->routes.size() >= m_impl->budget.routeSlots) return false;
        m_impl->routes.insert(key, {route.version, std::move(store)}); return true;
    }
    if (route.version <= it->version || it->store == store) return false;
    // Fence an already running write before making the new route visible.
    if (it->store) it->store->closeSession();
    *it = {route.version, std::move(store)}; return true;
}
bool GlobalPartitionWriterPool::removeRoute(const PartitionWriterRoute &route)
{
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    auto it = m_impl->routes.find(routeKey(route));
    if (!m_impl->running || it == m_impl->routes.end() || !it->store || it->version != route.version) return false;
    it->store->closeSession(); it->store.reset(); return true;
}
std::optional<quint64> GlobalPartitionWriterPool::submitSnapshot(const PartitionWriterRoute &route, RuntimePartitionCursor cursor,
                                                                 PointPartitionSnapshot snapshot)
{
    const bool shape = snapshot.points.size() <= PointPartitionStore::MaximumPoints
        && snapshot.sourceGenerations.size() <= PointPartitionStore::MaximumSourceBindings;
    return m_impl->submit(route, std::move(cursor), std::move(snapshot), shape);
}
std::optional<quint64> GlobalPartitionWriterPool::submitBatch(const PartitionWriterRoute &route, RuntimePartitionCursor cursor,
                                                              PointPartitionBatch batch)
{
    const bool shape = !batch.updates.isEmpty() && batch.updates.size() <= 1024;
    return m_impl->submit(route, std::move(cursor), std::move(batch), shape);
}
std::optional<quint64> GlobalPartitionWriterPool::submitSynchronizationProof(const PartitionWriterRoute &route,
    RuntimePartitionCursor cursor, PartitionSynchronizationProof proof)
{
    const bool shape = !proof.streamId.isEmpty() && proof.streamId.size() <= 64
        && !proof.snapshotId.isEmpty() && proof.snapshotId.size() <= 64 && proof.nextSequence;
    return m_impl->submit(route, std::move(cursor), std::move(proof), shape);
}
QVector<GlobalPartitionWriteResult> GlobalPartitionWriterPool::takeResults(qsizetype maximum)
{
    QVector<GlobalPartitionWriteResult> out;
    if (maximum < 1 || maximum > 512) return out;
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    while (!m_impl->results.empty() && out.size() < maximum) {
        auto done = std::move(m_impl->results.front()); m_impl->results.pop_front();
        const auto nk = nodeKey(done.result.route.nodeId);
        const auto pk = partitionKey(done.result.route, done.result.write.cursor.partitionId);
        auto pi = m_impl->partitions.find(pk); --pi->tasks; pi->bytes -= done.bytes;
        if (!pi->tasks) m_impl->partitions.erase(pi);
        auto ni = m_impl->nodes.find(nk); --ni->tasks; ni->bytes -= done.bytes;
        m_impl->bytes -= done.bytes; m_impl->pending.remove(done.result.write.ticket);
        out.append(std::move(done.result));
    }
    return out;
}
PartitionWriterStatus GlobalPartitionWriterPool::status() const
{
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    PartitionWriterStatus out{m_impl->pending.size(), m_impl->bytes, qsizetype(m_impl->results.size()), m_impl->rejected, 0};
    const auto now = Clock::now();
    for (const auto &item : m_impl->pending)
        out.oldestMilliseconds = std::max(out.oldestMilliseconds, qint64(std::chrono::duration_cast<std::chrono::milliseconds>(now - item.submitted).count()));
    return out;
}
PartitionWriterStatus GlobalPartitionWriterPool::nodeStatus(QStringView nodeId) const
{
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    const auto key = nodeKey(nodeId);
    const auto usage = m_impl->nodes.value(key);
    PartitionWriterStatus out{usage.tasks, usage.bytes, 0, usage.rejected, 0};
    const auto now = Clock::now();
    for (const auto &item : m_impl->pending) if (item.node == key)
        out.oldestMilliseconds = std::max(out.oldestMilliseconds, qint64(std::chrono::duration_cast<std::chrono::milliseconds>(now - item.submitted).count()));
    for (const auto &done : m_impl->results)
        if (nodeKey(done.result.route.nodeId) == key) ++out.completed;
    return out;
}
void GlobalPartitionWriterPool::stop()
{
    {
        std::lock_guard<std::mutex> lock(m_impl->mutex); m_impl->running = false;
    }
    m_impl->available.notify_all();
    for (auto &thread : m_impl->threads) if (thread.joinable()) thread.join();
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    for (auto &route : m_impl->routes) if (route.store) route.store->closeSession();
    m_impl->queues.clear(); m_impl->results.clear(); m_impl->pending.clear(); m_impl->routes.clear();
    m_impl->partitions.clear(); m_impl->nodes.clear(); m_impl->bytes = 0;
}
} // namespace powercommscada::realtime
