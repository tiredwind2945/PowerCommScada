#pragma once
#include "PackageSnapshotPrivate.h"
namespace powercommscada::persistence::mysql::package_snapshot {
void captureStorageImage(QSqlDatabase &, const QString &, const PackageSnapshotOptions &);
}
