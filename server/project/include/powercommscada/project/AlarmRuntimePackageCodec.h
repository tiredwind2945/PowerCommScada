#pragma once

#include "powercommscada/alarm/AlarmRuntimeRecord.h"
#include "powercommscada/project/ProjectPackageCodec.h"

namespace powercommscada::project {

// Runtime state and immutable transitions participate in complete backups.
// Engineering import validates them then discards them; it never activates
// an occurrence or treats an archived value as a current observation.
class AlarmRuntimePackageCodec final
{
public:
    static constexpr quint32 SchemaVersion = 1;
    static PackageParticipantDescriptor stateDescriptor();
    static PackageParticipantDescriptor transitionDescriptor();
    static QByteArray encodeState(const alarm::AlarmRuntimeRecord &);
    static bool decodeState(QByteArrayView, ProjectPackageImportMode,
        std::optional<alarm::AlarmRuntimeRecord> *, QString *error = nullptr);
    static QByteArray encodeTransition(const alarm::AlarmTransitionRecord &);
    static bool decodeTransition(QByteArrayView, ProjectPackageImportMode,
        std::optional<alarm::AlarmTransitionRecord> *, QString *error = nullptr);
};
} // namespace powercommscada::project
