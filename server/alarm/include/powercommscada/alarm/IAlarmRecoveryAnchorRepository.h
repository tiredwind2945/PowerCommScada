#pragma once
#include "powercommscada/alarm/AlarmRecoveryAnchorRecord.h"
#include "powercommscada/alarm/AlarmRecoveryCheckpointRecord.h"
#include "powercommscada/persistence/DbContracts.h"
#include <QJsonArray>
#include <optional>
namespace powercommscada::alarm {
class IAlarmRecoveryAnchorRepository {
public:
    virtual ~IAlarmRecoveryAnchorRepository() = default;
    virtual persistence::DbResult<AlarmRecoveryAnchorRecord> append(const AlarmRecoveryAnchorRecord &) = 0;
    virtual persistence::DbResult<AlarmRecoveryAnchorRecord> appendWithCheckpoints(
        const AlarmRecoveryAnchorRecord &,const QVector<AlarmRuntimeRecord> &,realtime::UtcInstant) {
        return persistence::DbResult<AlarmRecoveryAnchorRecord>::failure(
            {persistence::DbErrorCode::Unavailable,QStringLiteral("归档告警检查点仓储未配置"),
             QStringLiteral("ALARM_RECOVERY_CHECKPOINT_UNAVAILABLE"),true});
    }
    virtual persistence::DbResult<QVector<AlarmRecoveryCheckpointRecord>> checkpoints(
        QStringView,QStringView,quint64) {
        return persistence::DbResult<QVector<AlarmRecoveryCheckpointRecord>>::failure(
            {persistence::DbErrorCode::Unavailable,QStringLiteral("归档告警检查点仓储未配置"),
             QStringLiteral("ALARM_RECOVERY_CHECKPOINT_UNAVAILABLE"),true});
    }
    virtual persistence::DbResult<QVector<AlarmRecoveryAnchorView>> query(
        QStringView projectId, QStringView pointId, qsizetype limit, quint64 afterOrdinal = 0) = 0;
    virtual persistence::DbResult<std::optional<AlarmRecoveryAnchorView>> find(
        QStringView, QStringView, quint64) {
        return persistence::DbResult<std::optional<AlarmRecoveryAnchorView>>::failure(
            {persistence::DbErrorCode::Unavailable, QStringLiteral("恢复边界核对仓储未配置"),
             QStringLiteral("ALARM_ANCHOR_REPLAY_UNAVAILABLE"), true});
    }
    // Exact archived evidence is rechecked by the adapter. This private input
    // range never advances the shared consumer or grants current availability.
    virtual persistence::DbResult<QJsonArray> replayInputs(
        const AlarmRecoveryAnchorView &, const AlarmRecoveryAnchorView &) {
        return persistence::DbResult<QJsonArray>::failure(
            {persistence::DbErrorCode::Unavailable, QStringLiteral("恢复边界核对仓储未配置"),
             QStringLiteral("ALARM_ANCHOR_REPLAY_UNAVAILABLE"), true});
    }
};
} // namespace powercommscada::alarm
