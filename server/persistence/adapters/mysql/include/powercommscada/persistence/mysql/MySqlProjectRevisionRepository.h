#pragma once

#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"
#include "powercommscada/project/IProjectRevisionRepository.h"
#include "powercommscada/project/RuntimeBundleArtifact.h"

#include <memory>
#include "powercommscada/project/DraftArtifactWorker.h"
#include "powercommscada/equipment/EquipmentScope.h"

namespace powercommscada::persistence::mysql {

class MySqlProjectRevisionRepository final
    : public project::IProjectRevisionRepository
{
public:
    ~MySqlProjectRevisionRepository() override;
    MySqlProjectRevisionRepository(const MySqlProjectRevisionRepository &) = delete;
    MySqlProjectRevisionRepository &operator=(
        const MySqlProjectRevisionRepository &) = delete;

    static DbResult<std::unique_ptr<MySqlProjectRevisionRepository>> connect(
        const MySqlProbeConfig &config, QStringView password);

    DbResult<project::ProjectRevision> createDraft(
        const project::ProjectRevision &candidate,
        quint64 expectedProjectRowVersion,
        quint64 expectedBaseRowVersion) override;
    DbResult<std::optional<project::ProjectRevision>> findById(
        QStringView revisionId) override;
    DbResult<std::optional<project::ProjectRevision>> latestForProject(
        QStringView projectId) override;
    DbResult<project::DraftRevisionPage> listCurrentDrafts(
        QStringView projectId, quint64 beforeRevisionNumber = 0,
        int limit = 50) override;
    DbResult<void> checkGraphPublication(
        QStringView projectId, QStringView revisionId, quint64 expectedRevisionRowVersion);
    DbResult<std::optional<project::ProjectRevision>> graphVersion(
        QStringView projectId, QStringView revisionId);
    DbResult<project::GraphVersionPage> graphVersions(
        QStringView projectId, quint64 beforeRevisionNumber = 0) override;
    DbResult<project::ProjectRevision> restoreGraphVersion(
        const project::GraphRestoreRequest &, std::function<bool()> authorize) override;
    DbResult<project::DraftRuntimeModelSource> loadDraftRuntimeModelSource(
        QStringView revisionId) override;
    DbResult<project::DraftRuntimeModelSource> loadDraftRealtimeBundleSource(
        QStringView revisionId) override;
    DbResult<project::DraftRuntimeModelSource> loadDraftSourcePage(
        QStringView revisionId, const project::DraftSourcePageRequest &);
    DbResult<project::ProjectRevision> updateDraftNote(
        QStringView revisionId, quint64 expectedRowVersion,
        QStringView changeNote) override;
    DbResult<project::ProjectRevision> saveDraftForwardRuntimeModel(
        QStringView revisionId, quint64 expectedRowVersion,
        QByteArrayView modelJson) override;

    // Builds only from the frozen draft; callers cannot supply model bytes.
    DbResult<project::RuntimeBundleArtifact> prepareRuntimeBundle(
        QStringView revision, quint64 expectedDraftVersion, QStringView node,
        quint64 expectedArtifactVersion, const equipment::ScopeAuthorization *actor = nullptr,
        qsizetype pointsPerPartition = PowerComm::ForwardWire::RuntimePartitionLimits::ExtendedPointsPerPartition);
    DbResult<project::DraftArtifactVersions> runtimeBundleVersions(
        QStringView project, QStringView revision, QStringView node, bool bundleAvailable = false);
    DbResult<std::optional<project::RuntimeBundleArtifact>> runtimeBundle(
        QStringView revision, QStringView node);

private:
    class Impl;
    DbResult<project::ProjectRevision> createDraftInternal(
        const project::ProjectRevision &, quint64, quint64,
        const project::GraphRestoreRequest *, const std::function<bool()> &);
    DbResult<project::GraphVersionPage> listVersions(
        QStringView projectId, quint64 beforeRevisionNumber, int limit, bool includePublished);
    DbResult<project::DraftRuntimeModelSource> loadRuntimeSource(
        QStringView revisionId, bool realtimeOnly, const project::DraftSourcePageRequest *page = nullptr);
    explicit MySqlProjectRevisionRepository(std::unique_ptr<Impl> impl);
    DbResult<std::optional<project::ProjectRevision>> findOne(
        QStringView column, QStringView value, bool latest);
    std::unique_ptr<Impl> m_impl;
};

}  // namespace powercommscada::persistence::mysql
