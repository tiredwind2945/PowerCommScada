#pragma once

#include "powercommscada/alarm/AlarmRuntimeRecord.h"

#include <QVector>

#include <optional>

namespace powercommscada::alarm {

inline constexpr qsizetype MaximumAlarmHistoryScanRows = 256;
inline constexpr qsizetype MaximumAlarmHistoryInputBytes = 8 * 1024 * 1024;
inline constexpr qsizetype MaximumAlarmHistoryReportBytes = 4 * 1024 * 1024;
inline constexpr qsizetype MaximumAlarmHistoryPageRows = 100;
inline constexpr qint64 MaximumAlarmHistoryWindowSeconds = 31 * 86400;

enum class AlarmHistoryTimeBasis { Processed, Received };

struct AlarmTransitionQuery
{
    QString projectId, pointId;
    // Empty values mean all retained revisions/rules of the requested point.
    QString configRevision, ruleId;
    realtime::UtcInstant from, through;
    AlarmHistoryTimeBasis timeBasis = AlarmHistoryTimeBasis::Processed;
    std::optional<AlarmTransitionKind> kind;
    quint64 afterOrdinal = 0;
    qsizetype limit = MaximumAlarmHistoryPageRows;
};

struct AlarmTransitionPage
{
    QVector<AlarmTransitionRecord> records;
    // Counts and continuation describe only scanned candidates of this point.
    qsizetype scannedCount = 0;
    quint64 scannedThroughOrdinal = 0;
    std::optional<quint64> nextAfterOrdinal;
};

inline constexpr qsizetype MaximumAlarmExportPages = 64;
inline constexpr qsizetype MaximumAlarmExportBytes = 16 * 1024 * 1024;
struct AlarmTransitionSnapshot
{
    QVector<AlarmTransitionPage> pages;
};
QJsonObject encodeAlarmTransitionSnapshotJson(const AlarmTransitionQuery &query,
                                             const AlarmTransitionSnapshot &snapshot);

bool validateAlarmTransitionQuery(const AlarmTransitionQuery &query);
bool matchesAlarmTransitionQuery(const AlarmTransitionQuery &query,
                                 const AlarmTransitionRecord &record);
// This validates the returned records' input-byte lower bound. The repository
// must also enforce the budget for scanned candidates omitted by the filters.
bool validateAlarmTransitionPage(const AlarmTransitionQuery &query,
                                const AlarmTransitionPage &page);
QJsonObject encodeAlarmTransitionHistoryJson(const AlarmTransitionQuery &query,
                                           const AlarmTransitionPage &page);

} // namespace powercommscada::alarm
