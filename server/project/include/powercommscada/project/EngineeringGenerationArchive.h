#pragma once
#include "powercommscada/project/EngineeringGenerationOperation.h"
#include "powercommscada/project/EngineeringSetup.h"
#include "powercommscada/project/ProjectPackageCodec.h"
#include <optional>

namespace powercommscada::project {
// Historical evidence only. Decoding does not install an operation, issue an
// epoch, or authorize execution. In particular, the archived epoch is not the
// target's current epoch and cannot fence requests lost after an old backup.
struct EngineeringGenerationArchive {
    EngineeringGenerationBinding binding;
    EngineeringGenerationState state;
    EngineeringGenerationTerminal terminal;
};
class EngineeringGenerationArchiveCodec final {
public:
    // Candidate only: do not add to the production registry until matching
    // migration, consistent snapshot coverage and recovery validation exist.
    static PackageParticipantDescriptor candidateDescriptor();
    static QByteArray encode(const EngineeringGenerationOperation &, PackageCoverage);
    static bool decode(QByteArrayView, ProjectPackageImportMode,
                       std::optional<EngineeringGenerationArchive> *, QString *error = nullptr);
    // Candidate snapshot check only. All arguments must come from one
    // consistent DB snapshot; this does not establish snapshot completeness.
    static bool validateSnapshotEvidence(const EngineeringGenerationOperation &,
        QStringView revisionOwnerProjectId, const std::optional<EngineeringOperationRecord> &receipt);
};
}
