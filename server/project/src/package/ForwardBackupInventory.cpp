#include "powercommscada/project/ForwardBackupInventory.h"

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
        || setupObject.value("scheme").toString() != u"forward")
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
    if (inventory.directory) {
        const auto &record = *inventory.directory;
        if (record.projectId != project.projectId || record.revisionId != revision.revisionId
            || !record.rowVersion || !equipment::validateEquipmentDirectoryRecord(record)
            || !equipment::decodeEquipmentDirectory(record.directoryJson, &directory))
            return fail(error, "FORWARD_BACKUP_DIRECTORY_INVALID");
        for (const auto &reference : equipment::equipmentPointReferences(directory))
            if (!points.contains(reference.pointId)) return fail(error, "FORWARD_BACKUP_DIRECTORY_POINT_MISSING");
    }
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
    return true;
}
} // namespace powercommscada::project
