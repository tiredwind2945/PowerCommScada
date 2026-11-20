#pragma once
#include "powercommscada/alarm/AlarmRule.h"
#include <QJsonObject>

namespace powercommscada::alarm {
bool validateAlarmCoverageEvidence(const AlarmRule &, const QJsonObject &);
QJsonObject alarmCoverageEvidence(const realtime::PointPartitionSnapshot &, QStringList unavailablePoints);
QJsonObject alarmCoverageEvidence(const realtime::PointPartitionView &, QStringList unavailablePoints);
} // namespace powercommscada::alarm
