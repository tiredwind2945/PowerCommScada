#pragma once

#include "powercommscada/project/PackageParticipantRegistry.h"

namespace powercommscada::project {

/// Complete descriptors for currently persisted product entities. Record
/// readers/writers bind to these identities; descriptors alone do not export.
QVector<PackageParticipantDescriptor> productionPackageParticipantDescriptors();
quint32 productionPackageParticipantSchemaVersion(const PackageParticipantDescriptor &descriptor,
                                                 quint32 sourceSchemaVersion);
bool registerProductionPackageParticipants(PackageParticipantRegistry *registry,
                                           QString *error = nullptr);

} // namespace powercommscada::project
