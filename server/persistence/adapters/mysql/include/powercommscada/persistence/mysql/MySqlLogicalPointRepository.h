#pragma once

#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"
#include "powercommscada/project/ILogicalPointRepository.h"
#include "powercommscada/project/HistorySelection.h"
#include "powercommscada/project/IEngineeringSetupRepository.h"

#include <memory>
#include <functional>
#include <QHash>
#include <QSet>
#include "powercommscada/integration/forward/RuntimeModelValidator.h"

namespace powercommscada::persistence::mysql {

class MySqlLogicalPointRepository final : public project::ILogicalPointRepository
{
public:
    ~MySqlLogicalPointRepository() override;
    MySqlLogicalPointRepository(const MySqlLogicalPointRepository &) = delete;
    MySqlLogicalPointRepository &operator=(const MySqlLogicalPointRepository &) = delete;

    static DbResult<std::unique_ptr<MySqlLogicalPointRepository>> connect(
        const MySqlProbeConfig &config, QStringView password);

    DbResult<project::LogicalPoint> createInDraft(
        const project::LogicalPoint &candidate,
        quint64 expectedRevisionRowVersion) override;
    DbResult<project::LogicalPoint> createReferencedInDraft(const project::LogicalPoint &, quint64, QStringView referencePointId, quint64 expectedReferenceVersion, bool shiftGeneratedAddresses = false);
    DbResult<quint64> createBatchInDraft(const QVector<project::LogicalPoint> &,
        quint64 expectedRevisionRowVersion) override;
    DbResult<quint64> pasteInDraft(const QVector<project::LogicalPoint> &, quint64 expectedRevisionRowVersion,
        QStringView referencePointId, quint64 expectedReferenceVersion, const std::function<bool()> &authorize);
    DbResult<std::optional<project::LogicalPoint>> find(
        QStringView revisionId, QStringView pointId) override;
    DbResult<QList<project::LogicalPoint>> list(
        QStringView revisionId, QStringView afterPointId,
        QStringView channelId, int limit) override;
    DbResult<QList<project::LogicalPoint>> search(
        QStringView revisionId, QStringView afterPointId, QStringView text, int limit) override;
    DbResult<QList<project::LogicalPoint>> searchInChannel(
        QStringView revisionId, QStringView afterPointId, QStringView channelId, QStringView text, int limit);
    DbResult<project::LogicalPointPage> pageInChannel(QStringView revisionId,
        QStringView channelId, QStringView text, int pageNumber, int pageSize, bool lastPage = false, QStringView kind = {});
    DbResult<project::LogicalPoint> updateInDraft(
        const project::LogicalPoint &candidate,
        quint64 expectedRevisionRowVersion,
        quint64 expectedPointRowVersion) override;
    DbResult<quint64> deleteInDraft(QStringView projectId, QStringView revisionId,
        QStringView pointId, quint64 expectedRevisionRowVersion, quint64 expectedPointRowVersion,
        const std::function<bool()> &authorize = {});

    /// 只读投影：从已发布修订和节点通道取得快照预期点位归属。
    /// 不信任 Forward 自报的点表，调用方按工程/修订/节点缓存并在发布后刷新。
    DbResult<QHash<QString, project::Iec104InputBinding>> publishedInputBindings(
        QStringView projectId, QStringView revisionId, QStringView nodeId, bool allowHistorical = false,
        const QStringList &selectedPoints = {});
    DbResult<QHash<QString, integration::forward_::PublishedInputBinding>> publishedForwardInputBindings(
        QStringView projectId, QStringView revisionId, QStringView nodeId, bool allowHistorical = false,
        const QStringList &selectedPoints = {});
    /// 只返回当前已发布、该节点可信输入点的历史策略；缺省点不记录。
    DbResult<QHash<QString, history::HistoryRecordPolicy>> publishedHistoryPolicies(
        QStringView projectId, QStringView revisionId, QStringView nodeId,
        bool allowHistorical = false, const QStringList &selectedPoints = {}, bool eventConsumer = false);

