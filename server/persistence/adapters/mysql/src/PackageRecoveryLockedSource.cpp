#include "PackageRecoveryLockedSourcePrivate.h"
#include "PackageIsolationPersistencePrivate.h"

namespace powercommscada::persistence::mysql::package_recovery {
namespace {
using namespace project;
DbError rejected(QString code){return {DbErrorCode::InvalidData,QStringLiteral("恢复持锁源复核未完成"),std::move(code),false};}
template<class T> DbResult<T> readOnly(){return DbResult<T>::failure(rejected(QStringLiteral("RECOVERY_LOCKED_SOURCE_READ_ONLY")));}
class BoundSource final:public IPackageRecoveryIsolationRepository {
    ExclusiveTransaction &transaction;
    const PackageCaptureControl &outer;
    const PackageRecoveryTargetBinding &binding;
public:
    BoundSource(ExclusiveTransaction &t,const PackageCaptureControl &c,const PackageRecoveryTargetBinding &b)
        :transaction(t),outer(c),binding(b){}
    DbResult<PackageRecoveryIsolationMutation> begin(const PackageRecoveryIsolationBegin &,const PackageCaptureControl &)override{return readOnly<PackageRecoveryIsolationMutation>();}
    DbResult<PackageRecoveryGeneration> append(const PackageRecoveryIsolationAppend &,const PackageCaptureControl &)override{return readOnly<PackageRecoveryGeneration>();}
    DbResult<PackageRecoveryIsolationMutation> seal(const PackageRecoveryIsolationSeal &,const PackageCaptureControl &)override{return readOnly<PackageRecoveryIsolationMutation>();}
    DbResult<PackageRecoveryIsolationMutation> abort(const PackageRecoveryIsolationAbort &,const PackageCaptureControl *)override{return readOnly<PackageRecoveryIsolationMutation>();}
    DbResult<quint64> reconcileInterrupted()override{return readOnly<quint64>();}
    DbResult<std::optional<PackageRecoveryIsolationMutation>> findByJob(QStringView job,QStringView actor)override{
        using R=DbResult<std::optional<PackageRecoveryIsolationMutation>>;
        auto gate=transaction.checkBoundAuthorization(outer);if(!gate)return R::failure(gate.error());
        auto result=package_isolation::readByJobWithinTransaction(transaction.database(),job,actor);
        if(!result)return result;
        gate=transaction.checkBoundAuthorization(outer);if(!gate)return R::failure(gate.error());
        return result;
    }
    DbResult<quint64> visitChunks(QStringView id,QStringView actor,quint64 version,
        const PackageCaptureControl &control,const PackageRecoveryChunkVisitor &visitor)override{
        auto bounded=control;
        bounded.authorize=[&](QString *error){
            const auto held=transaction.checkBoundAuthorization(outer);
            if(!held){if(error)*error=held.error().diagnosticCode;return false;}
            return control.check(error);
        };
        return package_isolation::visitChunksWithinTransaction(transaction.database(),id,actor,version,binding,bounded,visitor);
    }
};
class BoundTarget final:public IPackageRecoveryTargetRepository {
    ExclusiveTransaction &transaction;const PackageCaptureControl &outer;const PackageRecoveryTargetBinding &binding;
public:
    BoundTarget(ExclusiveTransaction &t,const PackageCaptureControl &c,const PackageRecoveryTargetBinding &b):transaction(t),outer(c),binding(b){}
    DbResult<PackageRecoveryTargetSnapshot> capture(const PackageCaptureControl &control,const PackageRecoveryCatalogLimits &limits)override{
        const auto held=transaction.checkBoundAuthorization(outer);
        if(!held)return DbResult<PackageRecoveryTargetSnapshot>::failure(held.error());
        auto bounded=control;
        if(outer.deadline<bounded.deadline)bounded.deadline=outer.deadline;
        bounded.isCancelled=[&]{return (outer.isCancelled&&outer.isCancelled())||(control.isCancelled&&control.isCancelled());};
        return transaction.captureTarget(binding,bounded,limits);
    }
};
bool sameActor(const PackageOperationActor &a,const PackageOperationActor &b){return a.subjectId==b.subjectId&&a.sessionId==b.sessionId&&a.authzVersion==b.authzVersion;}
bool sameBinding(const PackageRecoveryTargetBinding &a,const PackageRecoveryTargetBinding &b){return a.instanceId==b.instanceId&&a.deploymentId==b.deploymentId&&a.identityDomainId==b.identityDomainId;}
}
DbResult<project::PackageRecoveryCommitCheck> checkLockedStoredPlan(
    ExclusiveTransaction &transaction,const project::PackageRecoveryTargetBinding &binding,
    const project::PackageOperationAuthorizationRequest &request,
    project::DeploymentInstanceGrantProvider::ProtectedConfigurationReader configuration,
    QString expectedGrantId,const project::PackageRecoveryStoredPlan &stored,
    project::IPackageRecoveryDependencyProvider &dependencies,project::IPackageRecoveryIsolationKeyProvider &keys,
    const project::PackageCaptureControl &control,const project::PackageCancellationToken *token,
    const project::PackageRecoveryCatalogLimits &limits,std::function<QDateTime()> clock,
    project::PackageRecoveryProjectRecords *outRecords){
    using R=DbResult<project::PackageRecoveryCommitCheck>;
    const auto stop=[&](DbError error){transaction.rollback();return R::failure(std::move(error));};
    if(outRecords)*outRecords={};
    try{
        if(!clock)clock=[]{return QDateTime::currentDateTimeUtc();};
        const auto held=transaction.checkBoundAuthorization(control);if(!held)return R::failure(held.error());
        if(!project::validatePackageRecoveryTargetBinding(binding)||!project::validatePackageRecoveryCatalogLimits(limits)
            ||request.instanceId!=binding.instanceId||request.operation!=project::InstancePackageOperation::BackupRestore
            ||request.stage!=project::PackageAuthorizationStage::Commit||!configuration||expectedGrantId.isEmpty()
            ||request.taskOwnerSubjectId!=request.actor.subjectId||!sameActor(request.actor,stored.plan.actor)
            ||expectedGrantId!=stored.plan.grantId||!sameBinding(binding,stored.plan.target.binding))
            return stop(rejected(QStringLiteral("RECOVERY_LOCKED_SOURCE_CONTEXT_INVALID")));
        auto provider=pinnedRecoveryAuthorizationProvider(transaction.database(),binding.instanceId,std::move(configuration),expectedGrantId,clock);
        project::PackageOperationAuthorization authorization(*provider,clock);
        const auto authorized=authorization.authorize(request,token);if(!authorized)return stop(authorized.error());
        BoundSource source(transaction,control,binding);BoundTarget target(transaction,control,binding);
        project::PackageRecoveryStoredSourceService service(binding.instanceId,source,target,dependencies,keys,authorization,limits,30000,clock);
        project::PackageRecoveryCommitCheck result;QString error;
        project::PackageRecoveryProjectRecords records;
        const bool checkedRecords=outRecords
            ?service.checkProjectRecordsBeforeCommit(stored,request.actor,token,&result,&records,&error)
            :service.checkBeforeCommit(stored,request.actor,token,&result,&error);
        if(!checkedRecords)return stop(rejected(error));
        const auto final=transaction.checkBoundAuthorization(control);if(!final)return R::failure(final.error());
        const auto checked=clock();
        if(!checked.isValid()||checked<stored.plan.createdAtUtc||checked>=stored.plan.expiresAtUtc||(token&&token->cancelled()))
            return stop(rejected(QStringLiteral("RECOVERY_PLAN_EXPIRED_OR_CANCELLED")));
        result.revalidatedAtUtc=checked.toUTC();
        if(outRecords)*outRecords=std::move(records);
        return R::success(std::move(result));
    }catch(...){return stop(rejected(QStringLiteral("RECOVERY_LOCKED_SOURCE_PROVIDER_FAILED")));}
}
}
