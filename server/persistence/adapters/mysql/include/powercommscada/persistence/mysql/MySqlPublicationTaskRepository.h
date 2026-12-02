#pragma once

#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"
#include "powercommscada/project/IPublicationTaskRepository.h"

#include <memory>

namespace powercommscada::equipment { struct ScopeAuthorization; }

namespace powercommscada::persistence::mysql {

class MySqlPublicationTaskRepository final : public project::IPublicationTaskRepository
{
public:
    ~MySqlPublicationTaskRepository() override;
    MySqlPublicationTaskRepository(const MySqlPublicationTaskRepository &) = delete;
    MySqlPublicationTaskRepository &operator=(const MySqlPublicationTaskRepository &) = delete;

    static DbResult<std::unique_ptr<MySqlPublicationTaskRepository>> connect(
        const MySqlProbeConfig &config, QStringView password);
    void rememberPumpObservationCapability(QStringView, QByteArrayView) override;
    void rememberScopeAuthorization(QStringView, const identity::CurrentSessionResult &) override;
    DbResult<project::PublicationRecoverySummary> reconcileInterrupted() override;
    DbResult<QHash<QString,QString>> activeRevisionsForPartitionRuntime(const QSet<QString> &) override;
    DbResult<QVector<project::PublicationTask>> committedPartitionTasks(const QSet<QString> &) override;
    DbResult<QHash<QString,QString>> readActiveRevisions(const QSet<QString> &,bool partitionRuntime);
    DbResult<QHash<QString, QString>> activeRevisions(
        const QSet<QString> &projectIds) override;
    DbResult<project::PublicationTask> createPending(
        QStringView publicationId, const project::NodeRuntimeArtifact &artifact,
        QStringView initiatedBy, QStringView expectedActualRevision,
        bool activationRequired) override;
    DbResult<project::PublicationTask> createPendingFromStored(
        const project::PublicationTaskCreationRequest &request,
        QStringView initiatedBy) override;
    DbResult<project::PublicationTask> createPendingFromStoredForDispatch(
        const project::PublicationTaskCreationRequest &request,
        QStringView initiatedBy) override;
    DbResult<project::PublicationTask> createPendingAuthorizedBounded(
        const project::PublicationTaskCreationRequest &request,
        const identity::CurrentSessionResult &session,
        const PowerComm::ForwardWire::RuntimeBundleBudget &budget) override;
    DbResult<project::PublicationSourceSummary> publicationSource(
        QStringView projectId, QStringView revisionId,
        QStringView nodeId) override;
    DbResult<std::optional<project::PublicationTask>> findCurrent(QStringView projectId) override;
    DbResult<std::optional<project::PublicationTask>> find(
        QStringView publicationId) override;
    DbResult<project::CurrentPublicationSource> loadCurrentSource(
        QStringView publicationId,
        project::PublicationTaskStatus expectedStatus =
            project::PublicationTaskStatus::PendingAuthorization) override;
    DbResult<project::CurrentPublicationSource> loadCurrentSourceBounded(
        QStringView publicationId, project::PublicationTaskStatus expectedStatus,
        const PowerComm::ForwardWire::RuntimeBundleBudget &budget) override;
    DbResult<project::CurrentPublicationSource> loadCurrentLegacyDispatchSource(
        QStringView publicationId, project::PublicationTaskStatus expectedStatus) override;
    DbResult<project::CurrentPublicationSource> loadCommittedBundleBounded(
        QStringView publicationId,
        const PowerComm::ForwardWire::RuntimeBundleBudget &budget) override;
    DbResult<project::CurrentPublicationSource> loadReconciliationSourceBounded(
        QStringView publicationId, const PowerComm::ForwardWire::RuntimeBundleBudget &budget) override;
    DbResult<project::CurrentPublicationSource> loadLegacyReconciliationSource(QStringView publicationId) override;
    DbResult<void> verifyBundleStamp(const project::PublicationBundleStamp &) override;
    DbResult<void> verifyLegacyStamp(const project::PublicationLegacyStamp &) override;
    DbResult<void> verifyCommittedBundleStamp(const project::PublicationCommittedBundleStamp &) override;
    DbResult<project::PublicationTask> cancelPendingAuthorized(
        const project::PublicationTaskCreationRequest &, const identity::CurrentSessionResult &) override;
    DbResult<project::PublicationTask> expire(
        QStringView publicationId, quint64 expectedTaskRowVersion) override;
    DbResult<project::PublicationTask> transition(
        QStringView publicationId, project::PublicationTaskStatus expectedStatus,
        project::PublicationTaskStatus nextStatus,
        quint64 expectedTaskRowVersion) override;
    DbResult<project::PublicationTask> reconcileObservedEmptyNode(QStringView, quint64, quint64) override;
    DbResult<project::PublicationTask> reconcileObservedSingleNode(
        QStringView publicationId, quint64 taskRowVersion, quint64 projectRowVersion,
        QStringView observedRevision, QStringView observedPublication,
        QByteArrayView observedModelSha256) override;
    DbResult<project::PublicationTask> reconcileObservedBundle(
        const project::PublicationBundleStamp &stamp,
        const PowerComm::ForwardWire::RuntimeBundleBudget &budget,
        const std::shared_ptr<const PowerComm::ForwardWire::RuntimeBundleLease> &lease,
        bool empty, QStringView observedRevision, QStringView observedPublication,
        QByteArrayView observedModelSha256) override;
    DbResult<project::PublicationTask> commitAppliedSingleNode(
        QStringView publicationId, quint64 expectedTaskRowVersion,
        quint64 expectedProjectRowVersion, QStringView actualRevisionId) override;

private:
    DbResult<project::PublicationTask> createPendingFromStoredImpl(
        const project::PublicationTaskCreationRequest &, QStringView initiatedBy, bool allowBundle,
        const PowerComm::ForwardWire::RuntimeBundleBudget *budget = nullptr,
        const equipment::ScopeAuthorization *actor = nullptr);
    DbResult<project::PublicationTask> createPendingAudited(QStringView publicationId,
        const project::NodeRuntimeArtifact &artifact,QStringView initiatedBy,
        QStringView expectedActualRevision,bool activationRequired,
        const identity::audit::AuditContext &context,
        const project::RuntimeBundleArtifact *bundle = nullptr,
        const equipment::ScopeAuthorization *actor = nullptr);
    DbResult<project::CurrentPublicationSource> loadCurrentBundleSource(
        QStringView publicationId, project::PublicationTaskStatus expectedStatus);
    DbResult<project::PublicationTask> commitApplied(
        QStringView publicationId, quint64 taskRowVersion, quint64 projectRowVersion,
        QStringView actualRevisionId, project::PublicationTaskStatus expectedStatus);
    DbResult<project::PublicationTask> reconcileObservedSingleNodeImpl(
        QStringView, quint64, quint64, QStringView, QStringView, QByteArrayView,
        const project::PublicationBundleStamp *);
    DbResult<project::PublicationTask> reconcileObservedEmptyNodeImpl(
        QStringView, quint64, quint64, const project::PublicationBundleStamp *);
    DbResult<project::CurrentPublicationSource> loadReconciliationSourceForStamp(
        const project::PublicationBundleStamp &);
    class Impl;
    explicit MySqlPublicationTaskRepository(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> m_impl;
};

} // namespace powercommscada::persistence::mysql
