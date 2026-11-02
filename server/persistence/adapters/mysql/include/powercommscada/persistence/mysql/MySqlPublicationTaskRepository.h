#pragma once

#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"
#include "powercommscada/project/IPublicationTaskRepository.h"

#include <memory>

namespace powercommscada::persistence::mysql {

class MySqlPublicationTaskRepository final : public project::IPublicationTaskRepository
{
public:
    ~MySqlPublicationTaskRepository() override;
    MySqlPublicationTaskRepository(const MySqlPublicationTaskRepository &) = delete;
    MySqlPublicationTaskRepository &operator=(const MySqlPublicationTaskRepository &) = delete;

    static DbResult<std::unique_ptr<MySqlPublicationTaskRepository>> connect(
        const MySqlProbeConfig &config, QStringView password);
    void rememberScopeAuthorization(QStringView, const identity::CurrentSessionResult &) override;
    DbResult<project::PublicationRecoverySummary> reconcileInterrupted() override;
    DbResult<QHash<QString, QString>> activeRevisions(
        const QSet<QString> &projectIds) override;
    DbResult<project::PublicationTask> createPending(
        QStringView publicationId, const project::NodeRuntimeArtifact &artifact,
        QStringView initiatedBy, QStringView expectedActualRevision,
        bool activationRequired) override;
    DbResult<project::PublicationTask> createPendingFromStored(
        const project::PublicationTaskCreationRequest &request,
        QStringView initiatedBy) override;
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
    DbResult<project::PublicationTask> commitAppliedSingleNode(
        QStringView publicationId, quint64 expectedTaskRowVersion,
        quint64 expectedProjectRowVersion, QStringView actualRevisionId) override;

private:
    DbResult<project::PublicationTask> createPendingAudited(QStringView publicationId,
        const project::NodeRuntimeArtifact &artifact,QStringView initiatedBy,
        QStringView expectedActualRevision,bool activationRequired,
        const identity::audit::AuditContext &context);
    DbResult<project::PublicationTask> commitApplied(
        QStringView publicationId, quint64 taskRowVersion, quint64 projectRowVersion,
        QStringView actualRevisionId, project::PublicationTaskStatus expectedStatus);
    class Impl;
    explicit MySqlPublicationTaskRepository(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> m_impl;
};

} // namespace powercommscada::persistence::mysql
