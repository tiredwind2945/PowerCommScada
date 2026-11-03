#pragma once
#include "powercommscada/project/ProjectPackageCodec.h"
#include "powercommscada/realtime/PartitionCheckpointRecord.h"
namespace powercommscada::project {
class PartitionCheckpointPackageCodec final {
public:
    static PackageParticipantDescriptor descriptor() {
        return {QStringLiteral("realtime.partitionCheckpoints"), QStringLiteral("realtime"), 1,
            {QStringLiteral("project.metadata"), QStringLiteral("project.revisions")}, {PackageCoverage::FullBackup}, 50};
    }
    static QByteArray encode(const realtime::PartitionCheckpointRecord &r) { return realtime::encodePartitionCheckpointRecord(r); }
    static bool decode(QByteArrayView bytes, ProjectPackageImportMode mode,
                       std::optional<realtime::PartitionCheckpointRecord> *out) {
        realtime::PartitionCheckpointRecord r;
        if (!out || !realtime::decodePartitionCheckpointRecord(bytes, &r)) return false;
        if (mode == ProjectPackageImportMode::BackupRestore) *out = std::move(r); else out->reset();
        return true;
    }
};
}
