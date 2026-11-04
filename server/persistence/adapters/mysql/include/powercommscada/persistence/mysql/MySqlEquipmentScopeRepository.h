#pragma once
#include "powercommscada/equipment/IEquipmentScopeRepository.h"
#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"
class QSqlDatabase;

namespace powercommscada::persistence::mysql {
class MySqlEquipmentScopeRepository final : public equipment::IEquipmentScopeRepository {
public:
    static DbResult<std::unique_ptr<MySqlEquipmentScopeRepository>> connect(const MySqlProbeConfig &, QStringView password);
    ~MySqlEquipmentScopeRepository() override;
    DbResult<equipment::PointAssignmentRecord> assignments(QStringView, QStringView) override;
    DbResult<equipment::EquipmentScopeOperation> saveAssignments(const equipment::PointAssignmentRecord &,
        quint64, quint64, QStringView, equipment::ScopeAuthorizer) override;
    DbResult<equipment::EquipmentScopeOperation> saveAssignmentChanges(QStringView, QStringView,
        const QVector<equipment::PointAssignmentChange> &, quint64, QStringView, equipment::ScopeAuthorizer) override;
    DbResult<equipment::EquipmentScopePlan> preparePlan(QStringView, QStringView, QStringView,
        equipment::ScopeVersionStamp, equipment::ScopeAuthorizer) override;
    DbResult<equipment::EquipmentScopePlan> confirmPlan(QStringView, QStringView, quint64, QByteArrayView, QStringView, equipment::ScopeAuthorizer) override;
    DbResult<std::optional<equipment::EquipmentScopePlan>> plan(QStringView, QStringView) override;
    DbResult<std::optional<equipment::EquipmentScopeOperation>> operation(QStringView, QStringView) override;
    DbResult<std::optional<equipment::SecurityGraphRecord>> loadCurrent(QStringView) override;
    DbResult<QVector<equipment::SecurityGraphRecord>> loadAllCurrent() override;
    DbResult<QVector<equipment::ScopeSecurityHead>> allSecurityHeads() override;

    /// Caller owns this thread's connection and active transaction. These
    /// functions NEVER begin/commit/rollback, and lock project -> IAM -> head.
    /// Publishing must call install before committing activeRevision/task.
    static DbResult<equipment::SecurityGraphRecord> installInTransaction(QSqlDatabase &,
        QStringView projectId, QStringView revisionId, QStringView planId,
        QStringView publicationId, quint64 expectedGraphVersion, equipment::ScopeAuthorizer);
    static DbResult<equipment::ScopeSecurityHead> lockHeadInTransaction(QSqlDatabase &, QStringView projectId);
    static DbResult<equipment::ScopeSecurityHead> advanceIamVersionInTransaction(QSqlDatabase &, QStringView projectId);
    static DbResult<bool> reserveInstallInTransaction(QSqlDatabase &, QStringView projectId,
        QStringView revisionId, QStringView planId, QStringView publicationId, equipment::ScopeAuthorizer);
    static DbResult<equipment::EquipmentScopePlan> reserveLatestPlanInTransaction(QSqlDatabase &, QStringView projectId,
        QStringView revisionId, QStringView publicationId, equipment::ScopeAuthorizer);
    static DbResult<std::optional<equipment::EquipmentScopePlan>> lookupInstallationPlanInTransaction(
        QSqlDatabase &, QStringView projectId, QStringView revisionId, QStringView publicationId);
    /// New drafts copy only revisioned ownership, never current trusted heads,
    /// tombstones, confirmation or execution eligibility.
    /// Final caller-owned transaction check immediately before SQL commit.
    static DbResult<bool> validateInstallationAuthorizationInTransaction(QSqlDatabase &, QStringView projectId,
        QStringView revisionId, QStringView publicationId, equipment::ScopeAuthorizer);
    static DbResult<bool> validatePublicationAuthorizationInTransaction(QSqlDatabase &, QStringView projectId,
        const equipment::ScopeAuthorization &,bool activationRequired,bool requireEdit = false);
    static DbResult<bool> validateCommittedAuthorizationInTransaction(QSqlDatabase &, QStringView projectId,
        QStringView revisionId, QStringView publicationId, equipment::ScopeAuthorizer);
    static DbResult<bool> clearFailedInstallationInTransaction(QSqlDatabase &, QStringView projectId,
        QStringView revisionId, QStringView publicationId, QStringView expectedOldRevision);
    static DbResult<bool> inheritAssignmentsInTransaction(QSqlDatabase &, QStringView sourceRevisionId, QStringView targetRevisionId);
private:
    class Impl;
    explicit MySqlEquipmentScopeRepository(std::unique_ptr<Impl>);
    std::unique_ptr<Impl> m_impl;
};
}
