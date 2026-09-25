#include "powercommscada/history/HistoryBatchQueue.h"

#include <QMutexLocker>

#include <algorithm>
#include <utility>

namespace powercommscada::history {

HistoryBatchQueue::HistoryBatchQueue(
    Process process, QObject *parent,
    std::chrono::milliseconds retryInterval,
    std::chrono::milliseconds stopDrainBudget)
    : QObject(parent), m_process(std::move(process))
    , m_stopDrainBudget(std::max(stopDrainBudget, std::chrono::milliseconds(1)))
{
    m_pool.setMaxThreadCount(1);
    m_pool.setExpiryTimeout(-1);
    m_retry.setSingleShot(true);
    m_retry.setInterval(std::max(retryInterval, std::chrono::milliseconds(1)));
    connect(&m_retry, &QTimer::timeout, this, [this] {
        QMutexLocker lock(&m_mutex);
        m_waitingRetry = false;
        if (!m_stopping && !m_running && !m_pending.empty())
            startWorkerLocked();
    });
}

HistoryBatchQueue::~HistoryBatchQueue()
{
    stop();
}

bool HistoryBatchQueue::submit(realtime::PointPartitionBatch batch,
                               QHash<QString, HistoryRecordPolicy> policies)
{
    const qsizetype count = batch.updates.size();
    if (batch.sessionEpoch == 0 || count < 1 || count > 1024
        || batch.identity.projectId.isEmpty() || batch.identity.nodeId.isEmpty()
        || batch.identity.instanceId.isEmpty()
        || batch.identity.configRevision.isEmpty()
        || batch.identity.streamId.isEmpty()) return false;
    QMutexLocker lock(&m_mutex);
    if (m_stopping) return false;
    if (m_pending.size() + (m_inFlightUpdates > 0 ? 1 : 0)
            >= MaximumPendingBatches
        || m_pendingUpdates + m_inFlightUpdates + count > MaximumPendingUpdates) {
        ++m_rejected;
        return false;
    }
    m_pendingUpdates += count;
    m_pending.push_back(Work{std::move(batch), std::move(policies)});
    if (!m_running && !m_waitingRetry) startWorkerLocked();
    return true;
}

void HistoryBatchQueue::startWorkerLocked()
{
    m_running = true;
    m_pool.start([this] { drain(); });
}

void HistoryBatchQueue::drain()
{
    while (true) {
        Work work;
        {
            QMutexLocker lock(&m_mutex);
            if (m_stopping && std::chrono::steady_clock::now() >= m_stopDeadline) {
                m_droppedOnStop += m_pending.size();
                m_pending.clear();
                m_pendingUpdates = 0;
            }
            if (m_pending.empty()) {
                m_running = false;
                return;
            }
            work = std::move(m_pending.front());
            m_pending.pop_front();
            m_inFlightUpdates = work.batch.updates.size();
            m_pendingUpdates -= m_inFlightUpdates;
        }
        const auto result = m_process
            ? m_process(work.batch, work.policies)
            : persistence::DbResult<qsizetype>::failure({
                persistence::DbErrorCode::Unavailable,
                QStringLiteral("历史处理器未装配"),
                QStringLiteral("HISTORY_PROCESSOR_MISSING"), false});
        if (result) {
            QMutexLocker lock(&m_mutex);
            ++m_committedBatches;
            m_committedSamples += result.value();
            m_inFlightUpdates = 0;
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
                m_pendingUpdates = 0;
            } else {
                m_pendingUpdates += work.batch.updates.size();
                m_pending.push_front(std::move(work));
            }
            m_inFlightUpdates = 0;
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

void HistoryBatchQueue::stop()
{
    {
        QMutexLocker lock(&m_mutex);
        if (m_stopping) return;
        m_stopping = true;
        m_stopDeadline = std::chrono::steady_clock::now() + m_stopDrainBudget;
        m_waitingRetry = false;
        if (!m_running && !m_pending.empty()) startWorkerLocked();
    }
    m_retry.stop();
    m_pool.waitForDone();
}

qsizetype HistoryBatchQueue::pendingBatches() const
{
    QMutexLocker lock(&m_mutex);
    return m_pending.size() + (m_inFlightUpdates > 0 ? 1 : 0);
}

qsizetype HistoryBatchQueue::pendingUpdates() const
{
    QMutexLocker lock(&m_mutex);
    return m_pendingUpdates + m_inFlightUpdates;
}

quint64 HistoryBatchQueue::committedBatches() const
{
    QMutexLocker lock(&m_mutex);
    return m_committedBatches;
}

quint64 HistoryBatchQueue::committedSamples() const
{
    QMutexLocker lock(&m_mutex);
    return m_committedSamples;
}

quint64 HistoryBatchQueue::failureCount() const
{
    QMutexLocker lock(&m_mutex);
    return m_failures;
}

quint64 HistoryBatchQueue::rejectedCount() const
{
    QMutexLocker lock(&m_mutex);
    return m_rejected;
}

quint64 HistoryBatchQueue::droppedOnStopCount() const
{
    QMutexLocker lock(&m_mutex);
    return m_droppedOnStop;
}

}  // namespace powercommscada::history
