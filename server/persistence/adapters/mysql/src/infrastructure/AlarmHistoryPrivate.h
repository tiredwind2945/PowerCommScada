#pragma once
#include "powercommscada/alarm/AlarmTransitionQuery.h"
#include "powercommscada/alarm/AlarmRuleRecord.h"
#include "powercommscada/persistence/DbContracts.h"
#include <QSqlQuery>
#include <QJsonDocument>
#include <limits>
namespace powercommscada::persistence::mysql {
inline DbResult<alarm::AlarmTransitionRecord> readHistoricalTransition(QSqlQuery &query,
    const alarm::AlarmTransitionQuery &request)
{
    using Result = DbResult<alarm::AlarmTransitionRecord>;
    const auto invalid = [] {
        return Result::failure(DbError{DbErrorCode::InvalidData,
            QStringLiteral("数据库告警历史及原规则证据无效"), QStringLiteral("MYSQL_ALARM_HISTORY_INVALID"),false});
    };
    bool numeric = false;
    const auto ordinal = query.value(0).toString().toULongLong(&numeric);
    alarm::AlarmTransitionRecord record;
    if (!numeric || !ordinal || ordinal == std::numeric_limits<quint64>::max()
        || !alarm::decodeAlarmTransitionRecord(query.value(5).toByteArray(), &record) || record.ordinal != 0
        || record.transition.transitionId != query.value(1).toString()
        || record.rule.projectId != request.projectId || record.rule.pointId != request.pointId
        || record.rule.projectId != query.value(2).toString() || record.rule.configRevision != query.value(3).toString()
        || record.rule.ruleId != query.value(4).toString() || query.value(6).toString() != request.projectId
        || query.value(7).toString() != QStringLiteral("published")) return invalid();
    const auto conditions = query.value(13).toByteArray();
    if (conditions.isEmpty() || conditions.size() > alarm::MaximumAlarmRuleBytes) return invalid();
    QJsonParseError parse;
    const auto document = QJsonDocument::fromJson(conditions, &parse);
    if (parse.error != QJsonParseError::NoError || !document.isObject()) return invalid();
    auto object = document.object();
    const QStringList metadata{QStringLiteral("projectId"), QStringLiteral("configRevision"), QStringLiteral("ruleId"),
        QStringLiteral("nodeId"), QStringLiteral("ruleVersion"), QStringLiteral("pointId"),
        QStringLiteral("bindingId"), QStringLiteral("channelId")};
    for (const auto &field : metadata) if (object.contains(field)) return invalid();
    object[metadata[0]] = query.value(2).toString(); object[metadata[1]] = query.value(3).toString();
    object[metadata[2]] = query.value(4).toString();
    const bool calculated=object["schemaVersion"]==QJsonValue(10);
    for (int index = 3; index < metadata.size(); ++index){if(calculated&&(index==3||index==6||index==7)){if(!query.value(index+5).isNull())return invalid();continue;}object[metadata[index]] = query.value(index + 5).toString();}
    alarm::AlarmRule original;
    if (!alarm::decodeAlarmRule(QJsonDocument(object).toJson(QJsonDocument::Compact), &original)
        || alarm::alarmRuleFingerprint(original) != alarm::alarmRuleFingerprint(record.rule)) return invalid();
    record.ordinal = ordinal;
    return Result::success(std::move(record));
}
}
