#pragma once
#include "powercommscada/alarm/AlarmEventRecovery.h"
#include "powercommscada/alarm/AlarmRuleRecord.h"
#include <QSqlQuery>
namespace powercommscada::persistence::mysql {
inline DbResult<alarm::AlarmRecoveryStoredRecord> readAlarmRecoveryRecord(QSqlQuery &q) {
    alarm::AlarmRecoveryStoredRecord stored;
    bool ordinalOk = false, sequenceOk = false;
    stored.ordinal = q.value(0).toString().toULongLong(&ordinalOk);
    const auto sequence = q.value(5).toString().toULongLong(&sequenceOk);
    auto &r = stored.record;
    if (!ordinalOk || !stored.ordinal || !sequenceOk || !sequence
        || !alarm::decodeAlarmRecoveryRecord(q.value(11).toByteArray(), &r)
        || r.recordId != q.value(1).toString() || r.stream.projectId != q.value(2).toString()
        || r.stream.nodeId != q.value(3).toString() || r.stream.streamId != q.value(4).toString()
        || r.sequence != sequence || r.configRevision != q.value(6).toString()
        || r.pointId != q.value(7).toString() || (r.kind==alarm::AlarmRecoveryRecordKind::Transition?QStringLiteral("transition"):QStringLiteral("gap")) != q.value(8).toString()
        || (r.rule ? (q.value(9).isNull() || q.value(10).isNull()
            || r.ruleId != q.value(9).toString() || QString::fromLatin1(alarm::alarmRuleFingerprint(*r.rule)) != q.value(10).toString())
            : (!q.value(9).isNull() || !q.value(10).isNull())))
        return DbResult<alarm::AlarmRecoveryStoredRecord>::failure(DbError{DbErrorCode::InvalidData,QStringLiteral("事件消费者持久化操作未确认"),QStringLiteral("EVENT_CONSUMER_STORAGE_FAILED"),false});
    return DbResult<alarm::AlarmRecoveryStoredRecord>::success(std::move(stored));
}
}
