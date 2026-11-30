#pragma once

#include "HistoryRetentionPrivate.h"
#include "powercommscada/equipment/EquipmentScope.h"
#include "powercommscada/persistence/mysql/MySqlAuditAppend.h"

namespace powercommscada::persistence::mysql::automatic_history {
inline DbError denied()
{
    return {DbErrorCode::PermissionDenied,
        QStringLiteral("同一工程角色须同时具有发布、历史读取及清理管理和执行权限"),
        QStringLiteral("HISTORY_AUTO_CLEANUP_AUTHORIZATION_REQUIRED"), false};
}

// The caller owns the project row lock. IAM writers serialize changes using
// the same project security head and user/role rows.
inline DbResult<quint64> qualifiedActor(QSqlDatabase &db, QStringView project, QStringView actor)
{
    QSqlQuery query(db);
    query.prepare(QStringLiteral(
        "SELECT u.authz_version FROM iam_users u JOIN iam_project_users m ON m.user_id=u.user_id "
        "JOIN iam_subject_role_scope_bindings b ON b.subject_id=u.user_id AND b.project_id=m.project_id "
        "JOIN iam_roles r ON r.role_id=b.role_id "
        "WHERE m.project_id=? AND u.user_id=? AND u.enabled=1 AND u.password_change_required=0 "
        "AND b.subject_type='human_user' AND b.scope_type='project' AND b.scope_id=m.project_id "
        "AND b.enabled=1 AND r.enabled=1 AND (b.valid_from IS NULL OR b.valid_from<=UTC_TIMESTAMP(6)) "
        "AND (b.valid_until IS NULL OR b.valid_until>UTC_TIMESTAMP(6)) "
        "AND (SELECT COUNT(*) FROM iam_role_permissions p WHERE p.role_id=b.role_id AND p.permission_key IN "
        "('project.publish','history.read','history.retention.manage','history.retention.execute'))=4 "
        "LIMIT 1 FOR SHARE"));
    query.addBindValue(project.toString());
    query.addBindValue(actor.toString());
    if (!query.exec())
        return DbResult<quint64>::failure(history_retention::error(DbErrorCode::Unavailable, "HISTORY_AUTO_AUTHORIZATION_UNAVAILABLE"));
    if (!query.next() || !query.value(0).toULongLong())
        return DbResult<quint64>::failure(denied());
    return DbResult<quint64>::success(query.value(0).toULongLong());
}

inline DbResult<void> applyPublication(QSqlDatabase &db, QStringView project, QStringView revision,
    QStringView previous, const equipment::ScopeAuthorization &publisher, bool write)
{
    QSqlQuery source(db);
    source.prepare(QStringLiteral(
        "SELECT JSON_EXTRACT(CONVERT(s.setup_json USING utf8mb4),'$.historyAutoCleanupEnabled'), "
        "JSON_EXTRACT(CONVERT(s.setup_json USING utf8mb4),'$.historyRetentionDays'), "
        "JSON_UNQUOTE(JSON_EXTRACT(CONVERT(s.setup_json USING utf8mb4),'$.scheme')), "
        "COALESCE(r.based_on_revision_id,'') "
        "FROM project_revisions r LEFT JOIN project_engineering_setups s ON s.revision_id=r.revision_id "
        "WHERE r.project_id=? AND r.revision_id=? FOR SHARE"));
    source.addBindValue(project.toString());
    source.addBindValue(revision.toString());
    if (!source.exec())
        return DbResult<void>::failure(history_retention::error(DbErrorCode::Unavailable, "HISTORY_AUTO_SETTINGS_UNAVAILABLE"));
    // Publication itself validates the source revision and its versions.
    if (!source.next())
        return DbResult<void>::success();
    const auto flag = source.value(0).toString();
    const auto scheme = source.value(2).toString();
    const bool requested = flag == u"true" && (scheme == u"auxiliary" || scheme == u"central");
    const bool rollback = !previous.isEmpty() && source.value(3).toString() != previous;
    const uint days = source.value(1).isNull() ? 1095 : source.value(1).toUInt();
    source.finish();

    if (requested && (days < 1 || days > 36500))
        return DbResult<void>::failure(history_retention::error(DbErrorCode::InvalidData, "HISTORY_AUTO_SETTINGS_INVALID"));
    if (!requested || rollback) {
        if (!write) return DbResult<void>::success();
        QSqlQuery disable(db);
        disable.prepare(QStringLiteral("UPDATE history_automatic_cleanup SET enabled=0 WHERE project_id=? AND enabled=1"));
        disable.addBindValue(project.toString());
        if (!disable.exec())
            return DbResult<void>::failure(history_retention::error(DbErrorCode::Unavailable, "HISTORY_AUTO_SETTINGS_WRITE_FAILED"));
        return DbResult<void>::success();
    }

    QSqlQuery existing(db);
    existing.prepare(QStringLiteral("SELECT authorized_by,retention_days,revision_id,enabled "
        "FROM history_automatic_cleanup WHERE project_id=? FOR UPDATE"));
    existing.addBindValue(project.toString());
    if (!existing.exec())
        return DbResult<void>::failure(history_retention::error(DbErrorCode::Unavailable, "HISTORY_AUTO_SETTINGS_UNAVAILABLE"));
    const bool hasPreviousGrant = existing.next();
    const bool inherit = hasPreviousGrant && existing.value(3).toBool()
        && existing.value(1).toUInt() == days && existing.value(2).toString() == previous;
    const auto authorizer = inherit ? existing.value(0).toString() : publisher.actorUserId;
    const bool archivedGrant = hasPreviousGrant && !existing.value(3).toBool();
    existing.finish();
    if (archivedGrant && !previous.isEmpty()) {
        QSqlQuery previousSettings(db);
        previousSettings.prepare(QStringLiteral(
            "SELECT JSON_EXTRACT(CONVERT(setup_json USING utf8mb4),'$.historyAutoCleanupEnabled'), "
            "COALESCE(JSON_EXTRACT(CONVERT(setup_json USING utf8mb4),'$.historyRetentionDays'),1095) "
            "FROM project_engineering_setups WHERE revision_id=? FOR SHARE"));
        previousSettings.addBindValue(previous.toString());
        if (!previousSettings.exec())
            return DbResult<void>::failure(history_retention::error(DbErrorCode::Unavailable,"HISTORY_AUTO_SETTINGS_UNAVAILABLE"));
        if (previousSettings.next() && previousSettings.value(0).toString()==u"true"
            && previousSettings.value(1).toUInt()==days)
            return DbResult<void>::success();
    }
    if (!inherit) {
        const auto authorized = qualifiedActor(db, project, authorizer);
        if (!authorized) return DbResult<void>::failure(authorized.error());
        if (!publisher.publicationAllowed || authorized.value() != publisher.authzVersion)
            return DbResult<void>::failure(denied());
    }
    if (!write) return DbResult<void>::success();
    QSqlQuery update(db);
    update.prepare(QStringLiteral(
        "INSERT INTO history_automatic_cleanup(project_id,revision_id,authorized_by,retention_days,enabled) "
        "VALUES(?,?,?,?,1) AS incoming ON DUPLICATE KEY UPDATE revision_id=incoming.revision_id, "
        "authorized_by=incoming.authorized_by,retention_days=incoming.retention_days,enabled=1"));
    for (const auto &value : QVariantList{project.toString(),revision.toString(),authorizer,days})
        update.addBindValue(value);
    if (!update.exec())
        return DbResult<void>::failure(history_retention::error(DbErrorCode::Unavailable, "HISTORY_AUTO_SETTINGS_WRITE_FAILED"));
    if (!inherit) {
        identity::audit::AuditEvent event;
        event.projectId=project.toString();
        event.actorId=authorizer;
        event.action=QStringLiteral("history.retention.automatic.authorize");
        event.subjectType=QStringLiteral("project");
        event.subjectId=event.projectId;
        event.outcome=QStringLiteral("success");
        event.moduleId=QStringLiteral("history");
        event.occurredAtUtc=QDateTime::currentDateTimeUtc();
        event.context.configRevision=revision.toString();
        event.context.sessionId=publisher.sessionId;
        event.context.authzVersion=publisher.authzVersion;
        const auto audit=appendAuditWithinTransaction(db,event);
        if (!audit) return DbResult<void>::failure(audit.error());
    }
    return DbResult<void>::success();
}
}
