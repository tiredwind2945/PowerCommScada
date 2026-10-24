#pragma once
#include "powercommscada/alarm/AlarmRule.h"
#include <QJsonObject>
namespace powercommscada::alarm {
struct AlarmCompositeOperand { AlarmRule rule; QByteArray checkpoint; };
struct AlarmCompositeEvidence {
    QString triggerRuleId;
    QVector<AlarmCompositeOperand> operands;
};
inline constexpr qsizetype MaximumAlarmCompositeEvidenceBytes=40*1024;
QJsonObject encodeAlarmCompositeEvidence(const AlarmCompositeEvidence &);
bool decodeAlarmCompositeEvidence(const QJsonValue &,AlarmCompositeEvidence *);
QJsonObject publicAlarmCompositeEvidence(const AlarmCompositeEvidence &);
AlarmCondition evaluateAlarmCompositeEvidence(const AlarmRule &,const AlarmCompositeEvidence &,
    const realtime::PointPartitionIdentity &,quint64 sequence,realtime::PointState *anchor=nullptr,
    realtime::UtcInstant *received=nullptr);
} // namespace powercommscada::alarm
