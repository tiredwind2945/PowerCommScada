#pragma once

#include "powercommscada/alarm/AlarmEventRecovery.h"
#include "powercommscada/project/ProjectPackageCodec.h"

namespace powercommscada::project {
class AlarmRecoveryPackageCodec final {
public:
    static constexpr quint32 SchemaVersion = 1;
    static PackageParticipantDescriptor descriptor();
    static QByteArray encode(const alarm::AlarmRecoveryStoredRecord &record);
    static bool decode(QByteArrayView bytes, ProjectPackageImportMode mode,
        std::optional<alarm::AlarmRecoveryStoredRecord> *record, QString *error = nullptr);
};
} // namespace powercommscada::project
