#include "PackageRecoveryAuthorizationPrivate.h"
#include "powercommscada/identity/Session.h"
#include <QSqlQuery>
#include <QTimeZone>

namespace powercommscada::persistence::mysql::package_recovery {
namespace {
DbError rejected(){return {DbErrorCode::PermissionDenied,QStringLiteral("恢复当前主体不可用"),QStringLiteral("RECOVERY_LOCKED_SUBJECT_UNAVAILABLE"),false};}
QDateTime utc(const QVariant &v){auto t=v.toDateTime();t.setTimeZone(QTimeZone::UTC);return t;}
class PinnedGrantProvider final:public project::IInstancePackageAuthorizationProvider{
public:
    project::DeploymentInstanceGrantProvider source;QString grantId;
    PinnedGrantProvider(QString instance,project::DeploymentInstanceGrantProvider::SubjectReader reader,
        project::DeploymentInstanceGrantProvider::ProtectedConfigurationReader configuration,QString id)
        :source(std::move(instance),std::move(reader),std::move(configuration)),grantId(std::move(id)){}
    DbResult<project::CurrentInstancePackageAuthorization> readCurrent(QStringView instance,const project::PackageOperationActor &actor)override{
        auto current=source.readCurrent(instance,actor);if(!current)return current;
        auto value=current.takeValue();QVector<project::InstanceGrant> pinned;
        for(const auto &grant:value.grants)if(grant.grantId==grantId)pinned.append(grant);
        value.grants=std::move(pinned);return DbResult<project::CurrentInstancePackageAuthorization>::success(std::move(value));
    }
};
DbResult<project::CurrentPackageSubject> subject(QSqlDatabase &db,const project::PackageOperationActor &actor,const QDateTime &now){
    using R=DbResult<project::CurrentPackageSubject>;identity::LoginIdentityRecord account;identity::SessionRecord session;
    // No aliases and no nested active streaming result. Payload lengths are
    // bounded in SQL before QByteArray materialization, matching current IAM.
    {QSqlQuery q(db);q.prepare(QStringLiteral("SELECT user_id,username,username_normalized,display_name,enabled,password_change_required,authz_version,row_version,created_at,updated_at FROM iam_users WHERE user_id=?"));q.addBindValue(actor.subjectId);
        if(!q.exec()||!q.next())return R::failure(rejected());
        account.user={q.value(0).toString(),q.value(1).toString(),q.value(2).toString(),q.value(3).toString(),q.value(4).toInt()==1,q.value(5).toInt()==1,q.value(6).toULongLong(),q.value(7).toULongLong(),utc(q.value(8)),utc(q.value(9))};}
    {QSqlQuery q(db);q.prepare(QStringLiteral("SELECT algorithm,format_version,iterations,salt,derived_key,pepper_ref FROM iam_password_credentials WHERE user_id=? AND OCTET_LENGTH(salt)<=64 AND OCTET_LENGTH(derived_key)<=64 AND OCTET_LENGTH(algorithm)<=128 AND OCTET_LENGTH(pepper_ref)<=256"));q.addBindValue(actor.subjectId);
        if(!q.exec()||!q.next())return R::failure(rejected());
        account.password={q.value(0).toString(),q.value(1).toInt(),q.value(2).toInt(),q.value(3).toByteArray(),q.value(4).toByteArray(),q.value(5).toString()};}
    {QSqlQuery q(db);q.prepare(QStringLiteral("SELECT session_id,user_id,token_hash,authz_version_at_issue,created_at,last_activity_at,idle_expires_at,absolute_expires_at,revoked_at,revoke_reason,row_version FROM iam_sessions WHERE session_id=? AND OCTET_LENGTH(token_hash)=32"));q.addBindValue(actor.sessionId);
        if(!q.exec()||!q.next())return R::failure(rejected());
        session={q.value(0).toString(),q.value(1).toString(),q.value(2).toByteArray(),q.value(3).toULongLong(),utc(q.value(4)),utc(q.value(5)),utc(q.value(6)),utc(q.value(7)),utc(q.value(8)),q.value(9).toString(),q.value(10).toULongLong()};}
    return project::DeploymentInstanceGrantProvider::humanSessionSubject(actor,account,session,now);
}
}
std::unique_ptr<project::IInstancePackageAuthorizationProvider> pinnedRecoveryAuthorizationProvider(
    QSqlDatabase &db,QString instanceId,
    project::DeploymentInstanceGrantProvider::ProtectedConfigurationReader configuration,
    QString expectedGrantId,std::function<QDateTime()> clock){
    if(!clock)clock=[]{return QDateTime::currentDateTimeUtc();};
    return std::make_unique<PinnedGrantProvider>(std::move(instanceId),
        [&db,clock](const project::PackageOperationActor &actor){return subject(db,actor,clock());},
        std::move(configuration),std::move(expectedGrantId));
}
ExclusiveTransaction::SqlAuthorization recoverySqlAuthorization(
    project::PackageOperationAuthorizationRequest request,
    project::DeploymentInstanceGrantProvider::ProtectedConfigurationReader configuration,
    QString expectedGrantId,std::function<QDateTime()> clock){
    if(!clock)clock=[]{return QDateTime::currentDateTimeUtc();};
    return [request=std::move(request),configuration=std::move(configuration),expectedGrantId=std::move(expectedGrantId),clock=std::move(clock)](QSqlDatabase &db,QString *error){
        if(request.operation!=project::InstancePackageOperation::BackupRestore
            ||request.stage!=project::PackageAuthorizationStage::Commit||expectedGrantId.isEmpty()
            ||request.taskOwnerSubjectId.isEmpty()||request.taskOwnerSubjectId!=request.actor.subjectId){
            if(error)*error=QStringLiteral("RECOVERY_LOCKED_AUTHORIZATION_CONTEXT_INVALID");return false;
        }
        auto pinned=pinnedRecoveryAuthorizationProvider(db,request.instanceId,configuration,expectedGrantId,clock);
        project::PackageOperationAuthorization authorization(*pinned,clock);const auto result=authorization.authorize(request);
        if(!result||result.value().grantId!=expectedGrantId){if(error)*error=QStringLiteral("RECOVERY_LOCKED_AUTHORIZATION_REJECTED");return false;}
        return true;
    };
}
}
