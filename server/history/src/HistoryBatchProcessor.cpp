#include "powercommscada/history/HistoryBatchProcessor.h"

#include <utility>

namespace powercommscada::history {

persistence::DbResult<qsizetype> HistoryBatchProcessor::processEvidence(
    const realtime::PointEvidencePlan &plan,const QHash<QString,HistoryRecordPolicy> &policies,IHistorySampleRepository *repository){
    using Result=persistence::DbResult<qsizetype>;
    if(!repository||plan.evidence.changes.isEmpty()||plan.evidence.changes.size()>1024)
        return Result::failure({persistence::DbErrorCode::InvalidData,{},"HISTORY_COVERAGE_INVALID",false});
    HistoryRecordSelector::Pending pending;QVector<HistorySample> records;
    for(const auto &step:plan.steps){
        if(step.baseline||step.samples.updates.isEmpty())continue;
        const auto selection=m_selector.stageBatch(step.samples,policies,pending);
        if(selection.decision!=HistoryRecordDecision::Record&&selection.decision!=HistoryRecordDecision::Skip)
            return Result::failure({selection.decision==HistoryRecordDecision::CapacityExceeded?persistence::DbErrorCode::CapacityExceeded:persistence::DbErrorCode::InvalidData,{},"HISTORY_SELECTION_INVALID",false});
        for(const auto index:selection.recordIndices){const auto &u=step.samples.updates[index];records.append({step.samples.identity,step.samples.sessionEpoch,u.sequence,u.point});}
    }
    if(!records.isEmpty()){const auto result=repository->appendBatch(records);if(!result)return Result::failure(result.error());}
    m_selector.apply(std::move(pending));return Result::success(records.size());
}

persistence::DbResult<qsizetype> HistoryBatchProcessor::process(
    const realtime::PointPartitionBatch &batch,
    const QHash<QString, HistoryRecordPolicy> &policies)
{
    return process(batch, policies, m_repository);
}

persistence::DbResult<qsizetype> HistoryBatchProcessor::process(
    const realtime::PointPartitionBatch &batch,
    const QHash<QString, HistoryRecordPolicy> &policies,
    IHistorySampleRepository *repository)
{
    using Result = persistence::DbResult<qsizetype>;
    if (!repository)
        return Result::failure({persistence::DbErrorCode::Unavailable,
            QStringLiteral("历史样本仓储未装配"),
            QStringLiteral("HISTORY_REPOSITORY_MISSING"), false});
    // Only copy states touched by this batch; install after durable append.
    HistoryRecordSelector::Pending pending;
    const auto selection = m_selector.stageBatch(batch, policies, pending);
    if (selection.decision != HistoryRecordDecision::Record
        && selection.decision != HistoryRecordDecision::Skip)
        return Result::failure({
            selection.decision == HistoryRecordDecision::CapacityExceeded
                ? persistence::DbErrorCode::CapacityExceeded
                : persistence::DbErrorCode::InvalidData,
            QStringLiteral("历史样本批次或策略无效"),
            QStringLiteral("HISTORY_SELECTION_INVALID"), false});
    QVector<HistorySample> records;
    records.reserve(selection.recordIndices.size());
    for (const qsizetype index : selection.recordIndices) {
        const auto &update = batch.updates.at(index);
        records.push_back(HistorySample{
            batch.identity, batch.sessionEpoch, update.sequence, update.point});
    }
    if (!records.isEmpty()) {
        const auto saved = repository->appendBatch(records);
        if (!saved) return Result::failure(saved.error());
    }
    m_selector.apply(std::move(pending));
    return Result::success(records.size());
}

}  // namespace powercommscada::history
