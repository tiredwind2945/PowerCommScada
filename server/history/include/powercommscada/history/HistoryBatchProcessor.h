#pragma once

#include "powercommscada/history/HistoryRecordSelector.h"
#include "powercommscada/history/IHistorySampleRepository.h"
#include "powercommscada/realtime/PointEvidencePlan.h"

namespace powercommscada::history {

/// 在拥有 Repository 的受限工作线程调用；成功提交整批后才推进选择基线。
/// 不在协议回调中调用，也不据此生成持久 DataAck。
class HistoryBatchProcessor final
{
public:
    explicit HistoryBatchProcessor(IHistorySampleRepository *repository,
                                   qsizetype maximumTrackedPoints = HistoryRecordSelector::MaximumTrackedPoints)
        : m_repository(repository), m_selector(maximumTrackedPoints) {}
    persistence::DbResult<qsizetype> process(
        const realtime::PointPartitionBatch &batch,
        const QHash<QString, HistoryRecordPolicy> &policies);
    persistence::DbResult<qsizetype> process(
        const realtime::PointPartitionBatch &batch,
        const QHash<QString, HistoryRecordPolicy> &policies,
        IHistorySampleRepository *repository);
    void clear() { m_selector.clear(); }
    persistence::DbResult<qsizetype> processEvidence(const realtime::PointEvidencePlan &,
        const QHash<QString, HistoryRecordPolicy> &,IHistorySampleRepository *);
    qsizetype trackedPoints() const { return m_selector.trackedPoints(); }

private:
    IHistorySampleRepository *m_repository = nullptr;
    HistoryRecordSelector m_selector;
};

}  // namespace powercommscada::history
