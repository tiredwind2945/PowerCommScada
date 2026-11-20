#pragma once

#include "powercommscada/alarm/AlarmRule.h"
#include "powercommscada/integration/forward/AlarmRecoveryAnchor.h"
#include "powercommscada/realtime/PointPartitionCheckpointCodec.h"
#include <QByteArrayView>

namespace powercommscada::alarm {
inline constexpr qsizetype MaximumAlarmAnchorSnapshotBytes = 8 * 1024 * 1024;
inline constexpr qsizetype MaximumAlarmAnchorDecodedSnapshotBytes = realtime::PointPartitionCheckpointCodec::MaximumBytes;
inline constexpr qsizetype MaximumAlarmAnchorRecordBytes = 64 * 1024 * 1024;
inline constexpr qsizetype MaximumAlarmAnchorRules = MaximumConfiguredAlarmRules;
struct AlarmRecoveryAnchorRecord {
    quint64 ordinal = 0;
    integration::forward_::AlarmRecoveryAnchor anchor;
    realtime::PointPartitionSnapshot snapshot;
    QVector<AlarmRule> rules;
};
enum class AlarmAnchorInputStatus { Pending, Covered, Gap };
struct AlarmRecoveryAnchorView {
    quint64 ordinal = 0;
    integration::forward_::AlarmRecoveryAnchor anchor;
    realtime::PointState point;
    QVector<AlarmRule> pointRules;
    quint64 receivedNextSequence = 1;
    quint64 consumerNextSequence = 1;
    AlarmAnchorInputStatus inputStatus = AlarmAnchorInputStatus::Pending;
};
// Archive validation accepts a stale snapshot. append additionally requires a
// current authenticated boundary; decoding can never restore current validity.
bool validateAlarmRecoveryAnchorRecord(const AlarmRecoveryAnchorRecord &);
QByteArray encodeAlarmRecoveryAnchorRecord(const AlarmRecoveryAnchorRecord &);
bool decodeAlarmRecoveryAnchorRecord(QByteArrayView, AlarmRecoveryAnchorRecord *);
bool validateAlarmRecoveryAnchorView(const AlarmRecoveryAnchorView &);
QJsonObject encodeAlarmRecoveryAnchorViewJson(const AlarmRecoveryAnchorView &);
// Indexed point evidence uses the same bounded binary point codec as snapshots.
QByteArray encodeAlarmAnchorPoint(const integration::forward_::AlarmRecoveryAnchor &,
    const realtime::PointState &);
bool decodeAlarmAnchorPoint(const integration::forward_::AlarmRecoveryAnchor &,
    QByteArrayView, realtime::PointState *);
} // namespace powercommscada::alarm
