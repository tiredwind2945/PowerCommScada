#include "../infrastructure/ControlConfigurationStorage.h"
#include <powercomm/controlwire/ProtocolRecovery.h>
#include "powercommscada/control/ControlRecoveryEvidence.h"
#include "../infrastructure/MySqlDriverRegistration.h"
#include "../infrastructure/ControlPersistencePrivate.h"
#include "powercommscada/persistence/mysql/MySqlControlRepository.h"
#include "powercommscada/persistence/mysql/MySqlAuditAppend.h"
#include "powercommscada/persistence/ThreadBoundResource.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QUuid>
#include <QHostAddress>
#include <QMap>
#include <limits>
#include <algorithm>

namespace powercommscada::persistence::mysql {
namespace {
using namespace control;
DbError failure(DbErrorCode code, QString diagnostic)
{ return {code, QStringLiteral("控制持久化操作未完成，请按原标识查证"), std::move(diagnostic), false}; }
DbError sqlFailure(const QSqlError &error, QString diagnostic)
{
    bool numeric = false; const int code = error.nativeErrorCode().toInt(&numeric);
    if (numeric && code == 1062) return failure(DbErrorCode::Conflict, QStringLiteral("CONTROL_UNIQUE_CONFLICT"));
    if (numeric && (code == 1205 || code == 1213))
        return {DbErrorCode::Timeout, QStringLiteral("控制事务等待超时"), QStringLiteral("CONTROL_LOCK_TIMEOUT"), true};
    return {DbErrorCode::Unavailable, QStringLiteral("控制仓储不可用"), std::move(diagnostic), false};
}
QByteArray sha(QByteArrayView bytes)
{ return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex(); }
const QString selectTargets = QStringLiteral(
    "SELECT t.targets_json,t.row_version,r.row_version FROM project_control_targets t "
    "JOIN project_revisions r ON r.revision_id=t.revision_id ");
const QString selectCommands = QStringLiteral(
    "SELECT command_json,row_version,command_status,actor_id,idempotency_key,request_sha256,archived,node_id,target_binding_id "
    "FROM control_commands ");
DbResult<ControlTargetSet> readTargets(QSqlDatabase &database, const QSqlQuery &query)
{
    ControlTargetSet result;
    if (!decodeStoredControlTargets(database, query.value(0).toByteArray(), &result)
        || result.rowVersion != query.value(1).toULongLong())
        return DbResult<ControlTargetSet>::failure(failure(DbErrorCode::InvalidData, QStringLiteral("CONTROL_TARGETS_CORRUPT")));
    result.revisionRowVersion = query.value(2).toULongLong();
    return DbResult<ControlTargetSet>::success(std::move(result));
}
DbResult<ControlCommand> readCommand(const QSqlQuery &query)
{
    ControlCommand result;
    if (!decodeControlCommand(query.value(0).toByteArray(), &result)
        || result.rowVersion != query.value(1).toULongLong()
        || controlStatusName(result.status) != query.value(2).toString()
        || result.actor.actorId != query.value(3).toString()
        || result.idempotencyKey != query.value(4).toString()
        || result.requestSha256 != query.value(5).toByteArray()
        || result.archived != query.value(6).toBool() || result.target.nodeId != query.value(7).toString()
        || result.target.targetBindingId != query.value(8).toString())
        return DbResult<ControlCommand>::failure(failure(DbErrorCode::InvalidData, QStringLiteral("CONTROL_COMMAND_CORRUPT")));
    return DbResult<ControlCommand>::success(std::move(result));
}
identity::audit::AuditEvent commandAudit(const ControlCommand &command, QString action,
    ControlStatus previous, QString actor = {})
{
    identity::audit::AuditEvent event;
    event.projectId = command.projectId;
    event.actorId = actor.isEmpty() ? command.actor.actorId : actor;
    event.action = std::move(action);
    event.subjectType = command.target.equipmentId.isEmpty() ? QStringLiteral("point") : QStringLiteral("equipment");
    event.subjectId = command.target.equipmentId.isEmpty() ? command.target.pointId : command.target.equipmentId;
    event.moduleId = QStringLiteral("control");
    event.outcome = command.status == ControlStatus::Rejected &&
        (command.reasonCode == u"CONTROL_FORBIDDEN" || command.reasonCode == u"CONTROL_APPROVER_FORBIDDEN")
        ? QStringLiteral("denied")
        : command.status == ControlStatus::Rejected || command.status == ControlStatus::Expired
            || command.status == ControlStatus::ResultUnknown ? QStringLiteral("failed") : QStringLiteral("success");
    event.occurredAtUtc = command.updatedAtUtc;
    event.context = command.auditContext;
    event.context.commandId = command.commandId; event.context.configRevision = command.target.configRevision;
    event.context.sourceId = QStringLiteral("control.repository");
    event.context.reasonCode = command.reasonCode.isEmpty() ? QStringLiteral("CONTROL_STATE_PERSISTED") : command.reasonCode;
    if (!event.context.authzVersion) event.context.authzVersion = event.actorId == command.approver.actorId
        ? command.approver.authzVersion : command.actor.authzVersion;
    event.details = {{"pointId", command.target.pointId},
        {"nodeId", command.target.nodeId}, {"fromState", controlStatusName(previous)},
        {"toState", controlStatusName(command.status)}, {"rowVersion", QString::number(command.rowVersion)},
        {"afterDigest", QString::fromLatin1(command.requestSha256)}};
    if (!command.target.equipmentId.isEmpty()) event.details.insert(QStringLiteral("equipmentId"),command.target.equipmentId);
    return event;
}
bool approvalSame(const ControlCommand &a, const ControlCommand &b)
{
    return a.approver.actorId == b.approver.actorId && a.approver.sessionId == b.approver.sessionId
        && a.approver.authzVersion == b.approver.authzVersion && a.approvedAtUtc == b.approvedAtUtc;
}
} // namespace

#include "../infrastructure/ControlRecoveryPersistencePrivate.h"

class MySqlControlRepository::Impl {
public:
    explicit Impl(QString name) : connectionName(std::move(name)) {}
    ~Impl() { database.close(); database = QSqlDatabase(); removeMySqlDatabase(connectionName); }
    ThreadBoundResource owner;
    QString connectionName;
    QSqlDatabase database;
    DbResult<void> check() const { return owner.verifyAccess(QStringLiteral("mysql-control-repository")); }
    DbResult<void> commit() {
        if (database.commit()) return DbResult<void>::success();
        database.close();
        return DbResult<void>::failure(failure(DbErrorCode::CommitResultUnknown, QStringLiteral("CONTROL_COMMIT_UNKNOWN")));
    }
    DbResult<void> lockProject(QStringView projectId) {
        QSqlQuery query(database);
        query.prepare(QStringLiteral("SELECT project_id FROM projects WHERE project_id=? FOR UPDATE"));
        query.addBindValue(projectId.toString());
        if (!query.exec()) return DbResult<void>::failure(sqlFailure(query.lastError(), QStringLiteral("CONTROL_PROJECT_LOCK_FAILED")));
        if (!query.next()) return DbResult<void>::failure(failure(DbErrorCode::NotFound, QStringLiteral("CONTROL_PROJECT_NOT_FOUND")));
        return DbResult<void>::success();
    }
};
MySqlControlRepository::MySqlControlRepository(std::unique_ptr<Impl> impl) : m_impl(std::move(impl)) {}
MySqlControlRepository::~MySqlControlRepository() = default;
DbResult<std::unique_ptr<MySqlControlRepository>> MySqlControlRepository::connect(
    const MySqlProbeConfig &config, QStringView password)
{
    using Result = DbResult<std::unique_ptr<MySqlControlRepository>>;
    if (!MySqlConnectionProbe::isDriverAvailable() || config.host.trimmed().isEmpty()
        || !config.port || config.databaseName.trimmed().isEmpty() || config.username.trimmed().isEmpty())
        return Result::failure(failure(DbErrorCode::Unavailable, QStringLiteral("CONTROL_MYSQL_CONFIG_INVALID")));
    auto impl = std::make_unique<Impl>(QStringLiteral("powercommscada-control-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces)));
    impl->database = registerMySqlDatabase(impl->connectionName);
    impl->database.setHostName(config.host); impl->database.setPort(config.port);
    impl->database.setDatabaseName(config.databaseName); impl->database.setConnectOptions(config.connectOptions);
    if (!impl->database.open(config.username, password.toString()))
        return Result::failure(sqlFailure(impl->database.lastError(), QStringLiteral("CONTROL_MYSQL_CONNECT_FAILED")));
    QSqlQuery timezone(impl->database);
    if (!timezone.exec(QStringLiteral("SET time_zone = '+00:00'")))
        return Result::failure(sqlFailure(timezone.lastError(), QStringLiteral("CONTROL_MYSQL_TIMEZONE_FAILED")));
    return Result::success(std::unique_ptr<MySqlControlRepository>(new MySqlControlRepository(std::move(impl))));
}

DbResult<std::optional<ControlTargetSet>> MySqlControlRepository::findTargets(QStringView projectId, QStringView revisionId)
{
    using Result = DbResult<std::optional<ControlTargetSet>>;
    const auto thread = m_impl->check(); if (!thread) return Result::failure(thread.error());
    if (!isControlIdentifier(projectId) || !isControlIdentifier(revisionId))
        return Result::failure(failure(DbErrorCode::InvalidData, QStringLiteral("CONTROL_TARGET_QUERY_INVALID")));
    QSqlQuery query(m_impl->database);
    query.prepare(selectTargets + QStringLiteral("WHERE r.project_id=? AND t.revision_id=?"));
    query.addBindValue(projectId.toString()); query.addBindValue(revisionId.toString());
    if (!query.exec()) return Result::failure(sqlFailure(query.lastError(), QStringLiteral("CONTROL_TARGET_READ_FAILED")));
    if (!query.next()) {
        query.finish();
        query.prepare(QStringLiteral("SELECT row_version FROM project_revisions WHERE project_id=? AND revision_id=?"));
        query.addBindValue(projectId.toString()); query.addBindValue(revisionId.toString());
        if (!query.exec()) return Result::failure(sqlFailure(query.lastError(),QStringLiteral("CONTROL_REVISION_READ_FAILED")));
        if (!query.next()) return Result::success(std::nullopt);
        ControlTargetSet empty; empty.projectId=projectId.toString(); empty.revisionId=revisionId.toString();
        empty.revisionRowVersion=query.value(0).toULongLong();
        return Result::success(std::move(empty));
    }
    auto record = readTargets(m_impl->database, query); if (!record) return Result::failure(record.error());
    if (record.value().projectId != projectId || record.value().revisionId != revisionId)
        return Result::failure(failure(DbErrorCode::InvalidData, QStringLiteral("CONTROL_TARGET_OWNER_MISMATCH")));
    return Result::success(record.takeValue());
}
DbResult<std::optional<ControlTargetSet>> MySqlControlRepository::findPublishedTargets(QStringView projectId)
{
    using Result = DbResult<std::optional<ControlTargetSet>>;
    const auto thread = m_impl->check(); if (!thread) return Result::failure(thread.error());
    if (!isControlIdentifier(projectId)) return Result::failure(failure(DbErrorCode::InvalidData, QStringLiteral("CONTROL_TARGET_QUERY_INVALID")));
    QSqlQuery query(m_impl->database);
    query.prepare(selectTargets + QStringLiteral("JOIN projects p ON p.project_id=r.project_id AND p.active_revision_id=r.revision_id "
        "WHERE p.project_id=? AND p.project_status='active' AND r.revision_status='published'"));
    query.addBindValue(projectId.toString());
    if (!query.exec()) return Result::failure(sqlFailure(query.lastError(), QStringLiteral("CONTROL_PUBLISHED_TARGET_READ_FAILED")));
    if (!query.next()) return Result::success(std::nullopt);
    auto record = readTargets(m_impl->database, query); if (!record) return Result::failure(record.error());
    if (record.value().projectId != projectId)
        return Result::failure(failure(DbErrorCode::InvalidData, QStringLiteral("CONTROL_TARGET_OWNER_MISMATCH")));
    return Result::success(record.takeValue());
}

#include "ControlConfigurationQueries.inc"
#include "ControlConfigurationPatch.inc"

DbResult<std::optional<ControlTargetSet>> MySqlControlRepository::findTargetOperation(
    QStringView projectId, QStringView operationId, QStringView actorId)
{
    using Result = DbResult<std::optional<ControlTargetSet>>;
    const auto thread = m_impl->check(); if (!thread) return Result::failure(thread.error());
    if (!isControlIdentifier(projectId) || !isControlIdentifier(operationId) || !isControlIdentifier(actorId))
        return Result::failure(failure(DbErrorCode::InvalidData, QStringLiteral("CONTROL_OPERATION_QUERY_INVALID")));
    QSqlQuery query(m_impl->database);
    query.prepare(QStringLiteral("SELECT result_json FROM project_control_operations WHERE project_id=? AND operation_id=? AND actor_id=?"));
    query.addBindValue(projectId.toString()); query.addBindValue(operationId.toString()); query.addBindValue(actorId.toString());
    if (!query.exec()) return Result::failure(sqlFailure(query.lastError(), QStringLiteral("CONTROL_OPERATION_READ_FAILED")));
    if (!query.next()) return Result::success(std::nullopt);
    ControlTargetSet result;
    if (!decodeControlTargetSet(query.value(0).toByteArray(), &result) || result.projectId != projectId)
        return Result::failure(failure(DbErrorCode::InvalidData, QStringLiteral("CONTROL_OPERATION_CORRUPT")));
    return Result::success(std::move(result));
}

DbResult<ControlTargetSet> MySqlControlRepository::saveDraft(const ControlTargetSet &candidate,
    quint64 expectedSetVersion, quint64 expectedRevisionVersion, QStringView operationId,
    QStringView actorId, std::function<bool()> authorize)
{
    using Result = DbResult<ControlTargetSet>;
    const auto thread = m_impl->check(); if (!thread) return Result::failure(thread.error());
    if (!validateControlTargetSet(candidate) || !isControlIdentifier(operationId) || !isControlIdentifier(actorId)
        || !expectedRevisionVersion || expectedSetVersion == std::numeric_limits<quint64>::max()
        || expectedRevisionVersion == std::numeric_limits<quint64>::max())
        return Result::failure(failure(DbErrorCode::InvalidData, QStringLiteral("CONTROL_TARGET_SAVE_INVALID")));
    auto saved = candidate; saved.rowVersion = expectedSetVersion + 1;
    saved.revisionRowVersion = expectedRevisionVersion + 1;
    const auto bytes = encodeControlTargetSet(saved);
    const auto requestSha = sha(QJsonDocument(QJsonObject{{"set",controlTargetSetToJson(candidate)},
        {"expectedSetVersion",QString::number(expectedSetVersion)}, {"expectedRevisionVersion",QString::number(expectedRevisionVersion)},
        {"operationId",operationId.toString()}, {"actorId",actorId.toString()}}).toJson(QJsonDocument::Compact));
    if (bytes.isEmpty()) return Result::failure(failure(DbErrorCode::InvalidData, QStringLiteral("CONTROL_TARGET_SAVE_INVALID")));
    if (!m_impl->database.transaction()) return Result::failure(sqlFailure(m_impl->database.lastError(), QStringLiteral("CONTROL_BEGIN_FAILED")));
    const auto fail = [this](DbError error) { m_impl->database.rollback(); return Result::failure(std::move(error)); };
    const auto locked = m_impl->lockProject(candidate.projectId); if (!locked) return fail(locked.error());
    QSqlQuery prior(m_impl->database);
    prior.prepare(QStringLiteral("SELECT actor_id,request_sha256,result_json FROM project_control_operations WHERE project_id=? AND operation_id=?"));
    prior.addBindValue(candidate.projectId); prior.addBindValue(operationId.toString());
    if (!prior.exec()) return fail(sqlFailure(prior.lastError(), QStringLiteral("CONTROL_OPERATION_READ_FAILED")));
    if (prior.next()) {
        ControlTargetSet result;
        if (prior.value(0).toString() != actorId || prior.value(1).toByteArray() != requestSha)
            return fail(failure(DbErrorCode::Conflict, QStringLiteral("CONTROL_OPERATION_CONTENT_CONFLICT")));
        if (!decodeControlTargetSet(prior.value(2).toByteArray(), &result))
            return fail(failure(DbErrorCode::InvalidData, QStringLiteral("CONTROL_OPERATION_CORRUPT")));
        if (authorize && !authorize()) return fail(failure(DbErrorCode::PermissionDenied, QStringLiteral("CONTROL_AUTHORIZATION_REVOKED")));
        m_impl->database.rollback(); return Result::success(std::move(result));
    }
    prior.finish();
    QSqlQuery revision(m_impl->database);
    revision.prepare(QStringLiteral("SELECT r.project_id,r.revision_status,r.row_version,r.based_on_revision_id,p.active_revision_id,p.project_status "
        "FROM project_revisions r JOIN projects p ON p.project_id=r.project_id WHERE r.revision_id=? FOR UPDATE"));
    revision.addBindValue(candidate.revisionId);
    if (!revision.exec()) return fail(sqlFailure(revision.lastError(), QStringLiteral("CONTROL_REVISION_LOCK_FAILED")));
    if (!revision.next()) return fail(failure(DbErrorCode::NotFound, QStringLiteral("CONTROL_REVISION_NOT_FOUND")));
    if (revision.value(0).toString() != candidate.projectId || revision.value(1).toString() != u"draft"
        || revision.value(2).toULongLong() != expectedRevisionVersion
        || revision.value(3).toString() != revision.value(4).toString()
        || (revision.value(5).toString() != u"active" && revision.value(5).toString() != u"pending_activation"))
        return fail(failure(DbErrorCode::Conflict, QStringLiteral("CONTROL_REVISION_CONFLICT")));
    revision.finish();
    auto current = findTargets(candidate.projectId, candidate.revisionId); if (!current) return fail(current.error());
    if ((current.value() ? current.value()->rowVersion : 0) != expectedSetVersion)
        return fail(failure(DbErrorCode::Conflict, QStringLiteral("CONTROL_TARGET_CAS_CONFLICT")));
    const auto references = validateControlReferences(m_impl->database, saved);
    if (!references) return fail(references.error());
    if (authorize && !authorize()) return fail(failure(DbErrorCode::PermissionDenied, QStringLiteral("CONTROL_AUTHORIZATION_REVOKED")));
    QSqlQuery write(m_impl->database);
    const bool hasCurrent = current.value() && current.value()->rowVersion > 0;
    write.prepare(hasCurrent
        ? QStringLiteral("UPDATE project_control_targets SET row_version=?,targets_json=? WHERE revision_id=? AND row_version=?")
        : QStringLiteral("INSERT INTO project_control_targets(row_version,targets_json,revision_id) VALUES(?,?,?)"));
    write.addBindValue(QVariant::fromValue(saved.rowVersion)); write.addBindValue(controlConfigurationHeader(saved)); write.addBindValue(saved.revisionId);
    if (hasCurrent) write.addBindValue(QVariant::fromValue(expectedSetVersion));
    if (!write.exec() || write.numRowsAffected() != 1) return fail(sqlFailure(write.lastError(), QStringLiteral("CONTROL_TARGET_WRITE_FAILED")));
    write.finish();
    if (!writeControlConfigurationItems(m_impl->database, saved)) return fail(failure(DbErrorCode::Unavailable, QStringLiteral("CONTROL_ITEMS_WRITE_FAILED")));
    write.prepare(QStringLiteral("UPDATE project_revisions SET row_version=row_version+1,updated_at=UTC_TIMESTAMP(6) "
        "WHERE revision_id=? AND row_version=?"));
    write.addBindValue(saved.revisionId); write.addBindValue(QVariant::fromValue(expectedRevisionVersion));
    if (!write.exec() || write.numRowsAffected() != 1) return fail(sqlFailure(write.lastError(), QStringLiteral("CONTROL_REVISION_BUMP_FAILED")));
    write.finish();
    write.prepare(QStringLiteral("INSERT INTO project_control_operations(project_id,operation_id,revision_id,actor_id,request_sha256,result_json) VALUES(?,?,?,?,?,?)"));
    for (const auto &value : QVariantList{saved.projectId,operationId.toString(),saved.revisionId,actorId.toString(),QString::fromLatin1(requestSha),bytes})
        write.addBindValue(value);
    if (!write.exec()) return fail(sqlFailure(write.lastError(), QStringLiteral("CONTROL_OPERATION_WRITE_FAILED")));
    identity::audit::AuditEvent audit;
    audit.projectId = saved.projectId; audit.actorId = actorId.toString(); audit.action = QStringLiteral("control.target.save");
    audit.subjectType = QStringLiteral("project"); audit.subjectId = saved.revisionId; audit.moduleId = QStringLiteral("control");
    audit.outcome = QStringLiteral("success"); audit.occurredAtUtc = QDateTime::currentDateTimeUtc(); audit.context = candidate.auditContext;
    audit.context.sourceId = QStringLiteral("control.repository"); audit.context.taskId = operationId.toString();
    audit.context.configRevision = saved.revisionId; audit.context.reasonCode = QStringLiteral("CONTROL_TARGETS_DRAFT_SAVED");
    audit.details = {{"operationId",operationId.toString()},{"revisionId",saved.revisionId},
        {"rowVersion",QString::number(saved.rowVersion)},{"afterDigest",QString::fromLatin1(sha(bytes))}};
    const auto appended = appendAuditWithinTransaction(m_impl->database, audit); if (!appended) return fail(appended.error());
    if (authorize && !authorize()) return fail(failure(DbErrorCode::PermissionDenied, QStringLiteral("CONTROL_AUTHORIZATION_REVOKED")));
    const auto committed = m_impl->commit(); if (!committed) return Result::failure(committed.error());
    return Result::success(std::move(saved));
}

DbResult<std::optional<ControlCommand>> MySqlControlRepository::findCommand(QStringView projectId, QStringView commandId)
{
    using Result = DbResult<std::optional<ControlCommand>>;
    const auto thread = m_impl->check(); if (!thread) return Result::failure(thread.error());
    if (!isControlIdentifier(projectId) || !isControlIdentifier(commandId))
        return Result::failure(failure(DbErrorCode::InvalidData, QStringLiteral("CONTROL_COMMAND_QUERY_INVALID")));
    QSqlQuery query(m_impl->database); query.prepare(selectCommands + QStringLiteral("WHERE project_id=? AND command_id=?"));
    query.addBindValue(projectId.toString()); query.addBindValue(commandId.toString());
    if (!query.exec()) return Result::failure(sqlFailure(query.lastError(), QStringLiteral("CONTROL_COMMAND_READ_FAILED")));
    if (!query.next()) return Result::success(std::nullopt);
    auto command = readCommand(query); if (!command) return Result::failure(command.error());
    if (command.value().projectId != projectId || command.value().commandId != commandId)
        return Result::failure(failure(DbErrorCode::InvalidData, QStringLiteral("CONTROL_COMMAND_OWNER_MISMATCH")));
    return Result::success(command.takeValue());
}
DbResult<std::optional<ControlCommand>> MySqlControlRepository::findByIdempotency(
    QStringView projectId, QStringView actorId, QStringView key)
{
    using Result = DbResult<std::optional<ControlCommand>>;
    const auto thread = m_impl->check(); if (!thread) return Result::failure(thread.error());
    if (!isControlIdentifier(projectId) || !isControlIdentifier(actorId) || !isControlIdentifier(key))
        return Result::failure(failure(DbErrorCode::InvalidData, QStringLiteral("CONTROL_COMMAND_QUERY_INVALID")));
    QSqlQuery query(m_impl->database);
    query.prepare(selectCommands + QStringLiteral("WHERE project_id=? AND actor_id=? AND idempotency_key=?"));
    query.addBindValue(projectId.toString()); query.addBindValue(actorId.toString()); query.addBindValue(key.toString());
    if (!query.exec()) return Result::failure(sqlFailure(query.lastError(), QStringLiteral("CONTROL_COMMAND_READ_FAILED")));
    if (!query.next()) return Result::success(std::nullopt);
    auto command = readCommand(query); if (!command) return Result::failure(command.error());
    if (command.value().projectId != projectId) return Result::failure(failure(DbErrorCode::InvalidData, QStringLiteral("CONTROL_COMMAND_OWNER_MISMATCH")));
    return Result::success(command.takeValue());
}
DbResult<QVector<ControlCommand>> MySqlControlRepository::listCommands(QStringView projectId, int limit)
{
    using Result = DbResult<QVector<ControlCommand>>;
    const auto thread = m_impl->check(); if (!thread) return Result::failure(thread.error());
    if (!isControlIdentifier(projectId) || limit < 1 || limit > 100)
        return Result::failure(failure(DbErrorCode::InvalidData, QStringLiteral("CONTROL_COMMAND_QUERY_INVALID")));
    QSqlQuery query(m_impl->database);
    query.prepare(selectCommands + QStringLiteral("WHERE project_id=? ORDER BY updated_at DESC,command_id LIMIT ?"));
    query.addBindValue(projectId.toString()); query.addBindValue(limit);
    if (!query.exec()) return Result::failure(sqlFailure(query.lastError(), QStringLiteral("CONTROL_COMMAND_LIST_FAILED")));
    QVector<ControlCommand> result;
    while (query.next()) { auto command = readCommand(query); if (!command) return Result::failure(command.error());
        if (command.value().projectId != projectId) return Result::failure(failure(DbErrorCode::InvalidData, QStringLiteral("CONTROL_COMMAND_OWNER_MISMATCH")));
        result.append(command.takeValue()); }
    return Result::success(std::move(result));
}

DbResult<ControlCommand> MySqlControlRepository::createCommand(const ControlCommand &command,
    int maxPending, std::function<bool()> authorize)
{
    using Result = DbResult<ControlCommand>;
    const auto thread = m_impl->check(); if (!thread) return Result::failure(thread.error());
    if (!validateControlCommand(command) || command.archived || command.rowVersion != 1 || command.executionGeneration
        || !command.approver.actorId.isEmpty() || (command.status != ControlStatus::Ready && command.status != ControlStatus::AwaitingApproval)
        || maxPending < 1 || maxPending > MaximumPendingControlCommands)
        return Result::failure(failure(DbErrorCode::InvalidData, QStringLiteral("CONTROL_COMMAND_CREATE_INVALID")));
    if (!m_impl->database.transaction()) return Result::failure(sqlFailure(m_impl->database.lastError(), QStringLiteral("CONTROL_BEGIN_FAILED")));
    const auto fail = [this](DbError error) { m_impl->database.rollback(); return Result::failure(std::move(error)); };
    const auto locked = m_impl->lockProject(command.projectId); if (!locked) return fail(locked.error());
    const auto existing = findByIdempotency(command.projectId, command.actor.actorId, command.idempotencyKey);
    if (!existing) return fail(existing.error());
    if (existing.value()) {
        if (existing.value()->requestSha256 != command.requestSha256
            || command.requestSha256 != controlCommandDigest(command))
            return fail(failure(DbErrorCode::Conflict, QStringLiteral("CONTROL_IDEMPOTENCY_CONTENT_CONFLICT")));
        if (authorize && !authorize()) return fail(failure(DbErrorCode::PermissionDenied, QStringLiteral("CONTROL_AUTHORIZATION_REVOKED")));
        m_impl->database.rollback(); return Result::success(*existing.value());
    }
    const auto idExisting = findCommand(command.projectId, command.commandId); if (!idExisting) return fail(idExisting.error());
    if (idExisting.value()) return fail(failure(DbErrorCode::Conflict, QStringLiteral("CONTROL_COMMAND_ID_CONFLICT")));
    const auto now = QDateTime::currentDateTimeUtc();
    if (command.deadlineUtc <= now || command.deadlineUtc > now.addSecs(MaximumControlDeadlineSeconds))
        return fail(failure(DbErrorCode::Conflict, QStringLiteral("CONTROL_DEADLINE_EXPIRED")));
    const auto published = findPublishedTarget(command.projectId,command.target.targetId); if (!published) return fail(published.error());
    if (!published.value() || !published.value()->enabled || controlTargetToJson(*published.value()) != controlTargetToJson(command.target))
        return fail(failure(DbErrorCode::Conflict, QStringLiteral("CONTROL_PUBLISHED_TARGET_CHANGED")));
    ControlTargetSet referenced;referenced.projectId=command.projectId;referenced.revisionId=command.target.configRevision;
    referenced.schemaVersion=command.target.operation?2:1;referenced.targets={*published.value()};
    const auto references = validateControlReferences(m_impl->database, referenced); if (!references) return fail(references.error());
    QSqlQuery capacity(m_impl->database);
    capacity.prepare(QStringLiteral("SELECT COUNT(*) FROM control_commands WHERE project_id=? AND archived=FALSE "
        "AND (command_status IN ('dispatching','sent') OR (command_status IN ('awaiting_approval','ready') AND deadline_at>?))"));
    capacity.addBindValue(command.projectId);
    capacity.addBindValue(now);
    if (!capacity.exec() || !capacity.next()) return fail(sqlFailure(capacity.lastError(), QStringLiteral("CONTROL_CAPACITY_READ_FAILED")));
    if (capacity.value(0).toULongLong() >= quint64(maxPending)) return fail(failure(DbErrorCode::CapacityExceeded, QStringLiteral("CONTROL_PENDING_CAPACITY_EXCEEDED")));
    if (authorize && !authorize()) return fail(failure(DbErrorCode::PermissionDenied, QStringLiteral("CONTROL_AUTHORIZATION_REVOKED")));
    QSqlQuery write(m_impl->database);
    write.prepare(QStringLiteral("INSERT INTO control_commands(project_id,command_id,actor_id,idempotency_key,request_sha256,row_version,command_status,deadline_at,updated_at,archived,command_json,node_id,target_binding_id) "
        "VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?)"));
    const auto bytes = encodeControlCommand(command);
    for (const auto &value : QVariantList{command.projectId,command.commandId,command.actor.actorId,command.idempotencyKey,
        QString::fromLatin1(command.requestSha256),QVariant::fromValue(command.rowVersion),controlStatusName(command.status),
        command.deadlineUtc,command.updatedAtUtc,false,bytes,command.target.nodeId,command.target.targetBindingId}) write.addBindValue(value);
    if (!write.exec()) return fail(sqlFailure(write.lastError(), QStringLiteral("CONTROL_COMMAND_WRITE_FAILED")));
    const auto appended = appendAuditWithinTransaction(m_impl->database, commandAudit(command, QStringLiteral("control.request"), command.status));
    if (!appended) return fail(appended.error());
    if (authorize && !authorize()) return fail(failure(DbErrorCode::PermissionDenied, QStringLiteral("CONTROL_AUTHORIZATION_REVOKED")));
    const auto committed = m_impl->commit(); if (!committed) return Result::failure(committed.error());
    return Result::success(command);
}

DbResult<ControlCommand> MySqlControlRepository::transitionCommand(const ControlCommand &next,
    quint64 expectedRowVersion, std::function<bool()> authorize)
{
    using Result = DbResult<ControlCommand>;
    const auto thread = m_impl->check(); if (!thread) return Result::failure(thread.error());
    if (!validateControlCommand(next) || next.archived || !expectedRowVersion
        || expectedRowVersion == std::numeric_limits<quint64>::max() || next.rowVersion != expectedRowVersion + 1)
        return Result::failure(failure(DbErrorCode::InvalidData, QStringLiteral("CONTROL_TRANSITION_INVALID")));
    auto resources=commandResources(m_impl->database,next,true);if(!resources)return Result::failure(resources.error());
    if (!m_impl->database.transaction()) return Result::failure(sqlFailure(m_impl->database.lastError(), QStringLiteral("CONTROL_BEGIN_FAILED")));
    const auto fail = [this](DbError error) { m_impl->database.rollback(); return Result::failure(std::move(error)); };
    const auto resourceLock=lockResources(m_impl->database,resources.value(),next.target.executionMode=="protocol");if(!resourceLock)return fail(resourceLock.error());
    const auto locked = m_impl->lockProject(next.projectId); if (!locked) return fail(locked.error());
    const auto previous = findCommand(next.projectId, next.commandId); if (!previous) return fail(previous.error());
    if (!previous.value()) return fail(failure(DbErrorCode::NotFound, QStringLiteral("CONTROL_COMMAND_NOT_FOUND")));
    const auto &old = *previous.value();
    if (old.archived || old.rowVersion != expectedRowVersion || !sameControlCommandIdentity(old,next)
        || !controlTransitionAllowed(old.status,next.status) || !controlEvidenceTransitionAllowed(old,next) || next.createdAtUtc != old.createdAtUtc
        || next.updatedAtUtc < old.updatedAtUtc || next.executionGeneration < old.executionGeneration)
        return fail(failure(DbErrorCode::Conflict, QStringLiteral("CONTROL_TRANSITION_CAS_CONFLICT")));
    const bool approval = old.status == ControlStatus::AwaitingApproval && next.status == ControlStatus::Ready;
    if (approval) {
        if (next.approver.actorId.isEmpty() || next.approver.actorId == next.actor.actorId
            || !next.approvedAtUtc.isValid() || next.approvedAtUtc < old.createdAtUtc || next.approvedAtUtc >= next.deadlineUtc)
            return fail(failure(DbErrorCode::InvalidData, QStringLiteral("CONTROL_APPROVAL_INVALID")));
    } else if (!approvalSame(old,next)) return fail(failure(DbErrorCode::Conflict, QStringLiteral("CONTROL_APPROVAL_IMMUTABLE")));
    if (next.status == ControlStatus::Dispatching) {
        if (next.deadlineUtc <= QDateTime::currentDateTimeUtc() || !next.executionGeneration
            || (next.target.approvalRequired && next.approver.actorId.isEmpty()))
            return fail(failure(DbErrorCode::Conflict, QStringLiteral("CONTROL_DISPATCH_PRECONDITION_FAILED")));
        const auto claims=claimResources(m_impl->database,next,resources.value());if(!claims)return fail(claims.error());
        const auto published = findPublishedTarget(next.projectId,next.target.targetId); if (!published) return fail(published.error());
        if (!published.value()||!published.value()->enabled||controlTargetToJson(*published.value())!=controlTargetToJson(next.target))
            return fail(failure(DbErrorCode::Conflict, QStringLiteral("CONTROL_PUBLISHED_TARGET_CHANGED")));
        ControlTargetSet referenced;referenced.projectId=next.projectId;referenced.revisionId=next.target.configRevision;
        referenced.schemaVersion=next.target.operation?2:1;referenced.targets={*published.value()};
        const auto references = validateControlReferences(m_impl->database,referenced); if (!references) return fail(references.error());
    } else if (next.executionGeneration != old.executionGeneration)
        return fail(failure(DbErrorCode::Conflict, QStringLiteral("CONTROL_EXECUTION_GENERATION_IMMUTABLE")));
    if(next.status!=ControlStatus::Dispatching&&next.status!=ControlStatus::Sent&&next.status!=ControlStatus::ResultUnknown){
        auto records=recoveryRecords(next.projectId,next.commandId);if(!records)return fail(records.error());
        auto released=releaseResources(m_impl->database,records.value());if(!released)return fail(released.error());
    }
    if (authorize && !authorize()) return fail(failure(DbErrorCode::PermissionDenied, QStringLiteral("CONTROL_AUTHORIZATION_REVOKED")));
    QSqlQuery write(m_impl->database);
    write.prepare(QStringLiteral("UPDATE control_commands SET row_version=?,command_status=?,updated_at=?,command_json=? "
        "WHERE project_id=? AND command_id=? AND row_version=? AND archived=FALSE"));
    for (const auto &value : QVariantList{QVariant::fromValue(next.rowVersion),controlStatusName(next.status),next.updatedAtUtc,
        encodeControlCommand(next),next.projectId,next.commandId,QVariant::fromValue(expectedRowVersion)}) write.addBindValue(value);
    if (!write.exec() || write.numRowsAffected() != 1) return fail(sqlFailure(write.lastError(), QStringLiteral("CONTROL_TRANSITION_WRITE_FAILED")));
    const auto action = approval ? QStringLiteral("control.approve")
        : next.status == ControlStatus::Cancelled ? QStringLiteral("control.cancel")
        : next.status == ControlStatus::Dispatching ? QStringLiteral("control.dispatch") : QStringLiteral("control.result");
    const auto actor = !next.auditActorId.isEmpty() ? next.auditActorId
        : approval ? next.approver.actorId : QStringLiteral("control-service");
    const auto appended = appendAuditWithinTransaction(m_impl->database,commandAudit(next,action,old.status,actor));
    if (!appended) return fail(appended.error());
    if (authorize && !authorize()) return fail(failure(DbErrorCode::PermissionDenied, QStringLiteral("CONTROL_AUTHORIZATION_REVOKED")));
    const auto committed = m_impl->commit(); if (!committed) return Result::failure(committed.error());
    return Result::success(next);
}

DbResult<QVector<ControlCommand>> MySqlControlRepository::pendingFeedback(QStringView projectId){
    using Result=DbResult<QVector<ControlCommand>>;const auto thread=m_impl->check();if(!thread)return Result::failure(thread.error());
    QSqlQuery query(m_impl->database);
    query.prepare(selectCommands+QStringLiteral("WHERE archived=FALSE AND command_status='sent' ")
        +(projectId.isEmpty()?QString{}:QStringLiteral("AND project_id=? "))+QStringLiteral("ORDER BY deadline_at,project_id,command_id LIMIT 100"));
    if(!projectId.isEmpty())query.addBindValue(projectId.toString());
    if(!query.exec())return Result::failure(sqlFailure(query.lastError(),QStringLiteral("CONTROL_FEEDBACK_READ_FAILED")));
    QVector<ControlCommand> result;while(query.next()){auto value=readCommand(query);if(!value)return Result::failure(value.error());result.append(value.takeValue());}return Result::success(result);
}

#include "ControlRecoveryRepositoryMethods.inc"

DbResult<quint64> MySqlControlRepository::reconcileInterrupted(const QDateTime &nowUtc)
{
    using Result = DbResult<quint64>;
    const auto thread = m_impl->check(); if (!thread) return Result::failure(thread.error());
    if (!nowUtc.isValid() || nowUtc.timeSpec() != Qt::UTC)
        return Result::failure(failure(DbErrorCode::InvalidData, QStringLiteral("CONTROL_RECOVERY_TIME_INVALID")));
    // Bounded pages are only reconciled by the startup worker, before HTTP dispatch
    // is made available. Each command still uses its transaction and CAS guard.
    quint64 count = 0;
    // Expand old unresolved commands into all resource claims. Multiple old
    // owners are preserved; the guard serializes migration with every sender.
    for(;;){
        QSqlQuery missing(m_impl->database);
        missing.prepare(selectCommands+"WHERE archived=FALSE AND command_status IN ('dispatching','sent','result_unknown') AND NOT EXISTS(SELECT 1 FROM control_recovery_records r WHERE r.project_id=control_commands.project_id AND r.command_id=control_commands.command_id AND r.record_kind='occupancy') ORDER BY project_id,command_id LIMIT 100");
        if(!missing.exec())return Result::failure(sqlFailure(missing.lastError(),"CONTROL_RESOURCE_BACKFILL_READ_FAILED"));
        QVector<ControlCommand> page;while(missing.next()){auto c=readCommand(missing);if(!c)return Result::failure(c.error());page.append(c.takeValue());}missing.finish();if(page.isEmpty())break;
        for(const auto &c:page){auto resources=commandResources(m_impl->database,c,true);if(!resources)return Result::failure(resources.error());
            if(!m_impl->database.transaction())return Result::failure(sqlFailure(m_impl->database.lastError(),"CONTROL_BEGIN_FAILED"));
            auto rollback=[&](DbError e){m_impl->database.rollback();return Result::failure(std::move(e));};
            auto locked=lockResources(m_impl->database,resources.value(),c.target.executionMode=="protocol");if(!locked)return rollback(locked.error());
            locked=m_impl->lockProject(c.projectId);if(!locked)return rollback(locked.error());
            auto old=recoveryRecords(c.projectId,c.commandId);if(!old)return rollback(old.error());
            for(auto it=resources.value().cbegin();it!=resources.value().cend();++it){
                ControlRecoveryRecord r;r.projectId=c.projectId;r.commandId=c.commandId;r.kind="occupancy";r.resourceKey=it.key();r.recordId=recoveryRecordId(u"occupancy",c.commandId,it.key());r.payload={{"resource",it.value()}};r.occupied=true;
                const bool exists=std::any_of(old.value().cbegin(),old.value().cend(),[&](const auto &v){return v.kind==r.kind&&v.recordId==r.recordId;});
                if(!exists){auto w=writeRecovery(m_impl->database,r,0);if(!w)return rollback(w.error());}
            }
            auto event=commandAudit(c,"control.resource.migration",c.status,"control-service");event.occurredAtUtc=nowUtc;event.context.reasonCode="CONTROL_RESOURCE_OCCUPANCY_REBUILT";
            auto audit=appendAuditWithinTransaction(m_impl->database,event);if(!audit)return rollback(audit.error());auto committed=m_impl->commit();if(!committed)return Result::failure(committed.error());
        }
    }
    for (;;) {
        QVector<ControlCommand> page;
        QSqlQuery query(m_impl->database);
        query.prepare(selectCommands + QStringLiteral("WHERE archived=FALSE AND (command_status IN ('dispatching','sent') "
            "OR (command_status IN ('awaiting_approval','ready') AND deadline_at<=?)) ORDER BY project_id,command_id LIMIT 100"));
        query.addBindValue(nowUtc);
        if (!query.exec()) return Result::failure(sqlFailure(query.lastError(), QStringLiteral("CONTROL_RECOVERY_READ_FAILED")));
        while (query.next()) { auto command = readCommand(query); if (!command) return Result::failure(command.error()); page.append(command.takeValue()); }
        query.finish(); if (page.isEmpty()) break;
        for (auto command : page) {
            const auto expected = command.rowVersion; ++command.rowVersion; command.updatedAtUtc = nowUtc;
            command.auditActorId = QStringLiteral("control-service");
            command.status = command.status == ControlStatus::Dispatching || command.status == ControlStatus::Sent
                ? ControlStatus::ResultUnknown : ControlStatus::Expired;
            command.reasonCode = command.status == ControlStatus::ResultUnknown
                ? QStringLiteral("CONTROL_RESTART_RESULT_UNKNOWN") : QStringLiteral("CONTROL_RESTART_EXPIRED");
            const auto updated = transitionCommand(command,expected);
            if (!updated) return Result::failure(updated.error()); ++count;
        }
    }
    return Result::success(count);
}
} // namespace powercommscada::persistence::mysql
