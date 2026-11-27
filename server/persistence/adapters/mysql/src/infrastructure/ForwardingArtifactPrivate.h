#pragma once
#include "powercommscada/project/DraftRuntimeModelService.h"
#include "powercommscada/project/EngineeringSetup.h"
#include "powercommscada/screens/ScreenScene.h"

#include "ForwardingPersistencePrivate.h"
#include "CalculationPersistencePrivate.h"
#include "CalculatedAlarmReferencePrivate.h"
#include "powercommscada/integration/forward/RuntimeModelBuilder.h"
#include "powercommscada/integration/forward/RuntimeModelValidator.h"
#include "powercommscada/project/ProjectRevision.h"

#include <QDeadlineTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSqlQuery>
#include <algorithm>

namespace powercommscada::persistence::mysql {
namespace forwarding_artifact_private {

inline DbResult<void> invalid(QString diagnostic)
{
    return DbResult<void>::failure({DbErrorCode::InvalidData,
        QStringLiteral("运行工件转发内容与中心工程配置不一致"),
        std::move(diagnostic), false});
}

inline DbResult<void> unavailable(QString diagnostic)
{
    return DbResult<void>::failure({DbErrorCode::Unavailable,
        QStringLiteral("无法核验运行工件的中心转发来源"),
        std::move(diagnostic), true});
}

inline QByteArray ordered(const QJsonArray &input)
{
    QVector<QJsonObject> objects;
    objects.reserve(input.size());
    for (const auto &value : input) objects.append(value.toObject());
    std::sort(objects.begin(), objects.end(), [](const auto &a, const auto &b) {
        return a.value(QStringLiteral("id")).toString()
            < b.value(QStringLiteral("id")).toString();
    });
    QJsonArray result;
    for (const auto &object : objects) result.append(object);
    return QJsonDocument(result).toJson(QJsonDocument::Compact);
}

struct Outgoing {
    QJsonArray channels;
    QJsonArray points;
    QJsonArray bindings;
    QJsonArray mappings;
    QJsonArray groups;
    QJsonArray rules;
    int conflictPolicy = 0;
    QJsonValue externalInputs=QJsonValue(QJsonValue::Undefined);
};

inline Outgoing outgoing(const QJsonObject &model)
{
    Outgoing result;
    result.mappings = model.value(QStringLiteral("mappings")).toArray();
    result.groups = model.value(QStringLiteral("mappingGroups")).toArray();
    result.rules = model.value(QStringLiteral("forwardRules")).toArray();
    result.externalInputs=model.value(QStringLiteral("scadaDerivedInputs"));
    result.conflictPolicy = model.value(QStringLiteral("forwardConflictPolicy")).toInt(-1);
    QSet<QString> channelIds, pointIds;
    for (const auto &value : result.mappings)
        pointIds.insert(value.toObject().value(QStringLiteral("targetPointId")).toString());
    for (const auto &value : model.value(QStringLiteral("bindings")).toArray()) {
        const auto binding = value.toObject();
        if (binding.value(QStringLiteral("mode")).toInt(-1) != 1) continue;
        result.bindings.append(binding); // disabled output also belongs to authority
        channelIds.insert(binding.value(QStringLiteral("channelId")).toString());
        pointIds.insert(binding.value(QStringLiteral("pointId")).toString());
    }
    for (const auto &value : model.value(QStringLiteral("channels")).toArray()) {
        const auto channel = value.toObject();
        const int role = channel.value(QStringLiteral("role")).toInt(-1);
        if ((role != 0 && role != 3)
            || channelIds.contains(channel.value(QStringLiteral("id")).toString()))
            result.channels.append(channel);
    }
    for (const auto &value : model.value(QStringLiteral("points")).toArray()) {
        const auto point = value.toObject();
        if (pointIds.contains(point.value(QStringLiteral("id")).toString()))
            result.points.append(point);
    }
    return result;
}

inline bool equal(const Outgoing &a, const Outgoing &b)
{
    return a.externalInputs==b.externalInputs && a.conflictPolicy == b.conflictPolicy
        && ordered(a.channels) == ordered(b.channels)
        && ordered(a.points) == ordered(b.points)
        && ordered(a.bindings) == ordered(b.bindings)
        && ordered(a.mappings) == ordered(b.mappings)
        && ordered(a.groups) == ordered(b.groups)
        && ordered(a.rules) == ordered(b.rules);
}

inline QHash<QString, QJsonObject> indexed(const QJsonArray &array)
{
    QHash<QString, QJsonObject> result;
    for (const auto &value : array) {
        const auto object = value.toObject();
        result.insert(object.value(QStringLiteral("id")).toString(), object);
    }
    return result;
}

inline integration::forward_::RuntimePointType runtimeType(project::LogicalPointType type)
{
    using Type = integration::forward_::RuntimePointType;
    switch (type) {
    case project::LogicalPointType::SinglePoint: return Type::SinglePoint;
    case project::LogicalPointType::DoublePoint: return Type::DoublePoint;
    case project::LogicalPointType::Analog: return Type::Analog;
    case project::LogicalPointType::Counter: return Type::Counter;
    default: return Type::Unsupported;
    }
}

} // namespace forwarding_artifact_private

/// Adapter-only guard. The caller owns this database thread and holds the
/// revision lock. It never begins a nested transaction or grants permissions.
/// It preserves incoming Observe models while requiring every outgoing object
/// (including disabled objects) to equal the authoritative native projection.
inline DbResult<void> validateForwardingArtifact(QSqlDatabase &database,
    QStringView projectId, QStringView revisionId, QStringView nodeId,
    QByteArrayView modelJson)
{
    using namespace forwarding_artifact_private;
    QSqlQuery sceneQuery(database);sceneQuery.prepare(QStringLiteral("SELECT scene_json FROM project_screen_scenes WHERE revision_id=? LIMIT 101"));sceneQuery.addBindValue(revisionId.toString());
    if(!sceneQuery.exec())return invalid(QStringLiteral("SCREEN_PUBLICATION_READ_FAILED"));
    qsizetype sceneBytes=0,sceneCount=0;
    while(sceneQuery.next()) { const auto raw=sceneQuery.value(0).toByteArray();sceneBytes+=raw.size();QJsonObject scene;
        if(++sceneCount>100||sceneBytes>screens::MaximumScreenListBytes||!screens::decodeScreenScene(raw,&scene))return DbResult<void>::failure({DbErrorCode::InvalidData,QStringLiteral("集电画面数据无效"),QStringLiteral("SCREEN_PUBLICATION_NOT_READY"),false});
        if(scene.contains("collector"))for(const auto &ref:screens::screenPointReferences(scene)){
            QSqlQuery pointType(database);pointType.prepare(QStringLiteral("SELECT point_type, CASE WHEN OCTET_LENGTH(state_semantics)<=1024 THEN state_semantics END, OCTET_LENGTH(state_semantics) FROM logical_points WHERE revision_id=? AND point_id=?"));pointType.addBindValue(revisionId.toString());pointType.addBindValue(ref.pointId);
            scene=screens::resolveCollectorPointSemantics(scene,ref.pointId,{});
            if(!pointType.exec()||!pointType.next()||!screens::validateCollectorPointType(scene,ref.pointId,ref.nodeId,pointType.value(0).toString()))return invalid(QStringLiteral("SCREEN_PUBLICATION_POINT_TYPE_INVALID"));
            if(!pointType.value(2).isNull()) {
                if(pointType.value(2).toInt()>1024 || pointType.value(1).isNull()) return invalid(QStringLiteral("SCREEN_PUBLICATION_POINT_SEMANTICS_INVALID"));
                project::SinglePointStateSemantics semantics;
                if(!project::decodeSinglePointStateSemantics(pointType.value(1).toByteArray(),&semantics))return invalid(QStringLiteral("SCREEN_PUBLICATION_POINT_SEMANTICS_INVALID"));
                const auto type=pointType.value(0).toString();const bool explicitValues=!semantics.openValue.isEmpty()||!semantics.closedValue.isEmpty();
                if((type=="single_point"&&explicitValues) || (type=="double_point"&&(!explicitValues||!((semantics.openValue=="off"&&semantics.closedValue=="on")||(semantics.openValue=="on"&&semantics.closedValue=="off")))) || (type=="enumeration"&&!explicitValues) || (type!="single_point"&&type!="double_point"&&type!="enumeration"))return invalid(QStringLiteral("SCREEN_PUBLICATION_POINT_SEMANTICS_INVALID"));
                scene=screens::resolveCollectorPointSemantics(scene,ref.pointId,QJsonDocument::fromJson(project::encodeSinglePointStateSemantics(semantics)).object());
            }
        }
        if(!screens::collectorPublishReady(scene))return DbResult<void>::failure({DbErrorCode::InvalidData,QStringLiteral("集电画面仍有未绑定设备或未确认的分合映射"),QStringLiteral("SCREEN_PUBLICATION_NOT_READY"),false});
    }
    sceneQuery.finish();
    QDeadlineTimer deadline(modelJson.size()>8*1024*1024 ? project::LargeForwardingBudgetMillis : project::NormalForwardingBudgetMillis);
    if (!project::isForwardingIdentifier(projectId)
        || !project::isForwardingIdentifier(revisionId)
        || (!nodeId.isEmpty() && !project::isForwardingIdentifier(nodeId))
        || modelJson.isEmpty() || modelJson.size() > project::MaximumForwardRuntimeModelBytes)
        return invalid(QStringLiteral("FORWARDING_ARTIFACT_INPUT_INVALID"));
    const auto candidateDocument = QJsonDocument::fromJson(modelJson.toByteArray());
    if (!candidateDocument.isObject())
        return invalid(QStringLiteral("FORWARDING_ARTIFACT_JSON_INVALID"));
    const auto candidate = candidateDocument.object();
    if (candidate.value(QStringLiteral("points")).toArray().size() > 400000
        || candidate.value(QStringLiteral("channels")).toArray().size() > 384
        || candidate.value(QStringLiteral("bindings")).toArray().size() > 400000
        || candidate.value(QStringLiteral("mappings")).toArray().size() > project::MaximumForwardingMappings
        || candidate.value(QStringLiteral("mappingGroups")).toArray().size() > project::MaximumForwardingMappings
        || candidate.value(QStringLiteral("forwardRules")).toArray().size() > project::MaximumForwardingMappings)
        return invalid(QStringLiteral("FORWARDING_ARTIFACT_LIMIT_EXCEEDED"));
    integration::forward_::FrameworkAppRuntimeModelValidator validator;
    const auto nativeValidation = validator.validate(modelJson);
    if (!nativeValidation.valid)
        return invalid(QStringLiteral("FORWARDING_ARTIFACT_NATIVE_INVALID"));

    const auto calculationsValid=validateCalculationReferences(database,projectId,revisionId);if(!calculationsValid)return calculationsValid;
    const auto calculatedAlarmsValid=validateCalculatedAlarmReferences(database,projectId,revisionId);if(!calculatedAlarmsValid)return calculatedAlarmsValid;
    const auto referencesValid = validateForwardingReferences(database, projectId, revisionId);
    if (!referencesValid) return referencesValid;
    if (deadline.hasExpired()) return forwarding_private::timedOut();
    QSqlQuery configurationQuery(database);
    configurationQuery.prepare(QStringLiteral(
        "SELECT configuration_json FROM project_forwarding_configs "
        "WHERE revision_id=? FOR UPDATE"));
    configurationQuery.addBindValue(revisionId.toString());
    if (!configurationQuery.exec())
        return unavailable(QStringLiteral("MYSQL_FORWARDING_ARTIFACT_CONFIGURATION_FAILED"));
    project::ForwardingConfiguration configuration;
    configuration.projectId = projectId.toString();
    if (configurationQuery.next()
        && !project::decodeForwardingConfiguration(configurationQuery.value(0).toByteArray(),
            &configuration))
        return invalid(QStringLiteral("FORWARDING_ARTIFACT_CONFIGURATION_INVALID"));
    if (configurationQuery.lastError().isValid())
        return unavailable(QStringLiteral("MYSQL_FORWARDING_ARTIFACT_CONFIGURATION_FAILED"));
    configurationQuery.finish();

    // Only this node's active destinations need a projection. The full stored
    // configuration and all its references were already checked above.
    project::ForwardingConfiguration selected;
    selected.projectId = configuration.projectId;
    QSet<QString> selectedDestinations, sourcePointIds;
    for (const auto &destination : configuration.destinations) {
        if (!destination.enabled || (!nodeId.isEmpty() && destination.nodeId != nodeId))
            continue;
        selectedDestinations.insert(destination.destinationId);
        selected.destinations.append(destination);
    }
    for (const auto &mapping : configuration.mappings) {
        if (!mapping.enabled || !selectedDestinations.contains(mapping.destinationId)) continue;
        selected.mappings.append(mapping);
        sourcePointIds.insert(mapping.sourcePointId);
    }
    Outgoing expectedOutgoing;
    if (sourcePointIds.isEmpty()) {
        if (!selectedDestinations.isEmpty())
            return invalid(QStringLiteral("MODEL_FORWARD_DESTINATION_HAS_NO_ENABLED_MAPPINGS"));
        if (!equal(outgoing(candidate), expectedOutgoing))
            return invalid(QStringLiteral("FORWARDING_ARTIFACT_AUTHORITY_MISMATCH"));
        return DbResult<void>::success();
    }

    integration::forward_::RuntimeModelSource source;
    source.projectId = projectId.toString();
    QSqlQuery calculations(database);calculations.prepare(QStringLiteral("SELECT configuration_json FROM project_calculation_configs WHERE revision_id=? FOR UPDATE"));calculations.addBindValue(revisionId.toString());
    if(!calculations.exec())return unavailable(QStringLiteral("MYSQL_FORWARDING_ARTIFACT_CALCULATIONS_FAILED"));
    if(calculations.next())source.calculationJson=calculations.value(0).toByteArray();calculations.finish();
    source.forwardingConfigurationJson = project::encodeForwardingConfiguration(selected);
    if (source.forwardingConfigurationJson.isEmpty())
        return invalid(QStringLiteral("FORWARDING_ARTIFACT_CONFIGURATION_INVALID"));

    // Read the complete channel ID namespace for collision checks. Incoming
    // non-IEC104 channels do not participate in this native projection; retain
    // their IDs as inactive placeholders so Observe uploads remain supported.
    QSet<QString> activeMmsChannels;
    QSqlQuery channelQuery(database);
    channelQuery.prepare(QStringLiteral(
        "SELECT channel_id,node_id,enabled,channel_role,protocol_id,protocol_config "
        "FROM project_channels WHERE revision_id=? "
        "ORDER BY channel_id FOR UPDATE"));
    channelQuery.addBindValue(revisionId.toString());
    if (!channelQuery.exec())
        return unavailable(QStringLiteral("MYSQL_FORWARDING_ARTIFACT_CHANNELS_FAILED"));
    while (channelQuery.next()) {
        if (deadline.hasExpired()) return forwarding_private::timedOut();
        if (source.channels.size() >= 256)
            return invalid(QStringLiteral("FORWARDING_ARTIFACT_CHANNEL_LIMIT"));
        integration::forward_::RuntimeIec104ChannelSource channel;
        channel.channelId = channelQuery.value(0).toString();
        channel.nodeId = channelQuery.value(1).toString();
        channel.name = channel.channelId;
        channel.protocolId = channelQuery.value(4).toString();
        if(channel.protocolId=="iec61850" && channelQuery.value(2).toBool())activeMmsChannels.insert(channel.channelId);
        channel.enabled = channel.protocolId == QStringLiteral("iec104")
            && channelQuery.value(2).toInt() == 1;
        project::ChannelRole role;
        if (!project::parseChannelRole(channelQuery.value(3).toString(), &role))
            return invalid(QStringLiteral("FORWARDING_ARTIFACT_CHANNEL_RECORD_INVALID"));
        channel.acquisitionRole = role != project::ChannelRole::Forward;
        if (channel.protocolId == QStringLiteral("iec104")
            && !channelQuery.value(5).isNull()) {
            project::Iec104ClientSettings settings;
            if (!project::decodeIec104ClientSettings(channelQuery.value(5).toString().toUtf8(),
                    &settings))
                return invalid(QStringLiteral("FORWARDING_ARTIFACT_CHANNEL_RECORD_INVALID"));
            channel.configured = true;
            channel.remoteAddress = settings.remoteAddress;
            channel.port = settings.port;
            channel.localAddress = settings.localAddress;
            channel.commonAddress = settings.commonAddress;
            channel.stationTimeZone = settings.stationTimeZone;
            channel.autoReconnect = settings.autoReconnect;
            channel.reconnectIntervalMs = settings.reconnectIntervalMs;
            channel.automaticGeneralInterrogation = settings.automaticGeneralInterrogation;
        }
        source.channels.append(std::move(channel));
    }
    if (channelQuery.lastError().isValid())
        return unavailable(QStringLiteral("MYSQL_FORWARDING_ARTIFACT_CHANNELS_FAILED"));
    channelQuery.finish();
    // Include the complete stable point/binding namespace in collision checks.
    // Incoming MMS points without IEC104 bindings are projected as inactive
    // here and retained in uploaded Observe models by the subset comparison.
    constexpr qsizetype batchSize = 256;
    // Bind a non-null empty string: a default QString becomes SQL NULL and
    // point_id > NULL would silently return no first page in QMYSQL.
    QString afterPointId = QStringLiteral("");
    QSet<QString> foundSourcePoints;
    for (;;) {
        if (deadline.hasExpired()) return forwarding_private::timedOut();
        QSqlQuery pointQuery(database);
        pointQuery.prepare(QStringLiteral(
            "SELECT point_id,point_type,point_name,unit,iec104_inputs FROM logical_points "
            "WHERE revision_id=? AND point_id>? ORDER BY point_id LIMIT 256 FOR UPDATE"));
        pointQuery.addBindValue(revisionId.toString());
        pointQuery.addBindValue(afterPointId);
        if (!pointQuery.exec())
            return unavailable(QStringLiteral("MYSQL_FORWARDING_ARTIFACT_POINTS_FAILED"));
        qsizetype found = 0;
        while (pointQuery.next()) {
            ++found;
            if (deadline.hasExpired()) return forwarding_private::timedOut();
            if (source.points.size() == 40000) deadline.setRemainingTime(project::LargeForwardingBudgetMillis);
            if (source.points.size() >= project::MaximumForwardingMappings)
                return invalid(QStringLiteral("FORWARDING_ARTIFACT_POINT_LIMIT"));
            project::LogicalPoint point;
            point.projectId = projectId.toString();
            point.revisionId = revisionId.toString();
            point.pointId = pointQuery.value(0).toString();
            afterPointId = point.pointId;
            if (sourcePointIds.contains(point.pointId)) foundSourcePoints.insert(point.pointId);
            point.name = pointQuery.value(2).toString();
            point.unit = pointQuery.value(3).toString();
            if (!project::parseLogicalPointType(pointQuery.value(1).toString(), &point.type)
                || (!pointQuery.value(4).isNull()
                    && !project::decodeIec104InputBindings(pointQuery.value(4).toString().toUtf8(),
                        &point.iec104Inputs))
                || !project::validateLogicalPoint(point))
                return invalid(QStringLiteral("FORWARDING_ARTIFACT_POINT_RECORD_INVALID"));
            integration::forward_::RuntimePointSource projected;
            projected.pointId = point.pointId;
            projected.name = point.name;
            projected.unit = point.unit;
            projected.type = runtimeType(point.type);
            for (const auto &input : point.iec104Inputs)
                projected.inputs.append({input.bindingId, input.channelId,
                    input.ioa, input.typeId, input.enabled});
            source.points.append(std::move(projected));
        }
        if (pointQuery.lastError().isValid())
            return unavailable(QStringLiteral("MYSQL_FORWARDING_ARTIFACT_POINTS_FAILED"));
        if (found < batchSize) break;
    }
    if (foundSourcePoints != sourcePointIds)
        return invalid(QStringLiteral("FORWARDING_ARTIFACT_POINT_MISSING"));
    if (std::any_of(source.channels.cbegin(),source.channels.cend(),[](const auto &c){return c.protocolId=="iec61850";})) {
        QSqlQuery engineering(database);
        engineering.prepare("SELECT setup_json FROM project_engineering_setups WHERE revision_id=?");
        engineering.addBindValue(revisionId.toString());
        if(!engineering.exec())return unavailable("MMS_SETUP_READ_FAILED");
        if(engineering.next()){
            QJsonObject setup,origins;
            if(!project::decodeEngineeringSetup(engineering.value(0).toByteArray(),&setup)
                || !loadMmsEngineeringOrigins(database,revisionId,origins))return invalid("MMS_SETUP_INVALID");
            for(auto &channel:source.channels)if(channel.protocolId=="iec61850")
                channel.enabled=activeMmsChannels.contains(channel.channelId)
                    && std::any_of(origins.begin(),origins.end(),[&](const auto &v){return v.toObject()["channelId"]==channel.channelId;});
            project::applyMmsEngineeringSource(source,setup,origins);
        }
    }
    const auto built = integration::forward_::FrameworkAppRuntimeModelBuilder{}.build(source, nodeId);
    if (!built.valid()) return invalid(built.diagnosticCode);
    if (deadline.hasExpired()) return forwarding_private::timedOut();
    const auto expected = QJsonDocument::fromJson(built.modelJson).object();
    expectedOutgoing = outgoing(expected);
    if (!equal(outgoing(candidate), expectedOutgoing))
        return invalid(QStringLiteral("FORWARDING_ARTIFACT_AUTHORITY_MISMATCH"));

    // Identical output routes are insufficient if an uploaded model changes
    // where the source value comes from. Match every referenced trusted IEC104
    // point, enabled input binding, and native acquisition channel definition.
    const auto candidateChannels = indexed(candidate.value(QStringLiteral("channels")).toArray());
    const auto candidatePoints = indexed(candidate.value(QStringLiteral("points")).toArray());
    const auto candidateBindings = indexed(candidate.value(QStringLiteral("bindings")).toArray());
    const auto expectedChannels = indexed(expected.value(QStringLiteral("channels")).toArray());
    const auto expectedPoints = indexed(expected.value(QStringLiteral("points")).toArray());
    for (const auto &pointId : sourcePointIds) {
        if (!candidatePoints.contains(pointId)
            || candidatePoints.value(pointId) != expectedPoints.value(pointId))
            return invalid(QStringLiteral("FORWARDING_ARTIFACT_SOURCE_MISMATCH"));
    }
    for (const auto &value : expected.value(QStringLiteral("bindings")).toArray()) {
        const auto binding = value.toObject();
        if (binding.value(QStringLiteral("mode")).toInt(-1) != 0
            || !sourcePointIds.contains(binding.value(QStringLiteral("pointId")).toString()))
            continue;
        const auto bindingId = binding.value(QStringLiteral("id")).toString();
        const auto channelId = binding.value(QStringLiteral("channelId")).toString();
        if (!candidateBindings.contains(bindingId)
            || candidateBindings.value(bindingId) != binding
            || !candidateChannels.contains(channelId)
            || candidateChannels.value(channelId) != expectedChannels.value(channelId))
            return invalid(QStringLiteral("FORWARDING_ARTIFACT_SOURCE_MISMATCH"));
    }
    return DbResult<void>::success();
}

} // namespace powercommscada::persistence::mysql
