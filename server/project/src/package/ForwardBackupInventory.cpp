#include "powercommscada/project/ForwardBackupInventory.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QSet>

namespace powercommscada::project {
namespace {
bool fail(QString *error, const char *code)
{
    if (error) *error = QString::fromLatin1(code);
    return false;
}
}

bool validateForwardBackupInventory(const ForwardBackupInventory &inventory, QString *error)
{
    if (error) error->clear();
    const auto &project = inventory.project;
    const auto &revision = inventory.revision;
    const auto &setup = inventory.setup;
    if (!validateProject(project) || !validateProjectRevision(revision)
        || revision.projectId != project.projectId
        || setup.projectId != project.projectId || setup.revisionId != revision.revisionId
        || !validateEngineeringSetupRecord(setup))
        return fail(error, "FORWARD_BACKUP_SCOPE_INVALID");
    QJsonObject setupObject;
    if (!decodeEngineeringSetup(setup.setupJson, &setupObject)
        || setupObject.value("scheme").toString() != (inventory.auxiliary ? u"auxiliary" : u"forward"))
        return fail(error, "FORWARD_BACKUP_SCHEME_INVALID");
    if (inventory.points.size() > MaximumForwardEngineeringRows
        || inventory.baselines.size() > MaximumForwardEngineeringRows)
        return fail(error, "FORWARD_BACKUP_POINT_LIMIT");

    QSet<QString> channels;
    for (const auto &channel : inventory.channels) {
        if (!validateChannel(channel) || channel.projectId != project.projectId
            || channel.revisionId != revision.revisionId || channels.contains(channel.channelId))
            return fail(error, "FORWARD_BACKUP_CHANNEL_INVALID");
        channels.insert(channel.channelId);
    }
    QSet<QString> points;
    for (const auto &point : inventory.points) {
        if (!validateLogicalPoint(point) || point.projectId != project.projectId
            || point.revisionId != revision.revisionId || points.contains(point.pointId))
            return fail(error, "FORWARD_BACKUP_POINT_INVALID");
        for (const auto &input : point.iec104Inputs)
            if (!channels.contains(input.channelId))
                return fail(error, "FORWARD_BACKUP_INPUT_CHANNEL_MISSING");
        points.insert(point.pointId);
    }
    QSet<QString> baselines;
    QSet<QByteArray> baselineSources;
    for (const auto &baseline : inventory.baselines) {
        if (!validateEngineeringPointBaseline(baseline) || baseline.projectId != project.projectId
            || baseline.revisionId != revision.revisionId || baselines.contains(baseline.pointId))
            return fail(error, "FORWARD_BACKUP_BASELINE_INVALID");
        if (!points.contains(baseline.pointId)
            || !channels.contains(baseline.origin.value("channelId").toString()))
            return fail(error, "FORWARD_BACKUP_BASELINE_REFERENCE_MISSING");
        const auto sourceKey = engineeringBaselineSourceKey(baseline.origin);
        if (baselineSources.contains(sourceKey))
            return fail(error, "FORWARD_BACKUP_BASELINE_SOURCE_DUPLICATE");
        baselineSources.insert(sourceKey);
        baselines.insert(baseline.pointId);
    }
    const auto generated = setupObject.value("generated").toObject();
    if (generated.contains("pointStorage")
        && generated.value("pointStorage").toObject().value("count").toInteger(-1)
            != inventory.baselines.size())
        return fail(error, "FORWARD_BACKUP_BASELINE_COUNT_MISMATCH");
    if (inventory.forwarding) {
        const auto &record = *inventory.forwarding;
        ForwardingConfiguration configuration;
        if (record.projectId != project.projectId || record.revisionId != revision.revisionId
            || !record.rowVersion || !validateForwardingConfigurationRecord(record)
            || !decodeForwardingConfiguration(record.configurationJson, &configuration))
            return fail(error, "FORWARD_BACKUP_FORWARDING_INVALID");
        for (const auto &mapping : configuration.mappings)
            if (!points.contains(mapping.sourcePointId))
                return fail(error, "FORWARD_BACKUP_MAPPING_POINT_MISSING");
        for (const auto &range : configuration.iec104Ranges)
            if (!channels.contains(range.sourceChannelId))
                return fail(error, "FORWARD_BACKUP_RANGE_CHANNEL_MISSING");
    }
    equipment::EquipmentDirectory directory;
    directory.projectId = project.projectId;
    if (inventory.directory) {
        const auto &record = *inventory.directory;
        if (record.projectId != project.projectId || record.revisionId != revision.revisionId
            || !record.rowVersion || !equipment::validateEquipmentDirectoryRecord(record)
            || !equipment::decodeEquipmentDirectory(record.directoryJson, &directory))
            return fail(error, "FORWARD_BACKUP_DIRECTORY_INVALID");
        for (const auto &reference : equipment::equipmentPointReferences(directory))
            if (!points.contains(reference.pointId)) return fail(error, "FORWARD_BACKUP_DIRECTORY_POINT_MISSING");
    }
    if (!auxiliarySiteReferences(setupObject.value("auxiliarySites").toObject(),directory))
        return fail(error, "AUXILIARY_SITE_BINDING_INVALID");
    if (inventory.assignments) {
        const auto &record = *inventory.assignments;
        if (!inventory.directory || record.projectId != project.projectId || record.revisionId != revision.revisionId
            || !record.rowVersion || record.assignments.size() > equipment::MaximumPublishedScopePoints)
            return fail(error, "FORWARD_BACKUP_ASSIGNMENTS_INVALID");
        QSet<QString> assigned;
        for (qsizetype offset=0; offset<record.assignments.size(); offset+=500) {
            equipment::PointAssignmentRecord segment{record.projectId,record.revisionId,record.rowVersion,record.assignments.mid(offset,500)};
            if (!equipment::validatePointAssignments(segment,directory,points))
                return fail(error, "FORWARD_BACKUP_ASSIGNMENTS_INVALID");
            for (const auto &item : segment.assignments) {
                if (assigned.contains(item.pointId)) return fail(error, "FORWARD_BACKUP_ASSIGNMENTS_INVALID");
                assigned.insert(item.pointId);
            }
        }
    }
    if (inventory.auxiliary) {
        const auto &aux = *inventory.auxiliary;
        QSet<QString> screenIds, deviceIds;
        for (const auto &device : directory.equipment) deviceIds.insert(device.equipmentId);
        qsizetype screenBytes = 0;
        for (const auto &screen : aux.screens) {
            screenBytes += screen.sceneJson.size();
            QJsonObject scene;
            if (screenBytes > screens::MaximumScreenListBytes || screenIds.contains(screen.screenId)
                || screen.projectId != project.projectId || screen.revisionId != revision.revisionId
                || !screens::validateScreenSceneRecord(screen) || !screens::decodeScreenScene(screen.sceneJson, &scene)
                || !screens::validateScreenEquipmentReferences(scene, directory))
                return fail(error, "AUXILIARY_BACKUP_SCREEN_INVALID");
            for (const auto &item : scene.value("elements").toArray()) {
                const auto element = item.toObject();
                if (element.contains("panel") || element.contains("displayRules") || element.contains("electrical")
                    || element.contains("modelRef") || element.contains("primaryRef"))
                    return fail(error, "AUXILIARY_BACKUP_SCREEN_INVALID");
            }
            for (const auto &binding : screens::screenPointReferences(scene))
                if (!points.contains(binding.pointId)) return fail(error, "AUXILIARY_BACKUP_SCREEN_POINT_MISSING");
            screenIds.insert(screen.screenId);
        }
        if (screenIds.size() > screens::MaximumRevisionScreens || !alarm::validateAlarmRuleDependencies(aux.alarms))
            return fail(error, "AUXILIARY_BACKUP_DIRECTORY_INVALID");
        QHash<QString, rules::CalculationResult> outputs;
        if (aux.calculations) {
            const auto &record = *aux.calculations;
            CalculationConfiguration config;
            if (record.projectId != project.projectId || record.revisionId != revision.revisionId
                || !validateCalculationConfigurationRecord(record) || !decodeCalculationConfiguration(record.configurationJson, &config))
                return fail(error, "AUXILIARY_BACKUP_CALCULATIONS_INVALID");
            for (const auto &definition : config.definitions) {
                if (!points.contains(definition.pointId)) return fail(error, "AUXILIARY_BACKUP_CALCULATION_POINT_MISSING");
                for (const auto &input : definition.inputs)
                    if (!points.contains(input.pointId)) return fail(error, "AUXILIARY_BACKUP_CALCULATION_POINT_MISSING");
            }
            outputs = rules::Calculations::evaluate(config, {}, 0, {});
        }
        for (const auto &entry : aux.alarms) {
            const auto &rule = entry.rule;
            if (!alarm::validateAlarmRuleRecord(entry) || rule.projectId != project.projectId
                || rule.configRevision != revision.revisionId || !points.contains(rule.pointId)
                || (!rule.calculation && !channels.contains(rule.channelId)))
                return fail(error, "AUXILIARY_BACKUP_RULE_INVALID");
            if (rule.calculation) {
                const auto output = outputs.constFind(rule.pointId);
                if (output == outputs.cend() || output->definitionSha256 != rule.calculation->definitionSha256)
                    return fail(error, "AUXILIARY_BACKUP_RULE_CALCULATION_MISMATCH");
                QSet<QString> dependencies(output->dependencies.cbegin(), output->dependencies.cend());
                dependencies.remove(rule.pointId);
                if (dependencies != QSet<QString>(rule.calculation->dependencies.cbegin(), rule.calculation->dependencies.cend()))
                    return fail(error, "AUXILIARY_BACKUP_RULE_CALCULATION_MISMATCH");
            }
        }
        if (aux.controls) {
            const auto &set = *aux.controls;
            if (!control::validateControlTargetSet(set) || set.projectId != project.projectId || set.revisionId != revision.revisionId)
                return fail(error, "AUXILIARY_BACKUP_CONTROL_INVALID");
            for (const auto &target : set.targets) {
                if ((!target.equipmentId.isEmpty() && !deviceIds.contains(target.equipmentId))
                    || (!target.pointId.isEmpty() && !points.contains(target.pointId))
                    || (target.feedback && !points.contains(target.feedback->pointId))
                    || (target.protocolControl && !channels.contains(target.protocolControl->channelId)))
                    return fail(error, "AUXILIARY_BACKUP_CONTROL_REFERENCE_INVALID");
                for (const auto &permit : target.permissives)
                    if (!points.contains(permit.pointId)) return fail(error, "AUXILIARY_BACKUP_CONTROL_REFERENCE_INVALID");
            }
        }
    }
    return true;
}
} // namespace powercommscada::project
