#pragma once

#include "powercommscada/project/CalculationConfiguration.h"
#include "powercommscada/project/ProjectPackageCodec.h"
#include <optional>

namespace powercommscada::project {

/// FullBackup retains receipts as immutable evidence. A project import or clone
/// cannot restore an old actor's operation as a successful new write.
class CalculationOperationPackageCodec final
{
public:
    static constexpr quint32 SchemaVersion = 1;
    static PackageParticipantDescriptor descriptor();
    static QByteArray encode(const CalculationOperationRecord &record);
    static bool decode(QByteArrayView payload, ProjectPackageImportMode mode,
                       std::optional<CalculationOperationRecord> *record, QString *error = nullptr);
};

}  // namespace powercommscada::project
