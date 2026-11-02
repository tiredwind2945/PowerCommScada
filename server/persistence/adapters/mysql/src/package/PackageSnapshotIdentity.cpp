#include "PackageSnapshotPrivate.h"
#include "powercommscada/project/IdentityPackageCodec.h"
#include "powercommscada/project/AuthorizationPackageCodec.h"
#include "powercommscada/project/IdentityAdministrationPackageCodec.h"

namespace powercommscada::persistence::mysql::package_snapshot {
using namespace project;
void captureIdentity(Context &c) {
    c.scan(QStringLiteral("SELECT iam_users_u.user_id,iam_users_u.username,iam_users_u.username_normalized,iam_users_u.display_name,iam_users_u.enabled,iam_users_u.password_change_required,iam_users_u.authz_version,iam_users_u.row_version,iam_users_u.created_at,iam_users_u.updated_at,iam_password_credentials_p.algorithm,iam_password_credentials_p.format_version,iam_password_credentials_p.iterations,iam_password_credentials_p.salt,iam_password_credentials_p.derived_key,iam_password_credentials_p.pepper_ref FROM iam_users iam_users_u LEFT JOIN iam_password_credentials iam_password_credentials_p ON iam_password_credentials_p.user_id=iam_users_u.user_id ORDER BY iam_users_u.user_id"),[&](QSqlQuery &q){
        IdentityPackageRecord r;r.user={q.value(0).toString(),q.value(1).toString(),q.value(2).toString(),q.value(3).toString(),boolean(q.value(4)),boolean(q.value(5)),number(q.value(6)),number(q.value(7)),utc(q.value(8)),utc(q.value(9))};
        const bool hasPassword=!q.value(10).isNull();
        for(int i=11;i<16;++i)require(q.value(i).isNull()!=hasPassword);
        if(hasPassword){identity::StoredPasswordHash p;p.algorithm=q.value(10).toString();p.formatVersion=number(q.value(11));p.iterations=number(q.value(12));p.salt=q.value(13).toByteArray();p.derivedKey=q.value(14).toByteArray();p.pepperRef=q.value(15).toString();r.password=std::move(p);++c.observedTableRows[QStringLiteral("iam_password_credentials")];}
        const auto bytes=IdentityPackageCodec::encode(r,IdentityPackageExportMode::EncryptedSensitive);c.write(IdentityPackageCodec::descriptor().participantId,bytes);++c.result.identitySnapshot.accountCount;
        if(r.password&&!c.result.externalSecretRefs.contains(r.password->pepperRef)) {
            if(c.result.externalSecretRefs.size()>=10000)
                fail(QStringLiteral("PACKAGE_SNAPSHOT_SECRET_REFERENCE_LIMIT"),DbErrorCode::CapacityExceeded);
            c.result.externalSecretRefs.append(r.password->pepperRef);
        }
        hashRecord(c.authzHash,QJsonDocument(QJsonObject{{"userId",r.user.userId},{"authzVersion",QString::number(r.user.authzVersion)},{"rowVersion",QString::number(r.user.rowVersion)}}).toJson(QJsonDocument::Compact));
    });
    // One role envelope must include its bindings because the existing codec
    // validates local role references. Finish each role cursor before the next
    // statement so QMYSQL never has nested streaming results on this connection.
    QString after=QStringLiteral("");
    for(;;){
        std::optional<identity::RoleDefinition> role;
        c.scanPrepared(QStringLiteral("SELECT role_id,role_name,enabled,row_version,created_at,updated_at FROM iam_roles WHERE role_id>? ORDER BY role_id LIMIT 1"),{after},[&](QSqlQuery &q){
            identity::RoleDefinition r;r.roleId=q.value(0).toString();r.name=q.value(1).toString();r.enabled=boolean(q.value(2));r.rowVersion=number(q.value(3));r.createdAtUtc=utc(q.value(4));r.updatedAtUtc=utc(q.value(5));role=r;
        });
        if(!role)break;after=role->roleId;
        c.scanPrepared(QStringLiteral("SELECT permission_key FROM iam_role_permissions WHERE role_id=? ORDER BY permission_key"),{after},[&](QSqlQuery &q){
            if(role->permissions.size()>=4096)fail(QStringLiteral("PACKAGE_SNAPSHOT_ROLE_PERMISSION_LIMIT"),DbErrorCode::CapacityExceeded);
            role->permissions.insert(q.value(0).toString());++c.observedTableRows[QStringLiteral("iam_role_permissions")];
        });
        c.scanPrepared(QStringLiteral("SELECT permission_key FROM iam_role_delegable_permissions WHERE role_id=? ORDER BY permission_key"),{after},[&](QSqlQuery &q){
            if(role->delegablePermissions.size()>=4096)fail(QStringLiteral("PACKAGE_SNAPSHOT_ROLE_PERMISSION_LIMIT"),DbErrorCode::CapacityExceeded);
            role->delegablePermissions.insert(q.value(0).toString());++c.observedTableRows[QStringLiteral("iam_role_delegable_permissions")];
        });
        AuthorizationPackageRecord record;record.roles.append(*role);
        c.scanPrepared(QStringLiteral("SELECT COUNT(*),COALESCE(SUM(OCTET_LENGTH(binding_id)+OCTET_LENGTH(subject_id)+OCTET_LENGTH(role_id)+OCTET_LENGTH(project_id)+OCTET_LENGTH(scope_id)),0) FROM iam_subject_role_scope_bindings WHERE role_id=?"),{after},[&](QSqlQuery &q){
            if(number(q.value(0))>100000||number(q.value(1))>c.options.maximumRecordBytes)fail(QStringLiteral("PACKAGE_SNAPSHOT_ROLE_BINDING_LIMIT"),DbErrorCode::CapacityExceeded);
        });
        c.scanPrepared(QStringLiteral("SELECT binding_id,subject_type,subject_id,role_id,project_id,scope_type,scope_id,valid_from,valid_until,enabled,row_version,created_at,updated_at,")
            + (c.result.sourceSchemaVersion >= 37 ? QStringLiteral("scope_match_policy") : QStringLiteral("'exact_v1' AS scope_match_policy"))
            + QStringLiteral(" FROM iam_subject_role_scope_bindings WHERE role_id=? ORDER BY binding_id"),{after},[&](QSqlQuery &q){
            if(record.bindings.size()>=100000)fail(QStringLiteral("PACKAGE_SNAPSHOT_ROLE_BINDING_LIMIT"),DbErrorCode::CapacityExceeded);
            identity::SubjectRoleScopeBinding b;b.bindingId=q.value(0).toString();require(identity::parseSubjectType(q.value(1).toString(),&b.subjectType));b.subjectId=q.value(2).toString();b.roleId=q.value(3).toString();b.projectId=q.value(4).toString();require(identity::parseScopeType(q.value(5).toString(),&b.scopeType));b.scopeId=q.value(6).toString();b.validFromUtc=utc(q.value(7));b.validUntilUtc=utc(q.value(8));b.enabled=boolean(q.value(9));b.rowVersion=number(q.value(10));b.createdAtUtc=utc(q.value(11));b.updatedAtUtc=utc(q.value(12));require(identity::parseScopeMatchPolicy(q.value(13).toString(),&b.scopeMatchPolicy));record.bindings.append(b);++c.result.identitySnapshot.bindingCount;
        });
        const auto bytes=c.result.sourceSchemaVersion >= 37 ? AuthorizationPackageCodec::encode(record) : AuthorizationPackageCodec::encodeLegacyV2(record);c.write(AuthorizationPackageCodec::descriptor().participantId,bytes);hashRecord(c.authzHash,bytes);++c.result.identitySnapshot.roleCount;
    }
    c.scan(QStringLiteral("SELECT system_id,project_id,display_name,node_id,channel_id,peer_identity,trust_mode,enabled,authz_version,row_version,created_at,updated_at FROM iam_system_subjects ORDER BY system_id"),[&](QSqlQuery &q){
        identity::SystemSubject r{q.value(0).toString(),q.value(1).toString(),q.value(2).toString(),q.value(3).toString(),q.value(4).toString(),q.value(5).toString(),q.value(6).toString(),boolean(q.value(7)),number(q.value(8)),number(q.value(9)),utc(q.value(10)),utc(q.value(11))};
        const auto bytes=SystemSubjectPackageCodec::encode(r);c.write(SystemSubjectPackageCodec::descriptor().participantId,bytes);hashRecord(c.authzHash,bytes);
    });
    for(const auto &p:c.result.projects){IdentityDirectoryPackageRecord r;r.projectId=p.projectId;c.write(IdentityDirectoryPackageCodec::descriptor().participantId,IdentityDirectoryPackageCodec::encode(r));}
    c.scan(QStringLiteral("SELECT project_id,user_id FROM iam_project_users ORDER BY project_id,user_id"),[&](QSqlQuery &q){
        IdentityDirectoryPackageRecord r;r.projectId=q.value(0).toString();r.userIds.append(q.value(1).toString());c.write(IdentityDirectoryPackageCodec::descriptor().participantId,IdentityDirectoryPackageCodec::encode(r));++c.observedTableRows[QStringLiteral("iam_project_users")];
    });
    c.scan(QStringLiteral("SELECT project_id,role_id FROM iam_project_roles ORDER BY project_id,role_id"),[&](QSqlQuery &q){
        IdentityDirectoryPackageRecord r;r.projectId=q.value(0).toString();r.roleIds.append(q.value(1).toString());c.write(IdentityDirectoryPackageCodec::descriptor().participantId,IdentityDirectoryPackageCodec::encode(r));++c.observedTableRows[QStringLiteral("iam_project_roles")];
    });
    c.scan(QStringLiteral("SELECT audit_sequence,audit_id,project_id,actor_id,action,subject_type,subject_id,outcome,occurred_at,detail_json,module_id,request_id,session_id,source_id,reason_code,task_id,command_id,config_revision,authz_version,payload_sha256 FROM iam_administration_audit ORDER BY audit_sequence"),[&](QSqlQuery &q){
        IdentityAuditPackageRecord r;r.stableId=q.value(1).toString();auto &a=r.record;a.auditId=QString::number(number(q.value(0)));a.projectId=q.value(2).toString();a.actorId=q.value(3).toString();a.action=q.value(4).toString();a.subjectType=q.value(5).toString();a.subjectId=q.value(6).toString();a.outcome=q.value(7).toString();a.occurredAtUtc=utc(q.value(8));a.details=object(q.value(9).toByteArray());a.moduleId=q.value(10).toString();auto &ctx=a.auditContext;ctx.requestId=q.value(11).toString();ctx.sessionId=q.value(12).toString();ctx.sourceId=q.value(13).toString();ctx.reasonCode=q.value(14).toString();ctx.taskId=q.value(15).toString();ctx.commandId=q.value(16).toString();ctx.configRevision=q.value(17).toString();ctx.authzVersion=number(q.value(18));a.payloadSha256=q.value(19).toByteArray();a.stableId=r.stableId;
        c.write(IdentityAuditPackageCodec::descriptor().participantId,IdentityAuditPackageCodec::encode(r));
    });
}
}
