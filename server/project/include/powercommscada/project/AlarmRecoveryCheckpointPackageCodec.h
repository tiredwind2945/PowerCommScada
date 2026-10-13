#pragma once
#include "powercommscada/alarm/AlarmRecoveryCheckpointRecord.h"
#include "powercommscada/project/ProjectPackageCodec.h"
#include <optional>
namespace powercommscada::project {
class AlarmRecoveryCheckpointPackageCodec final {
public:
    static constexpr quint32 SchemaVersion=1;
    static PackageParticipantDescriptor descriptor();
    static QByteArray encode(const alarm::AlarmRecoveryCheckpointRecord &);
    static bool decode(QByteArrayView,ProjectPackageImportMode,
        std::optional<alarm::AlarmRecoveryCheckpointRecord> *,QString *error=nullptr);
};
} // namespace powercommscada::project
