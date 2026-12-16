#pragma once

#include "MmsEngineeringOriginsPrivate.h"
#include "ForwardingControlReferences.h"
#include "powercommscada/project/ForwardingConfiguration.h"
#include "powercommscada/project/Channel.h"
#include "powercommscada/project/LogicalPoint.h"
#include "powercommscada/project/CalculationConfiguration.h"
#include "powercommscada/persistence/DbContracts.h"

#include <QDeadlineTimer>
#include <QHash>
#include <QSet>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <algorithm>

namespace powercommscada::persistence::mysql {
namespace forwarding_private {
inline DbResult<void> invalid(QString diagnostic)
{
    return DbResult<void>::failure({DbErrorCode::InvalidData,
        QStringLiteral("转发映射点位、类型或采集节点引用无效"), std::move(diagnostic), false});
}
inline DbResult<void> queryFailure(QString diagnostic)
{
    return DbResult<void>::failure({DbErrorCode::Unavailable,
        QStringLiteral("无法核对中心转发配置引用"), std::move(diagnostic), true});
}
inline DbResult<void> timedOut()
{
    return DbResult<void>::failure({DbErrorCode::Timeout,
        QStringLiteral("中心转发引用校验超过任务预算"), QStringLiteral("FORWARDING_REFERENCE_TIMEOUT"), true});
}
}

} // namespace powercommscada::persistence::mysql
#include "ForwardingRangePersistencePrivate.h"
namespace powercommscada::persistence::mysql {

/// Adapter-only validator. The caller owns the database thread and holds the
/// draft/revision lock. Replacements are checked before their SQL mutation.
inline DbResult<void> validateForwardingConfigurationReferences(QSqlDatabase &database,
    QStringView projectId, QStringView revisionId, const project::ForwardingConfiguration &configuration,
    const project::LogicalPoint *replacement = nullptr,
    const project::Channel *replacementChannel = nullptr,
    QStringView deletedPointId = {}, QStringView deletedChannelId = {},
    const project::CalculationConfiguration *replacementCalculations = nullptr)
{
    using namespace forwarding_private;
    QDeadlineTimer deadline(project::forwardingBudgetMillis(configuration));
    if (configuration.projectId != projectId || !project::validateForwardingConfiguration(configuration))
        return invalid(QStringLiteral("FORWARDING_CONFIGURATION_INVALID"));
    if ((replacement && (replacement->projectId != projectId || replacement->revisionId != revisionId))
        || (replacementChannel && (replacementChannel->projectId != projectId || replacementChannel->revisionId != revisionId)))
        return invalid(QStringLiteral("FORWARDING_PROJECT_MISMATCH"));
    const auto controlMappings = validateForwardingControlReferences(database, projectId, revisionId, configuration,
        replacement,replacementChannel,deletedPointId,deletedChannelId);
    if (!controlMappings) return controlMappings;
    const auto ranges = validateForwardingRangeReferences(database, projectId, revisionId, configuration,
        replacement, replacementChannel, deletedPointId, deletedChannelId);
    if (!ranges) return ranges;
    const auto references = project::forwardingSourceReferences(configuration);
    project::CalculationConfiguration calculations;
    bool needsCalculations=false;for(const auto &reference:references)needsCalculations|=reference.sourceKind==u"calculated";
    if(needsCalculations){
        if(replacementCalculations)calculations=*replacementCalculations;
        else{
            QSqlQuery query(database);query.prepare(QStringLiteral("SELECT configuration_json FROM project_calculation_configs WHERE revision_id=? FOR UPDATE"));query.addBindValue(revisionId.toString());
            if(!query.exec()||!query.next()||!project::decodeCalculationConfiguration(query.value(0).toByteArray(),&calculations))return invalid(QStringLiteral("FORWARDING_CALCULATION_MISSING"));
        }
        if(calculations.projectId!=projectId||calculations.revisionId!=revisionId||!rules::Calculations::validate(calculations))return invalid(QStringLiteral("FORWARDING_CALCULATION_INVALID"));
    }
    QSet<QString> distinctPoints;
    for (const auto &reference : references) {
        if (reference.sourcePointId == deletedPointId)
            return invalid(QStringLiteral("DRAFT_POINT_FORWARDING_REFERENCED"));
        distinctPoints.insert(reference.sourcePointId);
    }
    auto pointIds = distinctPoints.values();
    std::sort(pointIds.begin(), pointIds.end());
    QHash<QString, project::LogicalPoint> points;
    constexpr qsizetype batchSize = 256;
    for (qsizetype offset = 0; offset < pointIds.size(); offset += batchSize) {
        if (deadline.hasExpired()) return timedOut();
        const auto count = qMin(batchSize, pointIds.size() - offset);
        QStringList placeholders;
        for (qsizetype i = 0; i < count; ++i) placeholders.append(QStringLiteral("?"));
        QSqlQuery query(database);
        query.prepare(QStringLiteral("SELECT point_id,point_type,point_name,unit,iec104_inputs FROM logical_points "
            "WHERE revision_id=? AND point_id IN (") + placeholders.join(u',') + QStringLiteral(") ORDER BY point_id FOR UPDATE"));
        query.addBindValue(revisionId.toString());
        for (qsizetype i = 0; i < count; ++i) query.addBindValue(pointIds[offset + i]);
        if (!query.exec()) return queryFailure(QStringLiteral("MYSQL_FORWARDING_POINT_READ_FAILED"));
        qsizetype found = 0;
        while (query.next()) {
            ++found;
            project::LogicalPoint point;
            point.projectId = projectId.toString(); point.revisionId = revisionId.toString();
            point.pointId = query.value(0).toString();
            point.name = query.value(2).toString(); point.unit = query.value(3).toString();
            if (!project::parseLogicalPointType(query.value(1).toString(), &point.type)
                || (!query.value(4).isNull() && !project::decodeIec104InputBindings(query.value(4).toString().toUtf8(), &point.iec104Inputs)))
                return invalid(QStringLiteral("FORWARDING_POINT_RECORD_INVALID"));
            if (!project::validateLogicalPoint(point))
                return invalid(QStringLiteral("FORWARDING_POINT_RECORD_INVALID"));
            points.insert(point.pointId, std::move(point));
        }
        if (query.lastError().isValid()) return queryFailure(QStringLiteral("MYSQL_FORWARDING_POINT_READ_FAILED"));
        if (found != count) return invalid(QStringLiteral("FORWARDING_POINT_MISSING"));
    }
    if (replacement && points.contains(replacement->pointId)) points[replacement->pointId] = *replacement;
    QJsonObject mmsOrigins;
    const bool needsMms=std::any_of(references.cbegin(),references.cend(),[&](const auto &r){
        return r.sourceKind!=u"calculated" && points.value(r.sourcePointId).iec104Inputs.isEmpty();});
    if(needsMms && !loadMmsEngineeringOrigins(database,revisionId,mmsOrigins))return queryFailure("MMS_ORIGINS_INVALID");
    QSet<QString> distinctChannels;
    for (const auto &reference : references) {
        if (!reference.active||reference.sourceKind==u"calculated") continue;
        const auto &point = points[reference.sourcePointId];
        if(mmsOrigins.contains(point.pointId))distinctChannels.insert(mmsOrigins.value(point.pointId).toObject()["channelId"].toString());
        for (const auto &binding : point.iec104Inputs)
            if (binding.enabled && binding.channelId != deletedChannelId) distinctChannels.insert(binding.channelId);
    }
    auto channelIds = distinctChannels.values();
    std::sort(channelIds.begin(), channelIds.end());
    QHash<QString, project::Channel> channels;
    for (qsizetype offset = 0; offset < channelIds.size(); offset += batchSize) {
        if (deadline.hasExpired()) return timedOut();
        const auto count = qMin(batchSize, channelIds.size() - offset);
        QStringList placeholders;
        for (qsizetype i = 0; i < count; ++i) placeholders.append(QStringLiteral("?"));
        QSqlQuery query(database);
        query.prepare(QStringLiteral("SELECT channel_id,node_id,enabled,channel_role,protocol_id,protocol_config FROM project_channels "
            "WHERE revision_id=? AND channel_id IN (") + placeholders.join(u',') + QStringLiteral(") ORDER BY channel_id FOR UPDATE"));
        query.addBindValue(revisionId.toString());
        for (qsizetype i = 0; i < count; ++i) query.addBindValue(channelIds[offset + i]);
        if (!query.exec()) return queryFailure(QStringLiteral("MYSQL_FORWARDING_CHANNEL_READ_FAILED"));
        while (query.next()) {
            project::Channel channel;
            channel.projectId = projectId.toString(); channel.revisionId = revisionId.toString();
            channel.channelId = query.value(0).toString(); channel.nodeId = query.value(1).toString();
            channel.enabled = query.value(2).toInt() == 1; channel.protocolId = query.value(4).toString();
            if (!project::parseChannelRole(query.value(3).toString(), &channel.role))
                return invalid(QStringLiteral("FORWARDING_CHANNEL_RECORD_INVALID"));
            if (!query.value(5).isNull()) {
                project::Iec104ClientSettings settings;
                if (!project::decodeIec104ClientSettings(query.value(5).toString().toUtf8(), &settings))
                    return invalid(QStringLiteral("FORWARDING_CHANNEL_RECORD_INVALID"));
                channel.iec104Client = settings;
            }
            channels.insert(channel.channelId, std::move(channel));
        }
        if (query.lastError().isValid()) return queryFailure(QStringLiteral("MYSQL_FORWARDING_CHANNEL_READ_FAILED"));
    }
    if (replacementChannel && distinctChannels.contains(replacementChannel->channelId))
        channels[replacementChannel->channelId] = *replacementChannel;
    QHash<QString, const project::ForwardingMapping *> mappings;
    for (const auto &mapping : configuration.mappings) mappings.insert(mapping.mappingId, &mapping);
    for (const auto &reference : references) {
        if (deadline.hasExpired()) return timedOut();
        const auto &point = points[reference.sourcePointId];
        if (!project::validateForwardingSourcePoint(*mappings.value(reference.mappingId), point))
            return invalid(QStringLiteral("DRAFT_POINT_FORWARDING_REFERENCED"));
        if(reference.sourceKind==u"calculated"){
            const auto definition=std::find_if(calculations.definitions.cbegin(),calculations.definitions.cend(),[&](const auto &d){return d.pointId==reference.sourcePointId;});
            if(definition==calculations.definitions.cend()||!point.iec104Inputs.isEmpty()||definition->unit!=point.unit
                ||(definition->valueType==rules::CalculationValueType::Boolean?point.type!=project::LogicalPointType::SinglePoint:point.type!=project::LogicalPointType::Analog))return invalid(QStringLiteral("FORWARDING_CALCULATION_INVALID"));
            const auto *mapping=mappings.value(reference.mappingId);
            const bool real=definition->valueType==rules::CalculationValueType::Float64,integer=definition->valueType==rules::CalculationValueType::Int64;
            if((mapping->operation==project::ForwardingOperation::ScaleOffset&&!real)
                ||(mapping->iec104Address&&(((mapping->iec104Address->typeId==13||mapping->iec104Address->typeId==36)&&!real)
                    ||((mapping->iec104Address->typeId==11||mapping->iec104Address->typeId==35)&&(!integer||reference.active))))
                ||(mapping->modbusAddress&&((mapping->modbusAddress->valueEncoding==project::ForwardingModbusEncoding::Float64&&!real)||(mapping->modbusAddress->valueEncoding!=project::ForwardingModbusEncoding::Float64&&mapping->modbusAddress->valueEncoding!=project::ForwardingModbusEncoding::Boolean&&!integer))))return invalid(QStringLiteral("FORWARDING_CALCULATION_TYPE_INVALID"));
            continue;
        }
        if (!reference.active) continue;
        int activeInputs = 0;
        QString inputNode;
        for (const auto &binding : point.iec104Inputs) {
            if (!binding.enabled || binding.channelId == deletedChannelId) continue;
            const auto channel = channels.constFind(binding.channelId);
            if (channel == channels.cend() || !channel->enabled)
                return invalid(QStringLiteral("FORWARDING_SOURCE_NODE_MISMATCH"));
            if (channel->role == project::ChannelRole::Forward || channel->protocolId != u"iec104" || !channel->iec104Client)
                return invalid(QStringLiteral("FORWARDING_INPUT_CHANNEL_INVALID"));
            ++activeInputs; inputNode = channel->nodeId;
        }
        if(mmsOrigins.contains(point.pointId)) {
            const auto origin=mmsOrigins.value(point.pointId).toObject();
            const auto channel=channels.constFind(origin["channelId"].toString());
            if(channel==channels.cend() || !channel->enabled || channel->protocolId!="iec61850"
               || channel->role==project::ChannelRole::Forward || channel->channelId==deletedChannelId)
                return invalid("FORWARDING_MMS_INPUT_INVALID");
            const auto mapping=mappings.value(reference.mappingId);
            const auto type=origin["mmsType"].toString();
            if(mapping->iec104Address && !((type=="single_point" && (mapping->iec104Address->typeId==1||mapping->iec104Address->typeId==30))
                ||(type=="analog" && (mapping->iec104Address->typeId==13||mapping->iec104Address->typeId==36))
                ||(type=="double_point" && mapping->iec104Address->typeId==3)))
                return invalid("FORWARDING_MMS_OUTPUT_TYPE_INVALID");
            ++activeInputs;inputNode=channel->nodeId;
        }
        if (activeInputs != 1 || inputNode != reference.nodeId || inputNode == u"unassigned" || inputNode.isEmpty())
            return invalid(QStringLiteral("FORWARDING_SOURCE_NODE_MISMATCH"));
    }
    return DbResult<void>::success();
}

inline DbResult<void> validateForwardingReferences(QSqlDatabase &database,
    QStringView projectId, QStringView revisionId, const project::LogicalPoint *replacement = nullptr,
    const project::Channel *replacementChannel = nullptr,
    QStringView deletedPointId = {}, QStringView deletedChannelId = {},
    const project::CalculationConfiguration *replacementCalculations = nullptr)
{
    QSqlQuery query(database);
    query.prepare(QStringLiteral("SELECT configuration_json FROM project_forwarding_configs WHERE revision_id=? FOR UPDATE"));
    query.addBindValue(revisionId.toString());
    if (!query.exec()) return forwarding_private::queryFailure(QStringLiteral("MYSQL_FORWARDING_CONFIGURATION_READ_FAILED"));
    if (!query.next()) return DbResult<void>::success();
    project::ForwardingConfiguration configuration;
    if (!project::decodeForwardingConfiguration(query.value(0).toByteArray(), &configuration))
        return forwarding_private::invalid(QStringLiteral("FORWARDING_CONFIGURATION_INVALID"));
    query.finish();
    return validateForwardingConfigurationReferences(database, projectId, revisionId, configuration,
        replacement, replacementChannel, deletedPointId, deletedChannelId,replacementCalculations);
}
} // namespace powercommscada::persistence::mysql
