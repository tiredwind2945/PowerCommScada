#pragma once

#include "powercommscada/project/PublicationTask.h"
#include "powercommscada/project/ProjectPackageCodec.h"

#include <optional>

namespace powercommscada::project {

class PublicationTaskPackageCodec
{
public:
    static constexpr quint32 SchemaVersion = 3;
    static PackageParticipantDescriptor descriptor();
    static QByteArray encode(const PublicationTask &task);
    static bool decode(QByteArrayView payload, ProjectPackageImportMode mode,
                       std::optional<PublicationTask> *task,
                       QString *error = nullptr);
};

} // namespace powercommscada::project
