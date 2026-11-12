#include "powercommscada/project/PackageOperationAuthorization.h"
#include "powercommscada/identity/IIdentityRepository.h"
#include "powercommscada/identity/ISessionRepository.h"
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <algorithm>
#ifdef Q_OS_UNIX
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace powercommscada::project {
namespace {
using persistence::DbErrorCode;
persistence::DbError failure(QString diagnostic, DbErrorCode code = DbErrorCode::PermissionDenied) {
    return {code, QStringLiteral("实例工程包操作未获当前授权"), std::move(diagnostic), code == DbErrorCode::Unavailable};
}
bool id(QStringView text) {
    static const QRegularExpression pattern(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9._:-]{0,63}\\z"));
    return pattern.matchView(text).hasMatch();
}
const QSet<QString> &permissions() {
    static const QSet<QString> result{"backup.full.export","backup.full.restore","iam.export","iam.import","secret.export","secret.import"};
    return result;
}
bool validGrant(const InstanceGrant &grant,QStringView instanceId) {
    return id(grant.grantId)&&id(grant.instanceId)&&id(grant.subjectId)&&grant.instanceId==instanceId
        &&grant.authzVersion>0&&grant.validFromUtc.isValid()&&grant.validUntilUtc.isValid()
        &&grant.validFromUtc<grant.validUntilUtc&&(grant.permissions-permissions()).isEmpty();
}
bool validConfiguration(const InstanceGrantConfiguration &configuration) {
    if(configuration.schemaVersion!=1||!id(configuration.instanceId)
        ||configuration.grants.size()>InstanceGrantConfigurationCodec::MaximumGrants)return false;
    QSet<QString> seen;
    for(const auto &grant:configuration.grants){
        if(!validGrant(grant,configuration.instanceId)||seen.contains(grant.grantId))return false;
        seen.insert(grant.grantId);
    }
    return true;
}
bool validStage(PackageAuthorizationStage stage) {
    switch(stage){
    case PackageAuthorizationStage::Create:case PackageAuthorizationStage::Validate:
    case PackageAuthorizationStage::Capture:case PackageAuthorizationStage::Commit:
    case PackageAuthorizationStage::Query:case PackageAuthorizationStage::Download:return true;
    }
    return false;
}
bool utc(const QJsonValue &value,QDateTime *result) {
    if(!value.isString())return false;
    *result=QDateTime::fromString(value.toString(),Qt::ISODateWithMs);
    return result->isValid()&&result->toUTC().toString(Qt::ISODateWithMs)==value.toString();
}
bool unsignedVersion(const QJsonValue &value,quint64 *out) {
    if(!value.isString())return false;
    bool ok=false;*out=value.toString().toULongLong(&ok);
    return ok&&*out>0&&QString::number(*out)==value.toString();
}
bool actorMatches(const PackageOperationActor &a,const PackageOperationActor &b) {
    return a.subjectId==b.subjectId&&a.sessionId==b.sessionId&&a.authzVersion==b.authzVersion;
}
bool authenticatedHuman(const CurrentPackageSubject &subject,const PackageOperationActor &actor) {
    return subject.kind==PackageSubjectKind::HumanUser&&subject.enabled&&subject.sessionValid
        &&!subject.passwordChangeRequired&&subject.sensitiveActionsAllowed&&actorMatches(subject.actor,actor);
}
#ifdef Q_OS_UNIX
struct FileDescriptor {
    int value=-1;
    ~FileDescriptor(){if(value>=0)::close(value);}
    void replace(int next){if(value>=0)::close(value);value=next;}
};
bool sameFileState(const struct stat &a,const struct stat &b) {
    const bool common=a.st_dev==b.st_dev&&a.st_ino==b.st_ino&&a.st_uid==b.st_uid&&a.st_mode==b.st_mode
        &&a.st_nlink==b.st_nlink&&a.st_size==b.st_size&&a.st_mtime==b.st_mtime&&a.st_ctime==b.st_ctime;
#ifdef Q_OS_LINUX
    return common&&a.st_mtim.tv_nsec==b.st_mtim.tv_nsec&&a.st_ctim.tv_nsec==b.st_ctim.tv_nsec;
#elif defined(Q_OS_DARWIN)
    return common&&a.st_mtimespec.tv_nsec==b.st_mtimespec.tv_nsec&&a.st_ctimespec.tv_nsec==b.st_ctimespec.tv_nsec;
#else
    return common;
#endif
}
#endif
}
QByteArray InstanceGrantConfigurationCodec::encode(const InstanceGrantConfiguration &configuration) {
    if(!validConfiguration(configuration))return {};
    QJsonArray grants;
    for(const auto &grant:configuration.grants){
        auto values=grant.permissions.values();std::sort(values.begin(),values.end());QJsonArray actions;
        for(const auto &value:values)actions.append(value);
        grants.append(QJsonObject{{"grantId",grant.grantId},{"instanceId",grant.instanceId},{"subjectId",grant.subjectId},
            {"permissions",actions},{"authzVersion",QString::number(grant.authzVersion)},
            {"validFrom",grant.validFromUtc.toUTC().toString(Qt::ISODateWithMs)},
            {"validUntil",grant.validUntilUtc.toUTC().toString(Qt::ISODateWithMs)},{"enabled",grant.enabled}});
    }
    const auto bytes=QJsonDocument(QJsonObject{{"schemaVersion",1},{"instanceId",configuration.instanceId},{"grants",grants}}).toJson(QJsonDocument::Compact);
    return bytes.size()<=MaximumBytes?bytes:QByteArray{};
}
bool InstanceGrantConfigurationCodec::decode(QByteArrayView bytes,InstanceGrantConfiguration *configuration,QString *error) {
    const auto invalid=[&]{if(error)*error=QStringLiteral("实例授权部署配置字段、版本或范围无效");return false;};
    if(!configuration||bytes.isEmpty()||bytes.size()>MaximumBytes)return invalid();
    QJsonParseError parse;const auto document=QJsonDocument::fromJson(bytes.toByteArray(),&parse);const auto root=document.object();
    if(parse.error!=QJsonParseError::NoError||!document.isObject()||root.size()!=3||root["schemaVersion"]!=1
        ||!root["instanceId"].isString()||!root["grants"].isArray()||root["grants"].toArray().size()>MaximumGrants)return invalid();
    InstanceGrantConfiguration result;result.instanceId=root["instanceId"].toString();
    for(const auto &value:root["grants"].toArray()){
        if(!value.isObject())return invalid();const auto object=value.toObject();
        if(object.size()!=8||!object["grantId"].isString()||!object["instanceId"].isString()||!object["subjectId"].isString()
            ||!object["permissions"].isArray()||object["permissions"].toArray().size()>6||!object["enabled"].isBool())return invalid();
        InstanceGrant grant;grant.grantId=object["grantId"].toString();grant.instanceId=object["instanceId"].toString();grant.subjectId=object["subjectId"].toString();grant.enabled=object["enabled"].toBool();
        if(!unsignedVersion(object["authzVersion"],&grant.authzVersion)||!utc(object["validFrom"],&grant.validFromUtc)||!utc(object["validUntil"],&grant.validUntilUtc))return invalid();
        for(const auto &action:object["permissions"].toArray()){
            if(!action.isString()||grant.permissions.contains(action.toString()))return invalid();grant.permissions.insert(action.toString());
        }
        result.grants.append(grant);
    }
    if(!validConfiguration(result))return invalid();*configuration=std::move(result);if(error)error->clear();return true;
}
DeploymentInstanceGrantProvider::DeploymentInstanceGrantProvider(QString instanceId,SubjectReader subject,ProtectedConfigurationReader configuration)
    :m_instanceId(std::move(instanceId)),m_subject(std::move(subject)),m_configuration(std::move(configuration)){}
DeploymentInstanceGrantProvider::ProtectedConfigurationReader DeploymentInstanceGrantProvider::protectedFileReader(QString path) {
    return [path=std::move(path)]()->persistence::DbResult<QByteArray>{
        using R=persistence::DbResult<QByteArray>;
        const auto denied=[] {return R::failure(failure(QStringLiteral("INSTANCE_GRANT_PROTECTED_FILE_UNAVAILABLE"),DbErrorCode::Unavailable));};
#ifdef Q_OS_UNIX
        // Open each component relative to an already checked directory. A
        // pathname pre-check followed by QFile::open would permit a link swap.
        if(!QDir::isAbsolutePath(path)||QDir::cleanPath(path)!=path||path.contains(QChar::Null))return denied();
        const auto parts=path.split('/',Qt::SkipEmptyParts);
        if(parts.size()<2)return denied();
        const auto owner=::geteuid();
        FileDescriptor directory{::open("/",O_RDONLY|O_DIRECTORY|O_CLOEXEC)};
        if(directory.value<0)return denied();
        for(qsizetype index=0;index<parts.size()-1;++index){
            const auto name=QFile::encodeName(parts[index]);
            const int next=::openat(directory.value,name.constData(),O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
            if(next<0)return denied();
            directory.replace(next);struct stat information{};
            if(::fstat(directory.value,&information)!=0||!S_ISDIR(information.st_mode)
                ||(information.st_uid!=owner&&information.st_uid!=0))return denied();
            // The sticky root-owned /tmp ancestor is permitted; the direct
            // parent itself must remain private and service-owned.
            const bool stickyRoot=information.st_uid==0&&(information.st_mode&S_ISVTX);
            if((information.st_mode&0022)&&!stickyRoot)return denied();
            if(index==parts.size()-2&&(information.st_uid!=owner||(information.st_mode&0077)))return denied();
        }
        const auto name=QFile::encodeName(parts.last());
        FileDescriptor file{::openat(directory.value,name.constData(),O_RDONLY|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK)};
        struct stat before{};
        if(file.value<0||::fstat(file.value,&before)!=0||!S_ISREG(before.st_mode)||before.st_uid!=owner
            ||before.st_nlink!=1||(before.st_mode&0177)||before.st_size<1
            ||before.st_size>InstanceGrantConfigurationCodec::MaximumBytes)return denied();
        QByteArray bytes(static_cast<qsizetype>(before.st_size),Qt::Uninitialized);qsizetype position=0;
        while(position<bytes.size()){
            const auto amount=::read(file.value,bytes.data()+position,static_cast<size_t>(bytes.size()-position));
            if(amount<0&&errno==EINTR)continue;
            if(amount<=0)return denied();position+=amount;
        }
        char extra;struct stat after{};
        if(::read(file.value,&extra,1)!=0||::fstat(file.value,&after)!=0||!sameFileState(before,after))return denied();
        return R::success(std::move(bytes));
#else
        Q_UNUSED(path);
        return denied();
#endif
    };
}
DeploymentInstanceGrantProvider::SubjectReader DeploymentInstanceGrantProvider::humanSessionReader(
    identity::IIdentityRepository &identities,identity::ISessionRepository &sessions,std::function<QDateTime()> clock) {
    if(!clock)clock=[]{return QDateTime::currentDateTimeUtc();};
    return [&identities,&sessions,clock=std::move(clock)](const PackageOperationActor &actor)->persistence::DbResult<CurrentPackageSubject>{
        using R=persistence::DbResult<CurrentPackageSubject>;
        const auto now=clock();
        if(!now.isValid()||!id(actor.subjectId)||!id(actor.sessionId)||!actor.authzVersion)
            return R::failure(failure(QStringLiteral("INSTANCE_GRANT_SESSION_CONTEXT_INVALID")));
        const auto user=identities.findById(actor.subjectId);const auto session=sessions.findById(actor.sessionId);
        if(!user||!session)return R::failure(failure(QStringLiteral("INSTANCE_GRANT_SESSION_REPOSITORY_UNAVAILABLE"),DbErrorCode::Unavailable));
        if(!user.value()||!session.value())
            return R::failure(failure(QStringLiteral("INSTANCE_GRANT_SESSION_INACTIVE")));
        return humanSessionSubject(actor,*user.value(),*session.value(),now);
    };
}
persistence::DbResult<CurrentPackageSubject> DeploymentInstanceGrantProvider::humanSessionSubject(
    const PackageOperationActor &actor,const identity::LoginIdentityRecord &account,
    const identity::SessionRecord &session,const QDateTime &now){
    using R=persistence::DbResult<CurrentPackageSubject>;
    if(!now.isValid()||!id(actor.subjectId)||!id(actor.sessionId)||!actor.authzVersion)
        return R::failure(failure(QStringLiteral("INSTANCE_GRANT_SESSION_CONTEXT_INVALID")));
    if(!identity::validateLoginIdentityRecord(account)||!identity::validateSessionRecord(session)
        ||account.user.userId!=actor.subjectId||session.userId!=actor.subjectId
        ||account.user.authzVersion!=actor.authzVersion||session.sessionId!=actor.sessionId
        ||identity::SessionTokenService{}.evaluate(session,account.user,now)!=identity::SessionState::Active)
        return R::failure(failure(QStringLiteral("INSTANCE_GRANT_SESSION_INACTIVE")));
    CurrentPackageSubject result;result.actor=actor;result.kind=PackageSubjectKind::HumanUser;
    result.enabled=account.user.enabled;result.sessionValid=true;result.passwordChangeRequired=false;
    result.sensitiveActionsAllowed=true;
    result.sessionExpiresAtUtc=std::min(session.idleExpiresAtUtc,session.absoluteExpiresAtUtc);
    return R::success(std::move(result));
}
persistence::DbResult<CurrentInstancePackageAuthorization> DeploymentInstanceGrantProvider::readCurrent(QStringView instanceId,const PackageOperationActor &actor) {
    using R=persistence::DbResult<CurrentInstancePackageAuthorization>;
    if(!id(m_instanceId)||instanceId!=m_instanceId||!m_subject||!m_configuration)
        return R::failure(failure(QStringLiteral("INSTANCE_GRANT_PROVIDER_UNAVAILABLE"),DbErrorCode::Unavailable));
    try{
        const auto subject=m_subject(actor);
        if(!subject)return R::failure(failure(QStringLiteral("INSTANCE_GRANT_SUBJECT_READ_FAILED"),DbErrorCode::Unavailable));
        if(!authenticatedHuman(subject.value(),actor))return R::failure(failure(QStringLiteral("INSTANCE_GRANT_AUTHENTICATED_HUMAN_REQUIRED")));
        const auto bytes=m_configuration();
        if(!bytes)return R::failure(failure(QStringLiteral("INSTANCE_GRANT_CONFIGURATION_READ_FAILED"),DbErrorCode::Unavailable));
        InstanceGrantConfiguration configuration;
        if(!InstanceGrantConfigurationCodec::decode(bytes.value(),&configuration)||configuration.instanceId!=m_instanceId)
            return R::failure(failure(QStringLiteral("INSTANCE_GRANT_CONFIGURATION_INVALID"),DbErrorCode::InvalidData));
        // A configuration read is a sensitive boundary too. Re-evaluate the
        // session after it to observe revocation or forced password changes.
        const auto refreshed=m_subject(actor);
        if(!refreshed)return R::failure(failure(QStringLiteral("INSTANCE_GRANT_SUBJECT_READ_FAILED"),DbErrorCode::Unavailable));
        if(!authenticatedHuman(refreshed.value(),actor))return R::failure(failure(QStringLiteral("INSTANCE_GRANT_AUTHENTICATED_HUMAN_REQUIRED")));
        return R::success({m_instanceId,refreshed.value(),std::move(configuration.grants)});
    }catch(...){return R::failure(failure(QStringLiteral("INSTANCE_GRANT_PROVIDER_FAILED"),DbErrorCode::Unavailable));}
}
PackageOperationAuthorization::PackageOperationAuthorization(IInstancePackageAuthorizationProvider &provider,Clock clock)
    :m_provider(provider),m_clock(clock?std::move(clock):Clock([]{return QDateTime::currentDateTimeUtc();})){}
QSet<QString> PackageOperationAuthorization::requiredPermissions(InstancePackageOperation operation) {
    if(operation==InstancePackageOperation::BackupExport)return {"backup.full.export","iam.export","secret.export"};
    if(operation==InstancePackageOperation::BackupRestore)return {"backup.full.restore","iam.import","secret.import"};
    return {};
}
persistence::DbResult<PackageOperationAuthorizationReceipt> PackageOperationAuthorization::authorize(
    const PackageOperationAuthorizationRequest &request,const PackageCancellationToken *cancellation)const {
    using R=persistence::DbResult<PackageOperationAuthorizationReceipt>;
    const auto cancelled=[&]{return cancellation&&cancellation->cancelled();};
    const auto denied=[&](QString diagnostic,DbErrorCode code=DbErrorCode::PermissionDenied){return R::failure(failure(std::move(diagnostic),code));};
    if(cancelled())return denied(QStringLiteral("INSTANCE_PACKAGE_CANCELLED"),DbErrorCode::Conflict);
    const auto required=requiredPermissions(request.operation);
    if(!id(request.instanceId)||!id(request.actor.subjectId)||!id(request.actor.sessionId)||!request.actor.authzVersion
        ||required.isEmpty()||!validStage(request.stage)
        ||(!request.taskOwnerSubjectId.isEmpty()&&request.taskOwnerSubjectId!=request.actor.subjectId))
        return denied(QStringLiteral("INSTANCE_PACKAGE_CONTEXT_INVALID"));
    try{
        const auto current=m_provider.readCurrent(request.instanceId,request.actor);
        if(cancelled())return denied(QStringLiteral("INSTANCE_PACKAGE_CANCELLED"),DbErrorCode::Conflict);
        if(!current)return denied(QStringLiteral("INSTANCE_PACKAGE_AUTHORIZATION_UNAVAILABLE"),
            current.error().code==DbErrorCode::PermissionDenied?DbErrorCode::PermissionDenied:DbErrorCode::Unavailable);
        const auto now=m_clock();const auto &state=current.value();const auto &subject=state.subject;
        if(!now.isValid()||state.instanceId!=request.instanceId||subject.kind!=PackageSubjectKind::HumanUser
            ||!authenticatedHuman(subject,request.actor)
            ||!subject.sessionExpiresAtUtc.isValid()||(subject.sessionExpiresAtUtc != identity::SessionTokenService::noTimeoutMarker() && now>=subject.sessionExpiresAtUtc)
            ||state.grants.size()>InstanceGrantConfigurationCodec::MaximumGrants)
            return denied(QStringLiteral("INSTANCE_PACKAGE_CURRENT_SUBJECT_INVALID"));
        QSet<QString> grantIds;
        for(const auto &grant:state.grants){
            if(!validGrant(grant,state.instanceId)||grantIds.contains(grant.grantId))
                return denied(QStringLiteral("INSTANCE_PACKAGE_GRANT_INVALID"));
            grantIds.insert(grant.grantId);
        }
        for(const auto &grant:state.grants){
            if(!grant.enabled||grant.subjectId!=subject.actor.subjectId||grant.authzVersion!=subject.actor.authzVersion
                ||now<grant.validFromUtc||now>=grant.validUntilUtc||!(required-grant.permissions).isEmpty())continue;
            if(cancelled())return denied(QStringLiteral("INSTANCE_PACKAGE_CANCELLED"),DbErrorCode::Conflict);
            return R::success({request.instanceId,request.actor.subjectId,grant.grantId,subject.actor.authzVersion,request.operation,request.stage,now});
        }
        return denied(QStringLiteral("INSTANCE_PACKAGE_GRANT_REQUIRED"));
    }catch(...){return denied(QStringLiteral("INSTANCE_PACKAGE_PROVIDER_FAILED"),DbErrorCode::Unavailable);}
}
}
