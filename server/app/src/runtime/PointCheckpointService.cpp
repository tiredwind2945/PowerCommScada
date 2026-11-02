#include "powercommscada/app/PointCheckpointService.h"

#include <QMutexLocker>

#include <algorithm>

namespace powercommscada::app {

PointCheckpointService::PointCheckpointService(
    Persist persist, QObject *parent, std::chrono::milliseconds stopDrainBudget,
    std::chrono::milliseconds minimumWriteInterval)
    : QObject(parent), m_persist(std::move(persist))
    , m_stopDrainBudget(std::max(stopDrainBudget, std::chrono::milliseconds(1)))
    , m_minimumWriteInterval(std::max(minimumWriteInterval, std::chrono::milliseconds(0)))
{
    m_pool.setMaxThreadCount(1);
    m_pool.setExpiryTimeout(-1);
    m_retry.setSingleShot(true);
    m_retry.setInterval(5000);
    connect(&m_retry, &QTimer::timeout, this, [this] {
        QMutexLocker lock(&m_mutex);
        m_waitingRetry = false;
        if (!m_stopping && !m_running && !m_pending.isEmpty())
            startWorkerLocked();
    });
}

PointCheckpointService::~PointCheckpointService()
{
    stop();
}

bool PointCheckpointService::submit(
    realtime::PointPartitionView snapshot)
{
    if (!snapshot || snapshot.availability() != realtime::PartitionAvailability::Current)
        return false;
    const QString key = snapshot.identity().projectId + QChar{0x1f}
        + snapshot.identity().nodeId;
    QMutexLocker lock(&m_mutex);
    if (m_stopping) return false;
    if (m_pending.contains(key)) {
        m_pending.insert(key, std::move(snapshot));
        ++m_coalesced;
    } else {
        const qsizetype reserved = !m_inFlightKey.isEmpty()
            && !m_pending.contains(m_inFlightKey) ? 1 : 0;
        if (m_pending.size() + reserved >= MaximumPendingStreams) {
            ++m_rejected;
            return false;
        }
        m_pending.insert(key, std::move(snapshot));
    }
    if (!m_running && !m_waitingRetry) startWorkerLocked();
    m_available.wakeOne();
    return true;
}

void PointCheckpointService::startWorkerLocked()
{
    m_running = true;
    m_pool.start([this] { drain(); });
}

void PointCheckpointService::drain()
{
    // Only coalescible restart-cache snapshots are paced. Event/history/alarm
    // pipelines never enter this queue, and stopping drains the latest view.
    QHash<QString, std::chrono::steady_clock::time_point> nextWrites;
    while (true) {
        QString key;
        realtime::PointPartitionView snapshot;
        {
            QMutexLocker lock(&m_mutex);
            if (m_stopping && std::chrono::steady_clock::now() >= m_stopDeadline) {
                m_droppedOnStop += m_pending.size();
                m_pending.clear();
            }
            if (m_pending.isEmpty()) {
                if (m_stopping) { m_running = false; return; }
                m_available.wait(&m_mutex);
                continue;
            }
            auto it = m_pending.begin();
            const auto now = std::chrono::steady_clock::now();
            for (auto recent = nextWrites.begin(); recent != nextWrites.end();)
                if (recent.value() <= now) recent = nextWrites.erase(recent); else ++recent;
            if (!m_stopping && m_minimumWriteInterval.count() > 0) {
                auto ready = m_pending.end();
                auto earliest = std::chrono::steady_clock::time_point::max();
                for (auto candidate = m_pending.begin(); candidate != m_pending.end(); ++candidate) {
                    const auto due = nextWrites.value(candidate.key());
                    if (due <= now) { ready = candidate; break; }
                    earliest = std::min(earliest, due);
                }
                if (ready == m_pending.end()) {
                    const auto delay = std::chrono::duration_cast<std::chrono::milliseconds>(earliest - now).count() + 1;
                    m_available.wait(&m_mutex, static_cast<unsigned long>(delay));
                    continue;
                }
                it = ready;
            }
            key = it.key();
            snapshot = it.value();
            m_pending.erase(it);
            m_inFlightKey = key;
        }
        realtime::PointCheckpoint checkpoint;
        const auto materialized = snapshot.materializeSnapshot();
        const bool encoded = materialized && realtime::makePointCheckpoint(*materialized, &checkpoint);
        const bool persisted = encoded && m_persist && m_persist(checkpoint);
        if (persisted) {
            QMutexLocker lock(&m_mutex);
            ++m_saved;
            if (m_minimumWriteInterval.count() > 0) {
                // Bound recent-stream bookkeeping independently of churn in
                // the already bounded pending/in-flight stream set.
                if (nextWrites.size() >= MaximumPendingStreams && !nextWrites.contains(key)) {
                    auto oldest = nextWrites.begin();
                    for (auto it = nextWrites.begin(); it != nextWrites.end(); ++it)
                        if (it.value() < oldest.value()) oldest = it;
                    nextWrites.erase(oldest);
                }
                nextWrites.insert(key, std::chrono::steady_clock::now() + m_minimumWriteInterval);
            }
            m_inFlightKey.clear();
            continue;
        }
        bool stopping = false;
        {
            QMutexLocker lock(&m_mutex);
            ++m_failures;
            stopping = m_stopping;
            if (stopping) {
                m_droppedOnStop += 1 + m_pending.size();
                m_pending.clear();
            } else if (!m_pending.contains(key)) {
                m_pending.insert(key, std::move(snapshot));
            }
            m_inFlightKey.clear();
            m_running = false;
            m_waitingRetry = !stopping;
        }
        if (stopping) return;
        QMetaObject::invokeMethod(this, [this] {
            QMutexLocker lock(&m_mutex);
            if (!m_stopping && m_waitingRetry) m_retry.start();
        }, Qt::QueuedConnection);
        return;
    }
}

void PointCheckpointService::stop()
{
    {
        QMutexLocker lock(&m_mutex);
        if (m_stopping) return;
        m_stopping = true;
        m_stopDeadline = std::chrono::steady_clock::now() + m_stopDrainBudget;
        m_waitingRetry = false;
        if (!m_running && !m_pending.isEmpty()) startWorkerLocked();
        m_available.wakeAll();
    }
    m_retry.stop();
    m_pool.waitForDone();
}

qsizetype PointCheckpointService::pendingStreams() const
{
    QMutexLocker lock(&m_mutex);
    return m_pending.size() + (!m_inFlightKey.isEmpty()
        && !m_pending.contains(m_inFlightKey) ? 1 : 0);
}

quint64 PointCheckpointService::savedCount() const
{
    QMutexLocker lock(&m_mutex);
    return m_saved;
}

quint64 PointCheckpointService::failureCount() const
{
    QMutexLocker lock(&m_mutex);
    return m_failures;
}

quint64 PointCheckpointService::rejectedCount() const
{
    QMutexLocker lock(&m_mutex);
    return m_rejected;
}

quint64 PointCheckpointService::coalescedCount() const
{
    QMutexLocker lock(&m_mutex);
    return m_coalesced;
}

quint64 PointCheckpointService::droppedOnStopCount() const
{
    QMutexLocker lock(&m_mutex);
    return m_droppedOnStop;
}

}  // namespace powercommscada::app
