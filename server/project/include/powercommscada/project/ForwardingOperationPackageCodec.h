#pragma once

#include "powercommscada/project/ForwardingConfiguration.h"
#include "powercommscada/project/ProjectPackageCodec.h"
#include <optional>

namespace powercommscada::project {

/// FullBackup retains receipts as immutable evidence. A project import or clone
/// cannot restore an old actor's operation as a successful new write.
class ForwardingOperationPackageCodec final
{
public:
    static constexpr quint32 SchemaVersion = 1;
    static PackageParticipantDescriptor descriptor();
    static QByteArray encode(const ForwardingOperationRecord &record);
    static bool decode(QByteArrayView payload, ProjectPackageImportMode mode,
                       std::optional<ForwardingOperationRecord> *record, QString *error = nullptr);
};

}  // namespace powercommscada::project
