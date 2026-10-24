#pragma once
#include "powercommscada/project/CalculationConfiguration.h"
#include "powercommscada/project/LogicalPoint.h"
#include "powercommscada/project/Channel.h"
#include "powercommscada/persistence/DbContracts.h"
#include <QSqlQuery>
#include <QSqlDatabase>
#include <QDeadlineTimer>
#include <QSet>

namespace powercommscada::persistence::mysql {
// Caller holds the common project/revision locks. No database handles escape.
inline DbResult<void> validateCalculationConfigurationReferences(QSqlDatabase &database,
    QStringView projectId, QStringView revisionId, const project::CalculationConfiguration &config,
    const project::LogicalPoint *replacement = nullptr,
    const project::Channel *replacementChannel = nullptr,QStringView deletedChannelId = {}) {
    const auto reject = [](const char *code) { return DbResult<void>::failure({DbErrorCode::InvalidData,
        QStringLiteral("计算点依赖、类型、单位或来源无效"), QString::fromLatin1(code), false}); };
    if (config.projectId != projectId || config.revisionId != revisionId || !rules::Calculations::validate(config))
        return reject("CALCULATION_CONFIGURATION_INVALID");
    QDeadlineTimer deadline(20000);
    QSet<QString> outputs;
    for (const auto &definition : config.definitions) outputs.insert(definition.pointId);
    struct Point { QString type, unit; QVector<project::Iec104InputBinding> bindings; };
    QHash<QString, Point> points;
    const auto load = [&](const QString &pointId) -> bool {
        if (points.contains(pointId)) return true;
        Point point;
        if (replacement && replacement->pointId == pointId) {
            if (replacement->projectId != projectId || replacement->revisionId != revisionId) return false;
            point = {project::logicalPointTypeName(replacement->type), replacement->unit, replacement->iec104Inputs};
        } else {
            QSqlQuery query(database);
            query.prepare(QStringLiteral("SELECT point_type,unit,iec104_inputs FROM logical_points WHERE revision_id=? AND point_id=? FOR UPDATE"));
            query.addBindValue(revisionId.toString()); query.addBindValue(pointId);
            if (!query.exec() || !query.next()) return false;
            point.type = query.value(0).toString(); point.unit = query.value(1).toString();
            if (!query.value(2).isNull() && !project::decodeIec104InputBindings(query.value(2).toByteArray(), &point.bindings)) return false;
        }
        points.insert(pointId, std::move(point)); return true;
    };
    const auto compatible = [](rules::CalculationValueType type, const Point &point, const QString &unit) {
        return point.unit == unit && (type == rules::CalculationValueType::Boolean
            ? point.type == u"single_point" : type==rules::CalculationValueType::Int64 ? point.type == u"analog" || point.type == u"counter" : point.type==u"analog");
    };
    for (const auto &definition : config.definitions) {
        if (deadline.hasExpired() || !load(definition.pointId)
            || !compatible(definition.valueType, points[definition.pointId], definition.unit))
            return reject("CALCULATION_OUTPUT_POINT_INVALID");
        if(!points[definition.pointId].bindings.isEmpty())return reject("CALCULATION_DUPLICATE_SOURCE");
        for (const auto &input : definition.inputs) {
            if (!load(input.pointId) || !compatible(input.valueType, points[input.pointId], input.unit))
                return reject("CALCULATION_INPUT_POINT_INVALID");
            if (input.nodeId.isEmpty()) { if (!outputs.contains(input.pointId)) return reject("CALCULATION_DEPENDENCY_MISSING"); continue; }
            if (outputs.contains(input.pointId)) return reject("CALCULATION_DUPLICATE_SOURCE");
            int enabled = 0;
            for (const auto &binding : points[input.pointId].bindings) {
                if (!binding.enabled) continue;
                ++enabled;
                if(binding.channelId==deletedChannelId)return reject("CALCULATION_INPUT_SOURCE_INVALID");
                const auto type=input.valueType;const auto ti=binding.typeId;
                const bool compatibleType=type==rules::CalculationValueType::Boolean?(ti==1||ti==2||ti==30):type==rules::CalculationValueType::Int64?(points[input.pointId].type==u"counter"?(ti==15||ti==37):(ti==11||ti==12||ti==35)):(ti==9||ti==10||ti==13||ti==14||ti==21||ti==34||ti==36);
                if(!compatibleType)return reject("CALCULATION_INPUT_VALUE_TYPE_INVALID");
                if(replacementChannel&&replacementChannel->channelId==binding.channelId){
                    if(replacementChannel->projectId!=projectId||replacementChannel->revisionId!=revisionId||replacementChannel->nodeId!=input.nodeId||!replacementChannel->enabled
                        ||replacementChannel->role==project::ChannelRole::Forward||replacementChannel->protocolId!=u"iec104"||!replacementChannel->iec104Client)return reject("CALCULATION_INPUT_SOURCE_INVALID");
                    continue;
                }

                QSqlQuery channel(database);
                channel.prepare(QStringLiteral("SELECT node_id,enabled,channel_role,protocol_id,protocol_config FROM project_channels WHERE revision_id=? AND channel_id=? FOR UPDATE"));
                channel.addBindValue(revisionId.toString()); channel.addBindValue(binding.channelId);
                if (!channel.exec() || !channel.next() || channel.value(0).toString() != input.nodeId
                    || !channel.value(1).toBool() || (channel.value(2).toString() != u"acquisition"
                        && channel.value(2).toString() != u"bidirectional")||channel.value(3).toString()!=u"iec104"||channel.value(4).isNull()) return reject("CALCULATION_INPUT_SOURCE_INVALID");
            }
            if (enabled != 1) return reject("CALCULATION_INPUT_SOURCE_INVALID");
        }
    }
    return DbResult<void>::success();
}
inline DbResult<void> validateCalculationReferences(QSqlDatabase &database, QStringView projectId,
    QStringView revisionId, const project::LogicalPoint *replacement = nullptr,
    const project::Channel *replacementChannel = nullptr,QStringView deletedChannelId = {}) {
    QSqlQuery query(database);
    query.prepare(QStringLiteral("SELECT configuration_json FROM project_calculation_configs WHERE revision_id=? FOR UPDATE"));
    query.addBindValue(revisionId.toString());
    if (!query.exec()) return DbResult<void>::failure({DbErrorCode::Unavailable, QStringLiteral("无法核对计算点引用"),
        QStringLiteral("CALCULATION_REFERENCES_UNAVAILABLE"), true});
    if (!query.next()) return DbResult<void>::success();
    project::CalculationConfiguration config;
    if (!project::decodeCalculationConfiguration(query.value(0).toByteArray(), &config))
        return DbResult<void>::failure({DbErrorCode::InvalidData, QStringLiteral("计算配置已损坏"),
            QStringLiteral("CALCULATION_CONFIGURATION_INVALID"), false});
    query.finish();
    return validateCalculationConfigurationReferences(database, projectId, revisionId, config, replacement,replacementChannel,deletedChannelId);
}
}
