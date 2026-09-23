#include "powercommscada/app/AuthenticationComposition.h"

#include "powercommscada/identity/AuthenticationService.h"
#include "powercommscada/identity/LoginAttemptLimiter.h"
#include "powercommscada/identity/PasswordVerificationExecutor.h"
#include "powercommscada/persistence/mysql/MySqlAuthorizationRepository.h"
#include "powercommscada/persistence/mysql/MySqlDefaultAdministratorBootstrap.h"
#include "powercommscada/persistence/mysql/MySqlIdentityRepository.h"
#include "powercommscada/persistence/mysql/MySqlSessionRepository.h"

#include <QUuid>
#include <QLoggingCategory>

#include <optional>
#include <utility>

namespace powercommscada::app {
namespace {

Q_LOGGING_CATEGORY(lcIdentityBootstrap, "scada.security.identity-bootstrap")

using persistence::mysql::MySqlAuthorizationRepository;
using persistence::mysql::MySqlIdentityRepository;
using persistence::mysql::MySqlProbeConfig;
using persistence::mysql::MySqlSessionRepository;

void wipe(QString &value)
{
    value.detach();
    for (QChar &character : value)
        character = QChar{};
    value.clear();
}

class ScopedStringWipe final
{
public:
    explicit ScopedStringWipe(QString &value)
        : m_value(value)
    {
    }
    ~ScopedStringWipe() { wipe(m_value); }

private:
    QString &m_value;
};

class ConfiguredPepperProvider final
    : public identity::IPasswordPepperProvider
{
public:
    ConfiguredPepperProvider(
        std::shared_ptr<const ISecretProvider> secrets,
        QHash<QString, QString> mappings)
        : m_secrets(std::move(secrets))
        , m_mappings(std::move(mappings))
    {
    }

    std::optional<QByteArray> resolve(QStringView pepperRef) const override
    {
        const auto mapping = m_mappings.constFind(pepperRef.toString());
        if (mapping == m_mappings.cend() || !m_secrets)
            return std::nullopt;
        SecretResolution resolution = m_secrets->resolve(*mapping);
        if (!resolution.succeeded() || resolution.value->isEmpty())
            return std::nullopt;
        return QByteArray(resolution.value->bytes().data(),
                          resolution.value->bytes().size());
    }

private:
    std::shared_ptr<const ISecretProvider> m_secrets;
    QHash<QString, QString> m_mappings;
};

QVector<identity::WorkspaceDefinition> registeredWorkspaces()
{
    return {
        {QStringLiteral("ops"), QStringLiteral("运行监控"),
         QStringLiteral("workspace.ops.enter"), QStringLiteral("/ops"),
         QStringLiteral("monitor"), 10, true},
        {QStringLiteral("engineering"), QStringLiteral("工程配置"),
         QStringLiteral("workspace.engineering.enter"),
         QStringLiteral("/engineering"), QStringLiteral("engineering"),
         20, true},
        {QStringLiteral("diagnostics"), QStringLiteral("调试维护"),
         QStringLiteral("workspace.diagnostics.enter"),
         QStringLiteral("/diagnostics"), QStringLiteral("diagnostics"),
         30, true},
    };
}

class MySqlAuthenticationBackend final
    : public identity::IIdentityBackend
{
public:
    MySqlAuthenticationBackend(
        std::unique_ptr<MySqlIdentityRepository> identities,
        std::unique_ptr<MySqlAuthorizationRepository> authorizations,
        std::unique_ptr<MySqlSessionRepository> sessions,
        ConfiguredPepperProvider peppers,
        identity::StoredPasswordHash dummyPasswordRecord,
        const AppConfig::IdentitySettings &settings)
        : m_identities(std::move(identities))
        , m_authorizations(std::move(authorizations))
        , m_sessions(std::move(sessions))
        , m_peppers(std::move(peppers))
        , m_passwords(m_hasher, m_peppers, settings.passwordWorkerCount,
                      settings.passwordMaximumInFlight)
        , m_service(*m_identities, *m_authorizations, *m_sessions,
                    m_passwords, m_attempts, std::move(dummyPasswordRecord),
                    registeredWorkspaces(), m_hasher)
        , m_sessionService(*m_identities, *m_authorizations, *m_sessions,
                           registeredWorkspaces())
        , m_passwordChange(*m_identities, m_sessionService, m_passwords)
        , m_userLookup(*m_identities, *m_authorizations, m_sessionService)
        , m_projectDirectory(*m_authorizations, m_sessionService)
    {
    }

    identity::AuthenticationResult authenticate(
        identity::AuthenticationRequest request) override
    {
        return m_service.authenticate(std::move(request));
    }

    identity::CurrentSessionResult currentSession(
        identity::CurrentSessionRequest request) override
    {
        return m_sessionService.currentSession(std::move(request));
    }

    identity::LogoutResult logout(identity::LogoutRequest request) override
    {
        return m_sessionService.logout(std::move(request));
    }

    identity::PasswordChangeResult changePassword(
        identity::PasswordChangeRequest request) override
    {
        return m_passwordChange.change(std::move(request));
    }

    identity::UserLookupResult lookupUser(
        identity::UserLookupRequest request) override
    {
        return m_userLookup.lookup(std::move(request));
    }

    identity::UserDirectoryResult listUsers(
        identity::UserDirectoryRequest request) override
    {
        return m_userLookup.list(std::move(request));
    }

    identity::ProjectDirectoryResult listProjects(
        identity::ProjectDirectoryRequest request) override
    {
        return m_projectDirectory.list(std::move(request));
    }

private:
    std::unique_ptr<MySqlIdentityRepository> m_identities;
    std::unique_ptr<MySqlAuthorizationRepository> m_authorizations;
    std::unique_ptr<MySqlSessionRepository> m_sessions;
    ConfiguredPepperProvider m_peppers;
    identity::PasswordHasher m_hasher;
    identity::LoginAttemptLimiter m_attempts;
    identity::BoundedPasswordVerificationExecutor m_passwords;
    identity::AuthenticationService m_service;
    identity::SessionService m_sessionService;
    identity::PasswordChangeService m_passwordChange;
    identity::UserLookupService m_userLookup;
    identity::ProjectDirectoryService m_projectDirectory;
};

std::unique_ptr<identity::IIdentityBackend> connectBackend(
    const AppConfig::IdentitySettings &settings,
    const std::shared_ptr<const ISecretProvider> &secrets,
    QString *error)
{
    QString databasePassword;
    ScopedStringWipe passwordWipe(databasePassword);
    if (!settings.mysql.allowEmptyPassword) {
        SecretResolution password = secrets->resolve(
            settings.mysql.passwordSecretRef);
        if (!password.succeeded()) {
            if (error)
                *error = QStringLiteral("无法解析 MySQL 口令引用（%1）")
                             .arg(password.diagnosticCode);
            return nullptr;
        }
        databasePassword = QString::fromUtf8(password.value->bytes());
    }

    MySqlProbeConfig connection;
    connection.host = settings.mysql.host;
    connection.port = settings.mysql.port;
    connection.databaseName = settings.mysql.databaseName;
    connection.username = settings.mysql.username;
    connection.connectOptions = settings.mysql.connectOptions;

    auto identities = MySqlIdentityRepository::connect(connection,
                                                        databasePassword);
    if (!identities) {
        if (error)
            *error = QStringLiteral("MySQL 身份仓储初始化失败（%1）")
                         .arg(identities.error().diagnosticCode);
        return nullptr;
    }
    auto authorizations = MySqlAuthorizationRepository::connect(
        connection, databasePassword);
    if (!authorizations) {
        if (error)
            *error = QStringLiteral("MySQL 授权仓储初始化失败（%1）")
                         .arg(authorizations.error().diagnosticCode);
        return nullptr;
    }
    auto sessions = MySqlSessionRepository::connect(connection,
                                                     databasePassword);
    if (!sessions) {
        if (error)
            *error = QStringLiteral("MySQL 会话仓储初始化失败（%1）")
                         .arg(sessions.error().diagnosticCode);
        return nullptr;
    }

    ConfiguredPepperProvider peppers(secrets,
                                     settings.passwordPepperSecretRefs);
    identity::PasswordHasher hasher;
    const auto existingDefaultAdministrator =
        identities.value()->findForLogin(QStringLiteral("admin"));
    if (!existingDefaultAdministrator) {
        if (error) {
            *error = QStringLiteral("无法检查默认管理员初始化条件（%1）")
                         .arg(existingDefaultAdministrator.error().diagnosticCode);
        }
        return nullptr;
    }
    if (settings.bootstrapDefaultAdministrator
        && !existingDefaultAdministrator.value().has_value()) {
        QString bootstrapPassword = QStringLiteral("admin123");
        ScopedStringWipe bootstrapPasswordWipe(bootstrapPassword);
        identity::PasswordHashCreation bootstrapHash = hasher.create(
            bootstrapPassword, peppers);
        if (!bootstrapHash.succeeded()) {
            if (error)
                *error = QStringLiteral("默认管理员密码摘要初始化失败");
            return nullptr;
        }
        const auto bootstrap =
            persistence::mysql::MySqlDefaultAdministratorBootstrap::ensure(
                connection, databasePassword, *bootstrapHash.record);
        if (!bootstrap) {
            if (error) {
                *error = QStringLiteral("默认管理员初始化失败（%1）")
                             .arg(bootstrap.error().diagnosticCode);
            }
            return nullptr;
        }
        if (bootstrap.value().created) {
            qCWarning(lcIdentityBootstrap).noquote()
                << QStringLiteral(
                       "已创建缺失的默认管理员和待激活默认工程；"
                       "请在受控环境完成首次登录并尽快替换默认凭据");
        }
        const auto verifiedAdministrator =
            identities.value()->findForLogin(QStringLiteral("admin"));
        if (!verifiedAdministrator
            || !verifiedAdministrator.value().has_value()) {
            if (error)
                *error = QStringLiteral("默认管理员初始化后无法确认完整凭据");
            return nullptr;
        }
    }
    QString dummyPassword =
        QUuid::createUuid().toString(QUuid::WithoutBraces)
        + QUuid::createUuid().toString(QUuid::WithoutBraces);
    ScopedStringWipe dummyWipe(dummyPassword);
    identity::PasswordHashCreation dummy = hasher.create(dummyPassword, peppers);
    if (!dummy.succeeded()) {
        if (error)
            *error = QStringLiteral("认证虚拟摘要初始化失败");
        return nullptr;
    }

    return std::make_unique<MySqlAuthenticationBackend>(
        identities.takeValue(), authorizations.takeValue(),
        sessions.takeValue(), std::move(peppers),
        std::move(*dummy.record), settings);
}

}  // namespace

std::unique_ptr<identity::BoundedAuthenticationWorker>
createMySqlAuthenticationWorker(
    const AppConfig::IdentitySettings &settings,
    std::shared_ptr<const ISecretProvider> secrets,
    QString *error)
{
    if (!settings.enabled) {
        if (error)
            *error = QStringLiteral("身份认证未启用");
        return nullptr;
    }
    if (!secrets) {
        if (error)
            *error = QStringLiteral("未提供部署密钥提供器");
        return nullptr;
    }

    identity::AuthenticationWorkerPolicy policy;
    policy.maximumInFlightRequests =
        settings.authenticationQueueCapacity;
    return std::make_unique<identity::BoundedAuthenticationWorker>(
        [settings, secrets = std::move(secrets)](QString *factoryError) {
            return connectBackend(settings, secrets, factoryError);
        },
        policy);
}

}  // namespace powercommscada::app
