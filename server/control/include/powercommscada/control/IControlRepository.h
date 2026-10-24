#pragma once

#include "powercommscada/control/Control.h"
#include "powercommscada/control/ControlRecovery.h"
#include "powercommscada/persistence/DbContracts.h"
#include <functional>
#include <optional>

namespace powercommscada::control {

class IControlRepository {
public:
    virtual ~IControlRepository() = default;
    virtual persistence::DbResult<std::optional<ControlTargetSet>> findTargets(
        QStringView projectId, QStringView revisionId) = 0;
    virtual persistence::DbResult<std::optional<ControlTargetSet>> findPublishedTargets(
        QStringView projectId) = 0;
    virtual persistence::DbResult<std::optional<ControlTargetSet>> findTargetOperation(
        QStringView, QStringView, QStringView)
    {
        return persistence::DbResult<std::optional<ControlTargetSet>>::failure({
            persistence::DbErrorCode::Unavailable, QStringLiteral("控制目标操作查证不可用"),
            QStringLiteral("CONTROL_OPERATION_LOOKUP_UNAVAILABLE"), false});
    }
    // Target-set CAS + revision CAS + same-revision point/binding validation and audit,
    // in one transaction. Saving never changes activeRevision.
    virtual persistence::DbResult<ControlTargetSet> saveDraft(
        const ControlTargetSet &set, quint64 expectedSetVersion,
        quint64 expectedRevisionVersion, QStringView operationId,
        QStringView actorId, std::function<bool()> authorize = {}) = 0;
    virtual persistence::DbResult<std::optional<ControlCommand>> findCommand(
        QStringView projectId, QStringView commandId) = 0;
    virtual persistence::DbResult<std::optional<ControlCommand>> findByIdempotency(
        QStringView projectId, QStringView actorId, QStringView key) = 0;
    virtual persistence::DbResult<QVector<ControlCommand>> listCommands(
        QStringView projectId, int limit = 50) = 0;
    virtual persistence::DbResult<QVector<ControlCommand>> pendingFeedback(QStringView projectId = {})
    { return persistence::DbResult<QVector<ControlCommand>>::success({}); }
    virtual persistence::DbResult<bool> commandInterlockReleased(QStringView,QStringView)
    { return persistence::DbResult<bool>::success(false); }
    virtual persistence::DbResult<QVector<ControlRecoveryRecord>> recoveryRecords(QStringView,QStringView)
    { return persistence::DbResult<QVector<ControlRecoveryRecord>>::success({}); }
    virtual persistence::DbResult<std::optional<ControlRecoveryRecord>> findRelease(QStringView,QStringView)
    { return persistence::DbResult<std::optional<ControlRecoveryRecord>>::success({}); }
    virtual persistence::DbResult<ControlRecoveryRecord> saveRecoveryRecord(const ControlRecoveryRecord &,quint64,std::function<bool()> = {})
    { return persistence::DbResult<ControlRecoveryRecord>::failure({persistence::DbErrorCode::Unavailable,QStringLiteral("控制查证持久化不可用"),QStringLiteral("CONTROL_RECOVERY_UNAVAILABLE"),false}); }
    virtual persistence::DbResult<void> saveExecutionEvidence(const ControlCommand &,const QJsonObject &,std::function<bool()> = {})
    { return persistence::DbResult<void>::failure({persistence::DbErrorCode::Unavailable,QStringLiteral("原派发证据不可用"),QStringLiteral("CONTROL_EXECUTION_EVIDENCE_UNAVAILABLE"),false}); }
    // Unique project/actor/key; matching digest returns existing command. Changed
    // input conflicts. Current active target, pending capacity and audit are atomic.
    virtual persistence::DbResult<ControlCommand> createCommand(
        const ControlCommand &command, int maximumPending,
        std::function<bool()> authorize = {}) = 0;
    // CAS current row and legal transition; immutable identity cannot change.
    // Approval, send intent/results and audit commit in the same transaction.
    virtual persistence::DbResult<ControlCommand> transitionCommand(
        const ControlCommand &next, quint64 expectedRowVersion,
        std::function<bool()> authorize = {}) = 0;
    // Startup only: dispatching/sent -> result_unknown; expired unsent -> expired.
    // Never resends or restores execution eligibility from archived history.
    virtual persistence::DbResult<quint64> reconcileInterrupted(const QDateTime &nowUtc) = 0;
};

} // namespace powercommscada::control
