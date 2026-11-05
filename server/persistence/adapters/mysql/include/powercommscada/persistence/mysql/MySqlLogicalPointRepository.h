#pragma once

#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"
#include "powercommscada/project/ILogicalPointRepository.h"

#include <memory>
#include <QHash>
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
    DbResult<quint64> createBatchInDraft(const QVector<project::LogicalPoint> &,
        quint64 expectedRevisionRowVersion) override;
    DbResult<std::optional<project::LogicalPoint>> find(
        QStringView revisionId, QStringView pointId) override;
    DbResult<QList<project::LogicalPoint>> list(
        QStringView revisionId, QStringView afterPointId,
        QStringView channelId, int limit) override;
    DbResult<QList<project::LogicalPoint>> search(
        QStringView revisionId, QStringView afterPointId, QStringView text, int limit) override;
    DbResult<project::LogicalPoint> updateInDraft(
        const project::LogicalPoint &candidate,
        quint64 expectedRevisionRowVersion,
        quint64 expectedPointRowVersion) override;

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
        bool allowHistorical = false, const QStringList &selectedPoints = {});

    /// Immutable revision setting. Forward/unconfigured revisions default off;
    /// auxiliary/central default on. Read/format errors are not enabled.
    DbResult<bool> historyRecordingEnabled(QStringView revisionId);

private:
    class Impl;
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
        QStringView search, int limit);
    std::unique_ptr<Impl> m_impl;
};

}  // namespace powercommscada::persistence::mysql