    // Calculated samples retain their original revision even when retiring an
    // old inbox. A missing policy is filtered; a damaged point is rejected.
    struct CalculatedHistoryPolicies {
        QHash<QString, history::HistoryRecordPolicy> policies;
        QHash<QString, DbError> rejected;
    };
    static constexpr qsizetype MaximumCalculatedHistoryPointsPerRead = 32;
    DbResult<CalculatedHistoryPolicies> calculatedHistoryPolicies(
        QStringView projectId, QStringView revisionId, const QSet<QString> &pointIds);

    /// Immutable revision setting. Forward/unconfigured revisions default off;
    /// auxiliary/central default on. Read/format errors are not enabled.
    DbResult<QJsonObject> mmsEngineeringOrigins(QStringView revisionId);
    DbResult<bool> historyRecordingEnabled(QStringView revisionId);
    DbResult<bool> centralHistoryRevision(QStringView revisionId);

    /// Internal read-only preview: screen and point records are read in one
    /// repeatable-read snapshot. Caller must authorize the complete scope and
    /// revalidate the revision before acting on this result.
    DbResult<project::HistorySelectionPreview> previewHistorySelection(
        QStringView projectId, QStringView revisionId,
        const QMap<QString, history::HistoryRecordPolicy> &manualPolicies);
    /// Derive manual selections from the same snapshot's saved point policies.
    /// This does not itself enable historical recording or bypass authorization.
    DbResult<project::HistorySelectionPreview> previewStoredHistorySelection(
        QStringView projectId, QStringView revisionId);

    /// The caller must bind authorize to the current session and complete point
    /// scope. The operation receipt, audit and changes commit atomically. The
    /// digest is computed from canonical changes here; context.requestSha256
    /// is not used by this operation.
    DbResult<project::EngineeringWriteResult> updateHistoryPoliciesInDraft(
        QStringView projectId, QStringView revisionId, quint64 expectedRevisionRowVersion,
        const QMap<QString, std::optional<history::HistoryRecordPolicy>> &changes,
        const project::EngineeringWriteContext &context);

private:
    class Impl;
    DbResult<bool> readHistorySwitch(QStringView revisionId, bool &central);
    DbResult<project::LogicalPoint> createPointInDraft(const project::LogicalPoint &, quint64, QStringView, quint64, bool shiftGeneratedAddresses = false);
    DbResult<void> shiftGeneratedDraftAddresses(const project::LogicalPoint &point, const project::LogicalPoint &reference,
        quint32 insertedCount = 1);
    DbResult<quint64> insertDraftBatch(const QVector<project::LogicalPoint> &, quint64,
        QStringView referencePointId, quint64 expectedReferenceVersion, const std::function<bool()> &authorize);
    explicit MySqlLogicalPointRepository(std::unique_ptr<Impl> impl);
    DbResult<void> lockDraft(const project::LogicalPoint &point,
                             quint64 expectedRevisionRowVersion);
    DbResult<void> validateInputChannels(const project::LogicalPoint &point);
    DbResult<void> bumpRevision(QStringView revisionId,
                                quint64 expectedRevisionRowVersion);
    DbResult<project::LogicalPoint> finishWrite(QStringView revisionId,
                                                 QStringView pointId);
    DbResult<QList<project::LogicalPoint>> listFiltered(
        QStringView revisionId, QStringView afterPointId, QStringView channelId,
        QStringView search, int limit, qint64 offset = 0, QStringView kind = {});
    DbResult<project::HistorySelectionPreview> loadHistorySelection(
        QStringView projectId, QStringView revisionId,
        const QMap<QString, history::HistoryRecordPolicy> &manualPolicies, bool fromStoredPolicies);
    std::unique_ptr<Impl> m_impl;
};

}  // namespace powercommscada::persistence::mysql
