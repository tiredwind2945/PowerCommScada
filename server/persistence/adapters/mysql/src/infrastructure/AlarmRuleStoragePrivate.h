#pragma once
#include "powercommscada/alarm/AlarmRuleRecord.h"
#include "powercommscada/persistence/DbContracts.h"
#include <QJsonDocument>
#include <QJsonObject>
#include <QSqlQuery>
#include <array>

namespace powercommscada::persistence::mysql::alarm_storage {
inline QByteArray encodeConditions(const alarm::AlarmRule &rule)
{
    auto conditions = QJsonDocument::fromJson(alarm::encodeAlarmRule(rule)).object();
    if (conditions.isEmpty()) return {};
    for (const auto &key : {"projectId", "configRevision", "ruleId", "nodeId", "ruleVersion", "pointId", "bindingId", "channelId"})
        conditions.remove(key);
    return QJsonDocument(conditions).toJson(QJsonDocument::Compact);
}

inline const QString selectRule = QStringLiteral(
    "SELECT r.project_id, a.revision_id, a.rule_id, a.node_id, a.rule_version, "
    "a.point_id, a.binding_id, a.channel_id, a.enabled, a.row_version, a.conditions_json "
    "FROM project_alarm_rules a JOIN project_revisions r ON r.revision_id=a.revision_id ");
using RuleRow = std::array<QVariant, 11>;
inline RuleRow readRow(const QSqlQuery &query)
{
    RuleRow row;
    for (qsizetype index = 0; index < qsizetype(row.size()); ++index) row[index] = query.value(int(index));
    return row;
}
inline DbResult<alarm::AlarmRuleRecord> readRule(const RuleRow &row)
{
    using Result = DbResult<alarm::AlarmRuleRecord>;
    const auto payload = row[10].toByteArray();
    if (payload.isEmpty() || payload.size() > alarm::MaximumAlarmRuleBytes)
        return Result::failure({DbErrorCode::InvalidData, QStringLiteral("数据库告警规则过大"), QStringLiteral("MYSQL_ALARM_RULE_INVALID"),false});
    QJsonParseError parse;
    const auto document = QJsonDocument::fromJson(payload, &parse);
    if (parse.error != QJsonParseError::NoError || !document.isObject())
        return Result::failure({DbErrorCode::InvalidData, QStringLiteral("数据库告警规则 JSON 无效"), QStringLiteral("MYSQL_ALARM_RULE_INVALID"),false});
    auto object = document.object();
    const QStringList metadata{"projectId", "configRevision", "ruleId", "nodeId", "ruleVersion", "pointId", "bindingId", "channelId"};
    for (const auto &key : metadata) {
        if (object.contains(key))
            return Result::failure({DbErrorCode::InvalidData, QStringLiteral("告警规则条件包含重复归属字段"), QStringLiteral("MYSQL_ALARM_RULE_INVALID"),false});
    }
    const bool calculated=object["schemaVersion"]==QJsonValue(10);
    for (int index = 0; index < metadata.size(); ++index){if(calculated&&(index==3||index==6||index==7)){if(!row[index].isNull())return Result::failure({DbErrorCode::InvalidData,QStringLiteral("计算规则不能有采集归属"),QStringLiteral("CALCULATED_ALARM_SOURCE_INVALID"),false});continue;}object[metadata[index]] = row[index].toString();}
    alarm::AlarmRuleRecord record;
    record.enabled = row[8].toInt() == 1;
    record.rowVersion = row[9].toULongLong();
    if ((row[8].toInt() != 0 && row[8].toInt() != 1)
        || !alarm::decodeAlarmRule(QJsonDocument(object).toJson(QJsonDocument::Compact), &record.rule)
        || !alarm::validateAlarmRuleRecord(record))
        return Result::failure({DbErrorCode::InvalidData, QStringLiteral("数据库告警规则校验失败"), QStringLiteral("MYSQL_ALARM_RULE_INVALID"),false});
    return Result::success(std::move(record));
}
}
