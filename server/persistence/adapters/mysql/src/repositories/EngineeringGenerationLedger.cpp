#include "EngineeringGenerationLedgerPrivate.h"
#include <QSqlError>
#include <QSqlQuery>
#include <QVariant>

namespace powercommscada::persistence::mysql::generation_ledger {
LegacyWriteDecision guardLegacyWrite(QSqlDatabase &db, QStringView projectId, QStringView operationId) {
    QSqlQuery q(db);
    q.prepare(QStringLiteral("SELECT operation_id FROM project_engineering_generation_intents "
                             "WHERE project_id=? AND operation_id=? FOR UPDATE"));
    q.addBindValue(projectId.toString());
    q.addBindValue(operationId.toString());
    if (!q.exec()) return LegacyWriteDecision::StorageFailure;
    if (q.next()) return LegacyWriteDecision::Reserved;
    return q.lastError().isValid() ? LegacyWriteDecision::StorageFailure : LegacyWriteDecision::Allowed;
}
static QString stateName(EngineeringGenerationState s) {
    switch (s) {
    case EngineeringGenerationState::Registered: return QStringLiteral("registered");
    case EngineeringGenerationState::Committed: return QStringLiteral("committed");
    case EngineeringGenerationState::Sealed: return QStringLiteral("sealed");
    case EngineeringGenerationState::Rejected: return QStringLiteral("rejected");
    case EngineeringGenerationState::EpochInvalidated: return QStringLiteral("invalidated");
    }
    return {};
}
static bool readState(QStringView s, EngineeringGenerationState *out) {
    for (const auto v : {EngineeringGenerationState::Registered, EngineeringGenerationState::Committed,
                         EngineeringGenerationState::Sealed, EngineeringGenerationState::Rejected,
                         EngineeringGenerationState::EpochInvalidated})
        if (s == stateName(v)) { *out = v; return true; }
    return false;
}
// The caller must hold a trusted cross-process recovery fence through the
// transaction and its commit, validate the exact session in authorize, and
// provide authoritative freshness proof before creating a missing operation.
// These requirements are NOT provided by this function. It is not yet exposed
// through the application, and its table migration is not registered.
Result change(QSqlDatabase &db, const EngineeringGenerationBinding &b,
                     const Authorize &authorize, const Epoch &epoch,
                     bool registration, EngineeringGenerationState target,
                     const EngineeringGenerationTerminal &terminal, const CommitBody &body,
                     const std::function<bool()> &proveFresh) {
    if (!validateEngineeringGenerationBinding(b) || !authorize || !epoch
        || (registration && target != EngineeringGenerationState::Registered)
        || (!registration && (target == EngineeringGenerationState::Registered || target == EngineeringGenerationState::EpochInvalidated))
        || (!registration && target == EngineeringGenerationState::Committed && !body))
        return Result::Invalid;
    if (!authorize()) return Result::Forbidden;
    if (!db.transaction()) return Result::StorageFailure;
    struct Rollback { QSqlDatabase &db; bool open = true; ~Rollback() { if (open && !db.rollback()) db.close(); } } rollback{db};
    QSqlQuery lock(db);
    lock.prepare(QStringLiteral("SELECT project_id FROM projects WHERE project_id=? FOR UPDATE"));
    lock.addBindValue(b.projectId);
    if (!lock.exec() || !lock.next()) return Result::StorageFailure;
    lock.finish();
    if (!authorize()) return Result::Forbidden;
    QSqlQuery revision(db);
    revision.prepare(QStringLiteral("SELECT project_id FROM project_revisions WHERE revision_id=? FOR UPDATE"));
    revision.addBindValue(b.revisionId);
    if (!revision.exec()) return Result::StorageFailure;
    if (!revision.next() || revision.value(0).toString() != b.projectId) return Result::Conflict;
    revision.finish();
    const auto current = epoch();
    if (current.size() != 32 || current != b.recoveryEpoch) return Result::Conflict;
    QSqlQuery read(db);
    read.prepare(QStringLiteral("SELECT revision_id,actor_user_id,session_id,request_sha256,recovery_epoch,expected_setup_version,expected_revision_version,state,setup_version,revision_version,rejection_code FROM project_engineering_generation_intents WHERE project_id=? AND operation_id=? FOR UPDATE"));
    read.addBindValue(b.projectId); read.addBindValue(b.operationId);
    if (!read.exec()) return Result::StorageFailure;
    std::optional<EngineeringGenerationOperation> found;
    if (read.next()) {
        EngineeringGenerationOperation op;
        op.binding = {b.projectId, read.value(0).toString(), b.operationId, read.value(1).toString(), read.value(2).toString(), read.value(3).toByteArray(), read.value(4).toByteArray(), read.value(5).toULongLong(), read.value(6).toULongLong()};
        if (!readState(read.value(7).toString(), &op.state)) return Result::Invalid;
        op.terminal = {read.value(8).toULongLong(), read.value(9).toULongLong(), read.value(10).toString()};
        if (!validateEngineeringGenerationOperation(op)) return Result::Invalid;
        found = std::move(op);
    } else if (read.lastError().isValid()) return Result::StorageFailure;
    read.finish();
    const auto receiptMatches = [&](const EngineeringGenerationTerminal &t) {
        QSqlQuery q(db);
        q.prepare(QStringLiteral("SELECT revision_id,actor_user_id,action,request_sha256,setup_row_version,revision_row_version FROM project_engineering_operations WHERE project_id=? AND operation_id=?"));
        q.addBindValue(b.projectId); q.addBindValue(b.operationId);
        if (!q.exec()) return -1;
        if (!q.next()) return q.lastError().isValid() ? -1 : 0;
        return q.value(0).toString() == b.revisionId && q.value(1).toString() == b.actorUserId
            && q.value(2).toString() == u"generate" && q.value(3).toByteArray() == b.requestSha256
            && q.value(4).toULongLong() == t.setupRowVersion && q.value(5).toULongLong() == t.revisionRowVersion ? 1 : 2;
    };
    const int oldReceipt = receiptMatches(found ? found->terminal : EngineeringGenerationTerminal{});
    if (oldReceipt < 0) return Result::StorageFailure;
    if (found && found->state == EngineeringGenerationState::Committed) {
        if (oldReceipt != 1) return Result::Conflict;
    } else if (oldReceipt != 0) return Result::Conflict;
    EngineeringGenerationChange result;
    if (!found) {
        // A late registration could still be in flight. A verified fresh-ID
        // capability allows a seal to create the tombstone before it arrives.
        if ((!registration && target != EngineeringGenerationState::Sealed)
            || !proveFresh || !proveFresh()) return Result::Conflict;
        result = registerEngineeringGeneration(b, current, {});
        if (!registration && result.decision == EngineeringGenerationDecision::Applied && result.operation)
            result = transitionEngineeringGeneration(*result.operation, b, current, target, terminal);
    } else {
        result = registration ? registerEngineeringGeneration(b, current, found)
                              : transitionEngineeringGeneration(*found, b, current, target, terminal);
    }
    if (result.decision == EngineeringGenerationDecision::Replay) {
        if (!authorize() || epoch() != current) return Result::Forbidden;
        if (!db.commit()) { rollback.open = false; db.close(); return Result::CommitUnknown; }
        rollback.open = false;
        // A registration replay can point at a terminal tombstone or receipt.
        // Never report it as permission to dispatch another generation.
        return registration && result.operation->state != EngineeringGenerationState::Registered
            ? Result::Terminal : Result::Replay;
    }
    if (result.decision != EngineeringGenerationDecision::Applied || !result.operation) return Result::Conflict;
    if (!found) {
        QSqlQuery insert(db);
        insert.prepare(QStringLiteral("INSERT INTO project_engineering_generation_intents(project_id,revision_id,operation_id,actor_user_id,session_id,request_sha256,recovery_epoch,expected_setup_version,expected_revision_version,state,setup_version,revision_version,rejection_code) VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?)"));
        for (const auto &v : QList<QVariant>{b.projectId,b.revisionId,b.operationId,b.actorUserId,b.sessionId,b.requestSha256,b.recoveryEpoch,QVariant::fromValue(b.expectedSetupRowVersion),QVariant::fromValue(b.expectedRevisionRowVersion),stateName(result.operation->state),QVariant::fromValue(result.operation->terminal.setupRowVersion),QVariant::fromValue(result.operation->terminal.revisionRowVersion),result.operation->terminal.rejectionCode.isEmpty() ? QStringLiteral("") : result.operation->terminal.rejectionCode}) insert.addBindValue(v);
        if (!insert.exec()) return Result::StorageFailure;
    } else {
        if (target == EngineeringGenerationState::Committed && (!body(db) || receiptMatches(terminal) != 1)) return Result::StorageFailure;
        QSqlQuery update(db);
        update.prepare(QStringLiteral("UPDATE project_engineering_generation_intents SET state=?,setup_version=?,revision_version=?,rejection_code=? WHERE project_id=? AND operation_id=? AND state='registered'"));
        update.addBindValue(stateName(target)); update.addBindValue(QVariant::fromValue(terminal.setupRowVersion)); update.addBindValue(QVariant::fromValue(terminal.revisionRowVersion));
        update.addBindValue(terminal.rejectionCode.isEmpty() ? QStringLiteral("") : terminal.rejectionCode);
        update.addBindValue(b.projectId); update.addBindValue(b.operationId);
        if (!update.exec() || update.numRowsAffected() != 1) return Result::StorageFailure;
    }
    if (!authorize() || epoch() != current) return Result::Forbidden;
    if (!db.commit()) { rollback.open = false; db.close(); return Result::CommitUnknown; }
    rollback.open = false; return Result::Applied;
}
}
