#pragma once
#include "powercommscada/history/HistoryRecordSelector.h"

namespace powercommscada::app {
// Subscription routing only: retain the complete original batch whenever one
// point participates. The selector still owns policy/value/quality decisions.
inline bool hasRealtimeHistoryInput(const realtime::PointPartitionBatch &batch,
                                   const QHash<QString, history::HistoryRecordPolicy> &policies)
{
    for (const auto &update : batch.updates) {
        const auto policy = policies.constFind(update.point.pointId);
        if (policy != policies.cend() && policy->inputSource == history::HistoryInputSource::Realtime)
            return true;
    }
    return false;
}
}
