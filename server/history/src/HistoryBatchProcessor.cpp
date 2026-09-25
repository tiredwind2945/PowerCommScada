#include "powercommscada/history/HistoryBatchProcessor.h"

#include <utility>

namespace powercommscada::history {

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
    HistoryRecordSelector candidate;
    const auto selection = m_selector.prepareBatch(batch, policies, &candidate);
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
    m_selector = std::move(candidate);
    return Result::success(records.size());
}

}  // namespace powercommscada::history
