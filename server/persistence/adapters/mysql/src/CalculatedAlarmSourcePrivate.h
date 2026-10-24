#pragma once
#include "powercommscada/alarm/AlarmRule.h"
#include "powercommscada/project/CalculationConfiguration.h"
#include "powercommscada/persistence/DbContracts.h"
#include <QSqlQuery>
#include <QJsonArray>
#include <QSet>
namespace powercommscada::persistence::mysql::calculated_alarm_source {
// Caller holds the project/revision publication or draft lock. No permissive
// fallback: the declared hash/closure/type must match the actual same revision.
inline DbResult<void> validate(QSqlDatabase &db,const alarm::AlarmRule &rule,bool lock=true) {
    const auto fail=[](QString code){return DbResult<void>::failure({DbErrorCode::InvalidData,QStringLiteral("计算告警定义、依赖或类型已变化"),std::move(code),false});};
    if(!rule.calculation||!alarm::validateAlarmRule(rule))return fail(QStringLiteral("CALCULATED_ALARM_SOURCE_INVALID"));
    QSqlQuery source(db);source.prepare(QStringLiteral("SELECT configuration_json FROM project_calculation_configs WHERE revision_id=?")+(lock?QStringLiteral(" FOR UPDATE"):QString{}));source.addBindValue(rule.configRevision);
    project::CalculationConfiguration config;if(!source.exec()||!source.next()||!project::decodeCalculationConfiguration(source.value(0).toByteArray(),&config)||config.projectId!=rule.projectId||config.revisionId!=rule.configRevision)return fail(QStringLiteral("CALCULATED_ALARM_CONFIG_INVALID"));
    const auto previews=rules::Calculations::evaluate(config,{},0,{});const auto found=previews.constFind(rule.pointId);QSet<QString> dependencies;
    if(found!=previews.cend())for(const auto &id:found->dependencies)if(id!=rule.pointId)dependencies.insert(id);
    bool type=false;for(const auto &definition:config.definitions)if(definition.pointId==rule.pointId)type=(rule.kind==alarm::AlarmConditionKind::BooleanEquals&&definition.valueType==rules::CalculationValueType::Boolean)
        ||((rule.kind==alarm::AlarmConditionKind::IntegerHigh||rule.kind==alarm::AlarmConditionKind::IntegerLow)&&definition.valueType==rules::CalculationValueType::Int64)
        ||((rule.kind==alarm::AlarmConditionKind::AnalogHigh||rule.kind==alarm::AlarmConditionKind::AnalogLow)&&definition.valueType==rules::CalculationValueType::Float64);
    if(found==previews.cend()||found->definitionSha256!=rule.calculation->definitionSha256||dependencies!=QSet<QString>(rule.calculation->dependencies.begin(),rule.calculation->dependencies.end())||!type)return fail(QStringLiteral("CALCULATED_ALARM_DEFINITION_CHANGED"));
    return DbResult<void>::success();
}
}
