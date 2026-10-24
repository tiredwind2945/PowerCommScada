#pragma once
#include "powercommscada/alarm/ObservationMonoCheckpoint.h"
#include "ProjectPackageCodec.h"
namespace powercommscada::project {
class ObservationMonoHeadPackageCodec final {
public:
 static PackageParticipantDescriptor descriptor();
 static QByteArray encode(const alarm::ObservationMonoCheckpoint &);
 static bool decode(QByteArrayView,ProjectPackageImportMode,std::optional<alarm::ObservationMonoCheckpoint> *,QString *error=nullptr);
};
class ObservationMonoBoundaryPackageCodec final {
public:
 static PackageParticipantDescriptor descriptor();
 static QByteArray encode(const alarm::ObservationMonoBoundary &);
 static bool decode(QByteArrayView,ProjectPackageImportMode,std::optional<alarm::ObservationMonoBoundary> *,QString *error=nullptr);
};
}
