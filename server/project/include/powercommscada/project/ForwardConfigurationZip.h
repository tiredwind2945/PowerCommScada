#pragma once
#include "powercommscada/project/ForwardConfigurationCapture.h"

namespace powercommscada::project {

// Snapshot completeness and authorization remain the caller's responsibility;
// reading validates the archive but does not install or publish configuration.
bool writeForwardConfigurationZip(QStringView path, const ForwardBackupInventory &,
    const ForwardConfigurationCaptureMetadata &, const ForwardConfigurationCaptureControl &,
    QString *error = nullptr);
bool readForwardConfigurationZip(QIODevice &, const ForwardConfigurationCaptureControl &,
    ForwardBackupInventory *, QString *error = nullptr, QDateTime *snapshotTimeUtc = nullptr);

} // namespace powercommscada::project
