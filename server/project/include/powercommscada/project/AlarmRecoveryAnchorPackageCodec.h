#pragma once
#include "powercommscada/alarm/AlarmRecoveryAnchorRecord.h"
#include "powercommscada/project/ProjectPackageCodec.h"
#include <optional>
namespace powercommscada::project {
class AlarmRecoveryAnchorPackageCodec final {
public:
    static constexpr quint32 SchemaVersion=1;
    static PackageParticipantDescriptor descriptor();
    static QByteArray encode(const alarm::AlarmRecoveryAnchorRecord &);
    static bool decode(QByteArrayView,ProjectPackageImportMode,
        std::optional<alarm::AlarmRecoveryAnchorRecord> *,QString *error=nullptr);
};
} // namespace powercommscada::project
