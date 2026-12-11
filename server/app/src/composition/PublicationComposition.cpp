#include "powercommscada/app/PublicationComposition.h"

#include "powercommscada/persistence/mysql/MySqlPublicationTaskRepository.h"

#include <utility>

namespace powercommscada::app {
namespace {

void wipe(QString &value)
{
    value.detach();
    for (QChar &character : value) character = QChar{};
    value.clear();
}

class ScopedStringWipe final
{
public:
    explicit ScopedStringWipe(QString &value) : m_value(value) {}
    ~ScopedStringWipe() { wipe(m_value); }
private:
    QString &m_value;
};

} // namespace

std::unique_ptr<project::BoundedPublicationPreparationWorker>
createMySqlPublicationPreparationWorker(
    const AppConfig::IdentitySettings &settings,
    std::shared_ptr<const ISecretProvider> secrets,
    QSet<QString> startupProjectIds,
    QString *error,
    std::shared_ptr<PowerComm::ForwardWire::RuntimeBundleBudget> partitionBudget)
{
    if (!settings.enabled || !secrets) {
        if (error) *error = QStringLiteral("发布准备需要已启用的身份服务和部署密钥提供器");
        return nullptr;
    }
    project::PublicationPreparationPolicy policy;
    policy.maximumInFlightRequests = 16;
    policy.startupProjectIds = std::move(startupProjectIds);
    policy.enableBundleTaskCreation = true;
    policy.taskCreationBudget = std::make_shared<PowerComm::ForwardWire::RuntimeBundleBudget>(
        PowerComm::ForwardWire::RuntimeBundleBudget::MaximumBytes);
    if(partitionBudget){policy.taskCreationBudget=partitionBudget;policy.bundleBudget=partitionBudget;policy.enableBundleDispatch=true;}
    constexpr unsigned long idleTimeoutMilliseconds = 60000;
    return std::make_unique<project::BoundedPublicationPreparationWorker>(
        createMySqlPublicationTaskRepositoryFactory(settings,std::move(secrets)),
        std::move(policy), idleTimeoutMilliseconds);
}
project::PublicationTaskRepositoryFactory createMySqlPublicationTaskRepositoryFactory(
    AppConfig::IdentitySettings settings,std::shared_ptr<const ISecretProvider> secrets)
{
    return [settings, secrets = std::move(secrets)](QString *factoryError)
            -> std::unique_ptr<project::IPublicationTaskRepository> {
            QString password;
            ScopedStringWipe passwordWipe(password);
            if (!settings.mysql.allowEmptyPassword) {
                const SecretResolution secret = secrets->resolve(
                    settings.mysql.passwordSecretRef);
                if (!secret.succeeded()) {
                    if (factoryError)
                        *factoryError = QStringLiteral("无法解析发布准备数据库口令引用（%1）")
                            .arg(secret.diagnosticCode);
                    return nullptr;
                }
                password = QString::fromUtf8(secret.value->bytes());
            }
            persistence::mysql::MySqlProbeConfig connection;
            connection.host = settings.mysql.host;
            connection.port = settings.mysql.port;
            connection.databaseName = settings.mysql.databaseName;
            connection.username = settings.mysql.username;
            connection.connectOptions = settings.mysql.connectOptions;
            auto repository =
                persistence::mysql::MySqlPublicationTaskRepository::connect(
                    connection, password);
            if (!repository) {
                if (factoryError)
                    *factoryError = QStringLiteral("MySQL 发布任务仓储初始化失败（%1）")
                        .arg(repository.error().diagnosticCode);
                return nullptr;
            }
            return repository.takeValue();
        };
}

} // namespace powercommscada::app
