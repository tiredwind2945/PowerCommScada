#pragma once
#include "powercommscada/project/PackageJob.h"
#include "powercommscada/project/ProjectPackageCodec.h"
#include <optional>

namespace powercommscada::project {
class PackageJobPackageCodec {
public:
    static constexpr quint32 SchemaVersion = 2;
    static constexpr qsizetype MaximumRecordBytes = 8192;
    static PackageParticipantDescriptor descriptor();
    static QByteArray encode(const PackageJob &job);
    static QByteArray encode(const PackageJobArchive &archive);
    // Always an inert historical value; never PackageJob or artifact ownership.
    static bool decode(QByteArrayView payload, ProjectPackageImportMode mode,
                       std::optional<PackageJobArchive> *archive, QString *error = nullptr);
};
}
