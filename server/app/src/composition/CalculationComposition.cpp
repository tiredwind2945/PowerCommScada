#include "powercommscada/app/CalculationComposition.h"
#include "powercommscada/persistence/mysql/MySqlCalculationRepository.h"
namespace powercommscada::app {
namespace {
using LoadResult=persistence::DbResult<QVector<project::CalculationConfiguration>>;
LoadResult load(const AppConfig::IdentitySettings &settings,const std::shared_ptr<const ISecretProvider> &secrets,
                std::unique_ptr<persistence::mysql::MySqlCalculationRepository> &repository) {
    const auto unavailable=[] {return LoadResult::failure({persistence::DbErrorCode::Unavailable,
        QStringLiteral("中心计算配置不可用"),QStringLiteral("CALCULATION_LOAD_UNAVAILABLE"),false});};
    if(!settings.enabled||!secrets)return unavailable();
    if(repository){auto result=repository->publishedConfigurations();if(!result)repository.reset();return result;}
    QString password;
    struct Wipe {QString &secret;~Wipe(){secret.fill(QChar{});}} wipe{password};
    if(!settings.mysql.allowEmptyPassword){auto secret=secrets->resolve(settings.mysql.passwordSecretRef);
        if(!secret.succeeded())return unavailable();password=QString::fromUtf8(secret.value->bytes());}
    persistence::mysql::MySqlProbeConfig config;
    config.host=settings.mysql.host;config.port=settings.mysql.port;config.databaseName=settings.mysql.databaseName;
    config.username=settings.mysql.username;config.connectOptions=settings.mysql.connectOptions;
    auto connected=persistence::mysql::MySqlCalculationRepository::connect(config,password);
    if(!connected)return LoadResult::failure(connected.error());
    repository=connected.takeValue();
    auto result=repository->publishedConfigurations();if(!result)repository.reset();return result;
}
}
CalculationRuntime::Loader createMySqlCalculationLoader(AppConfig::IdentitySettings settings,
    std::shared_ptr<const ISecretProvider> secrets) {
    auto repository=std::make_shared<std::unique_ptr<persistence::mysql::MySqlCalculationRepository>>();
    return {[settings=std::move(settings),secrets=std::move(secrets),repository] {
        return load(settings,secrets,*repository);
    },[repository]{repository->reset();}};
}
}
