#include "PackageRecoveryMaintenancePrivate.h"

namespace powercommscada::persistence::mysql::package_recovery {
DbResult<std::unique_ptr<ExclusiveTransaction>> acquireMaintenanceTransaction(
    const MySqlProbeConfig &config,QStringView password,
    std::shared_ptr<const project::IPackageRecoveryRuntimeGuard> runtime,
    const project::PackageCaptureControl &control,ExclusiveTransaction::SqlAuthorization authorization,
    StorageTransactionOptions options){
    using R=DbResult<std::unique_ptr<ExclusiveTransaction>>;
    if(!runtime||!authorization)return R::failure({DbErrorCode::PermissionDenied,
        QStringLiteral("恢复维护需要当前应用门禁和SQL授权"),QStringLiteral("RECOVERY_MAINTENANCE_CONTEXT_REQUIRED"),false});
    const auto locator=project::packageRecoveryStorageLocator(config.host,config.port,config.databaseName);
    auto bootstrap=control;
    const auto valid=[runtime,locator](QString *error){
        const auto result=runtime->check(locator);
        if(!result&&error)*error=result.error().diagnosticCode;return bool(result);
    };
    bootstrap.authorize=[valid,control](QString *error){return valid(error)&&control.check(error)&&valid(error);};
    auto current=[valid,authorization=std::move(authorization)](QSqlDatabase &db,QString *error){
        return valid(error)&&authorization(db,error)&&valid(error);
    };
    options.requireIdentityExclusion=true;
    return ExclusiveTransaction::acquire(config,password,bootstrap,options,std::move(current));
}
}
