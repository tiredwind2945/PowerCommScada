#pragma once

#include "powercommscada/persistence/DbContracts.h"
#include "powercommscada/project/PackageJob.h"
#include <optional>
#include <QVector>

namespace powercommscada::project {

struct PackageJobArtifactReference {
    OwnedPackageArtifactRef artifact;
    PackageJobState state = PackageJobState::Uploaded;
};

class IPackageJobRepository {
public:
    virtual ~IPackageJobRepository() = default;
    // The service must freshly authorize even when this returns an existing job.
    virtual persistence::DbResult<PackageJob> createUploaded(const PackageJobCreate &) = 0;
    // Owner is part of the query; an opaque job ID alone confers no access.
    virtual persistence::DbResult<std::optional<PackageJob>> find(
        QStringView jobId, QStringView actorId) = 0;
    virtual persistence::DbResult<PackageJob> transition(const PackageJobTransition &) = 0;
    // Single-instance startup only; never resumes a workflow or touches artifacts.
    virtual persistence::DbResult<quint64> reconcileInterrupted() = 0;
    // Startup only, after reconciliation. Bounded authoritative references;
    // failure must prevent orphan deletion and workflow startup.
    virtual persistence::DbResult<QVector<PackageJobArtifactReference>> retainedArtifacts(
        quint32 maximum) = 0;
};

} // namespace powercommscada::project
