#include "powercommscada/history/HistoryBatchQueue.h"

#include <QMutexLocker>

#include <algorithm>
#include <utility>
#include <limits>

namespace powercommscada::history {

HistoryBatchQueue::HistoryBatchQueue(
    Process process, QObject *parent,
    std::chrono::milliseconds retryInterval,
    std::chrono::milliseconds stopDrainBudget,CoverageProcess coverage)
    : QObject(parent), m_process(std::move(process)),m_coverage(std::move(coverage))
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
                               QHash<QString, HistoryRecordPolicy> policies,std::shared_ptr<realtime::EvidenceCommit> commit)
{
    const qsizetype count = batch.updates.size();
    if (batch.sessionEpoch == 0 || count < 1 || count > 1024
        || batch.identity.projectId.isEmpty() || batch.identity.nodeId.isEmpty()
        || batch.identity.instanceId.isEmpty()
        || batch.identity.configRevision.isEmpty()
        || batch.identity.streamId.isEmpty()) return false;
    QMutexLocker lock(&m_mutex);
    if (m_stopping) return false;
    // Append every observation in order; never replace intermediate transitions.
    // Small protocol frames share one bounded transaction only within an identical
    // stream/session/revision/policy and a contiguous sequence range.
    if (!m_pending.empty() && !m_pending.back().evidence
        && m_pendingUpdates + m_inFlightUpdates + count <= MaximumPendingUpdates) {
        auto &tail = m_pending.back();
        const auto &a = tail.batch.identity;
        const auto &b = batch.identity;
        const auto last = tail.batch.updates.last().sequence;
        bool contiguous = last != std::numeric_limits<quint64>::max()
            && batch.updates.first().sequence == last + 1;
        for (qsizetype i = 1; contiguous && i < count; ++i)
            contiguous = batch.updates[i - 1].sequence != std::numeric_limits<quint64>::max()
                && batch.updates[i].sequence == batch.updates[i - 1].sequence + 1;
        if (contiguous && tail.batch.updates.size() + count <= 1024
            && a.projectId == b.projectId && a.nodeId == b.nodeId
            && a.instanceId == b.instanceId && a.configRevision == b.configRevision
            && a.streamId == b.streamId && tail.batch.sessionEpoch == batch.sessionEpoch
            && tail.policies == policies && tail.commit == commit) {
            tail.batch.updates += batch.updates;
            ++tail.sourceBatches;
            m_pendingUpdates += count;
            return true;
        }
    }
    if (m_pending.size() + (m_inFlightUpdates > 0 ? 1 : 0)
            >= MaximumPendingBatches
        || m_pendingUpdates + m_inFlightUpdates + count > MaximumPendingUpdates) {
        ++m_rejected;
        return false;
    }
    m_pendingUpdates += count;
    m_pending.push_back(Work{std::move(batch), std::move(policies),1,std::move(commit)});
    if (!m_running && !m_waitingRetry) startWorkerLocked();
    return true;
}

void HistoryBatchQueue::startWorkerLocked()
{
    m_running = true;
    m_pool.start([this] { drain(); });
}

bool HistoryBatchQueue::submitEvidence(std::shared_ptr<const realtime::PointEvidencePlan> plan,
    QHash<QString,HistoryRecordPolicy> policies,std::shared_ptr<realtime::EvidenceCommit> commit){
    if(!plan||!commit||!m_coverage||plan->evidence.changes.isEmpty()||plan->evidence.changes.size()>1024)return false;
    QMutexLocker lock(&m_mutex);if(m_stopping)return false;
    const auto count=plan->evidence.changes.size();
    if(m_pending.size()+(m_inFlightUpdates>0?1:0)>=MaximumPendingBatches||m_pendingUpdates+m_inFlightUpdates+count>MaximumPendingUpdates){++m_rejected;return false;}
    Work work;work.policies=std::move(policies);work.commit=std::move(commit);work.evidence=std::move(plan);
    m_pendingUpdates+=count;m_pending.push_back(std::move(work));if(!m_running&&!m_waitingRetry)startWorkerLocked();return true;
}

void HistoryBatchQueue::drain()
{
    while (true) {
        Work work;
        {
            QMutexLocker lock(&m_mutex);
            if (m_stopping && std::chrono::steady_clock::now() >= m_stopDeadline) {
                for (const auto &pending : m_pending) m_droppedOnStop += pending.sourceBatches;
                m_pending.clear();
                m_pendingUpdates = 0;
            }
            if (m_pending.empty()) {
                m_running = false;
                return;
            }
            work = std::move(m_pending.front());
            m_pending.pop_front();
            m_inFlightUpdates = work.count();
            m_pendingUpdates -= m_inFlightUpdates;
        }
        if(work.commit&&!work.commit->wait()){
            QMutexLocker lock(&m_mutex);m_inFlightUpdates=0;m_rejected+=work.sourceBatches;continue;
        }
        const auto result = [&]() -> persistence::DbResult<qsizetype> {
            try {
                if(work.evidence&&m_coverage)return m_coverage(*work.evidence,work.policies);
                if (m_process) return m_process(work.batch, work.policies);
                return persistence::DbResult<qsizetype>::failure({
                    persistence::DbErrorCode::Unavailable,
                    QStringLiteral("历史处理器未装配"),
                    QStringLiteral("HISTORY_PROCESSOR_MISSING"), false});
            } catch (...) {
                // Do not expose exception contents. The transaction may have an
                // unknown outcome, so retain the exact work and retry in order.
                return persistence::DbResult<qsizetype>::failure({
                    persistence::DbErrorCode::Unavailable,
                    QStringLiteral("历史处理失败，等待重试"),
                    QStringLiteral("HISTORY_PROCESSOR_EXCEPTION"), true});
            }
        }();
        if (result) {
            QMutexLocker lock(&m_mutex);
            m_committedBatches += work.sourceBatches;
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
                m_droppedOnStop += work.sourceBatches;
                for (const auto &pending : m_pending) m_droppedOnStop += pending.sourceBatches;
                m_pending.clear();
                m_pendingUpdates = 0;
            } else {
                m_pendingUpdates += work.count();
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

bool HistoryBatchQueue::pointAckPressure(bool held) const
{
    // Charge the transaction in progress until it succeeds. The high water
    // mark leaves room for two more 1024-update frames from concurrent peers.
    QMutexLocker lock(&m_mutex);
    const auto busy = [held](qsizetype used, qsizetype limit) {
        return held ? used > limit / 2 : used >= 3 * limit / 4;
    };
    return m_stopping
        || busy(qsizetype(m_pending.size()) + (m_inFlightUpdates > 0), MaximumPendingBatches)
        || busy(m_pendingUpdates + m_inFlightUpdates, MaximumPendingUpdates);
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
