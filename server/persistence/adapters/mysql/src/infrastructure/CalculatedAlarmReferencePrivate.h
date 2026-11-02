#pragma once
#include "CalculatedAlarmSourcePrivate.h"
#include "powercommscada/alarm/AlarmRuleRecord.h"
#include <QDeadlineTimer>
#include <QJsonDocument>
#include <QSqlQuery>
#include <algorithm>
namespace powercommscada::persistence::mysql {
// Common project/revision lock is held by caller. Disabled cloned definitions
// may await a new hash, but never lose their required point/definition closure.
inline DbResult<void> validateCalculatedAlarmReferences(QSqlDatabase &db,QStringView projectId,QStringView revisionId,
    const project::CalculationConfiguration *replacement=nullptr,bool validateEnabled=true){
    const auto fail=[](const char *code){return DbResult<void>::failure({DbErrorCode::InvalidData,QStringLiteral("计算告警引用闭包或固定定义不一致"),QString::fromLatin1(code),false});};
    QDeadlineTimer deadline(20000);QSqlQuery rows(db);rows.prepare(QStringLiteral("SELECT rule_id,rule_version,point_id,node_id,binding_id,channel_id,enabled,conditions_json FROM project_alarm_rules WHERE revision_id=? ORDER BY rule_id FOR UPDATE"));rows.addBindValue(revisionId.toString());if(!rows.exec())return fail("CALCULATED_ALARM_REFERENCE_READ_FAILED");
    struct Row{alarm::AlarmRule rule;bool enabled;};QVector<Row> rules;QSet<QString> required;int count=0;
    while(rows.next()){
        if(++count>alarm::MaximumRevisionAlarmRules||deadline.hasExpired())return fail("CALCULATED_ALARM_REFERENCE_LIMIT");
        auto json=QJsonDocument::fromJson(rows.value(7).toByteArray()).object();if(json["schemaVersion"]!=QJsonValue(10))continue;
        for(const auto key:{"projectId","configRevision","ruleId","ruleVersion","pointId","nodeId","bindingId","channelId"})if(json.contains(key))return fail("CALCULATED_ALARM_DUPLICATE_METADATA");
        if(!rows.value(3).isNull()||!rows.value(4).isNull()||!rows.value(5).isNull())return fail("CALCULATED_ALARM_PROTOCOL_SOURCE_INVALID");
        json["projectId"]=projectId.toString();json["configRevision"]=revisionId.toString();json["ruleId"]=rows.value(0).toString();json["ruleVersion"]=rows.value(1).toString();json["pointId"]=rows.value(2).toString();alarm::AlarmRule rule;
        if(!alarm::decodeAlarmRule(QJsonDocument(json).toJson(QJsonDocument::Compact),&rule)||!rule.calculation)return fail("CALCULATED_ALARM_REFERENCE_INVALID");
        required.insert(rule.pointId);for(const auto &id:rule.calculation->dependencies)required.insert(id);rules.append({rule,rows.value(6).toBool()});
    }rows.finish();if(rules.isEmpty())return DbResult<void>::success();
    project::CalculationConfiguration config;if(replacement)config=*replacement;else{QSqlQuery source(db);source.prepare(QStringLiteral("SELECT configuration_json FROM project_calculation_configs WHERE revision_id=? FOR UPDATE"));source.addBindValue(revisionId.toString());if(!source.exec()||!source.next()||!project::decodeCalculationConfiguration(source.value(0).toByteArray(),&config))return fail("CALCULATED_ALARM_CONFIG_INVALID");}
    if(config.projectId!=projectId||config.revisionId!=revisionId)return fail("CALCULATED_ALARM_CONFIG_INVALID");QSet<QString> definitions;for(const auto &d:config.definitions)definitions.insert(d.pointId);
    auto ids=required.values();std::sort(ids.begin(),ids.end());for(qsizetype offset=0;offset<ids.size();offset+=256){QStringList marks;const auto size=qMin<qsizetype>(256,ids.size()-offset);for(qsizetype i=0;i<size;++i)marks.append("?");QSqlQuery point(db);point.prepare(QStringLiteral("SELECT point_id FROM logical_points WHERE revision_id=? AND point_id IN (")+marks.join(',')+QStringLiteral(") FOR UPDATE"));point.addBindValue(revisionId.toString());for(qsizetype i=0;i<size;++i)point.addBindValue(ids[offset+i]);if(!point.exec())return fail("CALCULATED_ALARM_POINT_READ_FAILED");qsizetype found=0;while(point.next())++found;if(found!=size)return fail("CALCULATED_ALARM_POINT_MISSING");}
    for(const auto &row:rules){if(!definitions.contains(row.rule.pointId))return fail("CALCULATED_ALARM_DEFINITION_REFERENCED");if(row.enabled&&validateEnabled){auto valid=calculated_alarm_source::validate(db,row.rule);if(!valid)return valid;}if(deadline.hasExpired())return fail("CALCULATED_ALARM_REFERENCE_LIMIT");}
    return DbResult<void>::success();
}
}
