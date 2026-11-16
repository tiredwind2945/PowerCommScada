#pragma once
#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"
#include "powercommscada/project/RuntimeCatalog.h"

namespace powercommscada::persistence::mysql {
class MySqlRuntimeCatalogRepository final : public project::IRuntimeCatalogRepository {
public:
    // A published logical point and its authoritative runtime metadata are
    // visited separately. Allow both representations of a 200,000 point
    // project, while keeping a fixed bound for the remaining metadata.
    static constexpr qsizetype MaximumMetadataRows = 524288;
    // Covers a 40,000-point acquisition draft plus per-target derived outputs.
    static constexpr qsizetype MaximumDistinctPoints = 200000;
    static constexpr qsizetype MaximumArtifacts = 64;
    static constexpr qint64 MaximumArtifactBytes = 256 * 1024 * 1024;
    static constexpr qint64 MaximumCalculationBytes = 64 * 1024 * 1024;
    static DbResult<std::unique_ptr<MySqlRuntimeCatalogRepository>> connect(
        const MySqlProbeConfig &config, QStringView password);
    ~MySqlRuntimeCatalogRepository() override;
    DbResult<QList<project::Project>> projects(QStringView afterProjectId, int limit) override;
    DbResult<project::RuntimeCatalogSnapshot> snapshot(QStringView projectId,
        project::RuntimeCatalogPurpose purpose) override;
    DbResult<std::optional<project::RuntimeCatalogSnapshot>> partitionPage(QStringView, QStringView, QStringView text = {}, QStringView exactPointId = {}) override;
    DbResult<project::RuntimeCatalogSnapshot> sourcePage(QStringView, QStringView, QStringView text = {}, QStringView pointKind = {}, QStringView channelKey = {}, QStringView destinationId = {}) override;
    DbResult<project::RuntimeCatalogSnapshot> sourceIndexPage(QStringView, QStringView, QStringView text = {}, QStringView pointKind = {}, QStringView channelKey = {}, QStringView destinationId = {}) override;
    DbResult<void> verifyBaseline(const project::Project &project) override;
private:
    DbResult<project::RuntimeCatalogSnapshot> readSourcePage(QStringView, QStringView, QStringView, QStringView, QStringView, QStringView, bool indexOnly);
    DbResult<project::RuntimeCatalogSnapshot> readSnapshot(QStringView, project::RuntimeCatalogPurpose,
        bool paged, QStringView after = {}, QStringView text = {}, QStringView exactPointId = {}, const QStringList *pointIds = nullptr);
    class Impl;
    explicit MySqlRuntimeCatalogRepository(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> m_impl;
};
}
