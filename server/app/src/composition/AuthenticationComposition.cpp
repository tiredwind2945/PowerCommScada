#include "powercommscada/app/AuthenticationComposition.h"

#include "powercommscada/identity/AuthenticationService.h"
#include "powercommscada/identity/LoginAttemptLimiter.h"
#include "powercommscada/identity/PasswordVerificationExecutor.h"
#include "powercommscada/identity/AuthorizationLeaseProof.h"
#include "powercommscada/persistence/mysql/MySqlAuthorizationRepository.h"
#include "powercommscada/persistence/mysql/MySqlDefaultAdministratorBootstrap.h"
#include "powercommscada/persistence/mysql/MySqlIdentityMaintenance.h"
#include "powercommscada/persistence/mysql/MySqlIdentityRepository.h"
#include "powercommscada/persistence/mysql/MySqlIdentityAdministrationRepository.h"
#include "powercommscada/persistence/mysql/MySqlSessionRepository.h"

#include <QThread>
#include <QTimer>
#include <QUuid>
#include <QLoggingCategory>

#include <optional>
#include <utility>

namespace powercommscada::app {
namespace {

Q_LOGGING_CATEGORY(lcIdentityBootstrap, "scada.security.identity-bootstrap")

using persistence::mysql::MySqlAuthorizationRepository;
using persistence::mysql::MySqlIdentityRepository;
using persistence::mysql::MySqlIdentityAdministrationRepository;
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

// A long audit read must not starve the named-lock probe. The same SQL
// connection acquires, verifies and releases the lock on this one thread.
class IdentityLease final
{
    using Maintenance = persistence::mysql::MySqlIdentityMaintenance;
    QThread thread;
    QObject *owner = new QObject;
    std::unique_ptr<Maintenance> connection;
    std::function<bool(std::int64_t)> observe;
    std::function<void()> lost;
    bool failed = false;

    bool probe()
    {
        if (failed) return false;
        const auto start = identity::AuthorizationLeaseProof::observationStarted();
        if (connection->verifyLease() && observe && observe(start)) return true;
        failed = true;
        if (lost) lost();
        return false;
    }

public:
    IdentityLease()
    {
        owner->moveToThread(&thread);
        QObject::connect(&thread, &QThread::finished, owner, &QObject::deleteLater);
        thread.start();
    }
    ~IdentityLease()
    {
        QMetaObject::invokeMethod(owner, [this] {
            failed = true;
            connection.reset();
        }, Qt::BlockingQueuedConnection);
        thread.quit();
        thread.wait();
    }
    bool open(const MySqlProbeConfig &config, const QString &password, bool &installed, QString *error)
    {
        bool ok = false;
        QMetaObject::invokeMethod(owner, [&] {
            auto lease = Maintenance::acquire(config, password);
            if (!lease) {
                if (error) *error = QStringLiteral("身份服务或离线恢复已占用该实例（%1）").arg(lease.error().diagnosticCode);
                return;
            }
            connection = lease.takeValue();
            const auto admin = connection->inspectAdministrator();
            if (!admin && admin.error().code != persistence::DbErrorCode::NotFound) {
                if (error) *error = QStringLiteral("无法确认管理员账号状态");
                return;
            }
            installed = bool(admin);
            ok = true;
        }, Qt::BlockingQueuedConnection);
        return ok;
    }
    void start(std::function<bool(std::int64_t)> observer, std::function<void()> onLost)
    {
        QMetaObject::invokeMethod(owner, [&] {
            observe = std::move(observer);
            lost = std::move(onLost);
            auto *timer = new QTimer(owner);
            QObject::connect(timer, &QTimer::timeout, owner, [this, timer] {
                if (!probe()) timer->stop();
            });
            timer->start(identity::AuthorizationLeaseProof::ProbeIntervalMilliseconds);
        }, Qt::BlockingQueuedConnection);
    }
    bool verify()
    {
        bool ok = false;
        QMetaObject::invokeMethod(owner, [&] { ok = probe(); }, Qt::BlockingQueuedConnection);
        return ok;
    }
};

// The helper owns three independent read repositories. The lease remains
// unique: verify() only marshals a probe to the existing lease owner, which
// outlives the helper. Do not construct another administrator or login backend.
struct MySqlSessionReader {
    std::unique_ptr<MySqlIdentityRepository> identities;
    std::unique_ptr<MySqlAuthorizationRepository> authorizations;
    std::unique_ptr<MySqlSessionRepository> sessions;
    identity::SessionService service{*identities, *authorizations, *sessions, registeredWorkspaces()};
};

class MySqlAuthenticationBackend final
    : public identity::IIdentityBackend
{
public:
    MySqlAuthenticationBackend(
        std::unique_ptr<IdentityLease> maintenance,
        std::unique_ptr<MySqlIdentityRepository> identities,
        std::unique_ptr<MySqlAuthorizationRepository> authorizations,
        std::unique_ptr<MySqlSessionRepository> sessions,
        std::unique_ptr<MySqlIdentityAdministrationRepository> administration,
        ConfiguredPepperProvider peppers,
        identity::StoredPasswordHash dummyPasswordRecord,
        identity::SessionReaderFactory readerFactory,
        const AppConfig::IdentitySettings &settings)
        : m_maintenance(std::move(maintenance))
        , m_readerFactory(std::move(readerFactory))
        , m_identities(std::move(identities))
        , m_authorizations(std::move(authorizations))
        , m_sessions(std::move(sessions))
        , m_administrationRepository(std::move(administration))
        , m_peppers(std::move(peppers))
        , m_passwordMinimumCharacters(settings.passwordPolicy.minimumCharacters)
        , m_passwords(m_hasher, m_peppers, settings.passwordWorkerCount,
                      settings.passwordMaximumInFlight)
        , m_service(*m_identities, *m_authorizations, *m_sessions,
                    m_passwords, m_attempts, std::move(dummyPasswordRecord),
                    registeredWorkspaces(), m_hasher)
        , m_sessionService(*m_identities, *m_authorizations, *m_sessions,
                           registeredWorkspaces())
        , m_passwordChange(*m_identities, m_sessionService, m_passwords,
                           QDateTime::currentDateTimeUtc,settings.passwordPolicy)
        , m_userLookup(*m_identities, *m_authorizations, m_sessionService)
        , m_projectDirectory(*m_authorizations, m_sessionService)
        , m_administration(*m_administrationRepository, m_sessionService, m_passwords,
                           QDateTime::currentDateTimeUtc,settings.passwordPolicy)
    {
        m_service.setAuthorizationLeaseVerifier([this]{return leaseActive();});
        m_passwordChange.setAuthorizationLeaseVerifier([this]{return leaseActive();});
        m_administration.setAuthorizationLeaseVerifier([this]{return leaseActive();});
    }

    void setAuthorizationMutationFence(identity::AuthorizationMutationFence fence) override {
        m_sessionService.setAuthorizationMutationFence(fence);
        m_passwordChange.setAuthorizationMutationFence(fence);
        m_administration.setAuthorizationMutationFence(std::move(fence));
    }

    void setAuthorizationLeaseLostHandler(std::function<void()> handler) override { m_leaseLost=std::move(handler); }
    void setAuthorizationLeaseObservation(std::function<bool(std::int64_t)> observer) override {
        m_maintenance->start(std::move(observer),std::move(m_leaseLost));
    }
    bool reportsAuthorizationLeaseObservation() const override { return true; }
    bool verifyAuthorizationLease() override { return leaseActive(); }
    identity::SessionReaderFactory sessionReaderFactory() const override { return m_readerFactory; }

    identity::AuthenticationResult authenticate(
        identity::AuthenticationRequest request) override
    {
        if(!leaseActive()){wipe(request.password);return {};}
        const auto now = request.nowUtc;
        auto auditContext = request.auditContext;
        QString username = request.username;
        ScopedStringWipe usernameWipe(username);
        auto result = m_service.authenticate(std::move(request));
        QString userId;
        if (result.success) userId = result.success->user.userId;
        else {
            const auto found = m_identities->findForLogin(username);
            if (found && found.value()) userId = found.value()->user.userId;
        }
        if(auditContext.sourceId.isEmpty())auditContext.sourceId=QStringLiteral("identity.worker");
        auditContext.reasonCode=result.succeeded()?QStringLiteral("AUTHENTICATION_ACCEPTED")
            : result.outcome==identity::AuthenticationOutcome::RateLimited?QStringLiteral("AUTHENTICATION_RATE_LIMITED"):QStringLiteral("AUTHENTICATION_REJECTED");
        if(result.success){auditContext.sessionId=result.success->issuedSession.record.sessionId;auditContext.authzVersion=result.success->user.authzVersion;}
        const auto audit = m_administrationRepository->appendAuthenticationAuditWithContext(
            u"identity.login", userId,
            result.succeeded() ? u"success" : u"failed", now,auditContext);
        if (!audit) {
            qCWarning(lcIdentityBootstrap).noquote()
                << QStringLiteral("Authentication audit failed: %1").arg(audit.error().diagnosticCode);
            if (result.success) {
                m_sessionService.logout({result.success->issuedSession.rawToken, now});
                wipe(result.success->issuedSession.rawToken);
            }
            return {identity::AuthenticationOutcome::ServiceUnavailable,
                identity::AuthenticationDiagnostic::SessionWriteFailed, std::nullopt};
        }
        if(!leaseActive()) {
            if(result.success){m_sessionService.logout({result.success->issuedSession.rawToken,now});wipe(result.success->issuedSession.rawToken);}
            return {};
        }
        if(result.success)result.success->minimumPasswordCharacters=m_passwordMinimumCharacters;
        return result;
    }

    identity::CurrentSessionResult currentSession(
        identity::CurrentSessionRequest request) override
    {
        if(!leaseActive()){wipe(request.rawToken);return {};}
        auto result=m_sessionService.currentSession(std::move(request));
        if(!leaseActive())return {};
        if(result.success)result.success->minimumPasswordCharacters=m_passwordMinimumCharacters;
        return result;
    }

    identity::LogoutResult logout(identity::LogoutRequest request) override
    {
        if(!leaseActive()){wipe(request.rawToken);return {identity::LogoutOutcome::ServiceUnavailable};}
        const auto now = request.nowUtc;
        auto auditContext=request.auditContext;
        const auto current = m_sessionService.currentSession({request.rawToken, now, false});
        auto result = m_sessionService.logout(std::move(request));
        if(current.success){auditContext.sessionId=current.success->session.sessionId;auditContext.authzVersion=current.success->user.authzVersion;}
        auditContext.reasonCode=QStringLiteral("SESSION_LOGOUT");
        if (current.succeeded() && result.succeeded()
            && !m_administrationRepository->appendAuthenticationAuditWithContext(
                u"identity.logout", current.success->user.userId, u"success", now,auditContext))
            return {identity::LogoutOutcome::ServiceUnavailable};
        return leaseActive()?result:identity::LogoutResult{identity::LogoutOutcome::ServiceUnavailable};
    }

    identity::PasswordChangeResult changePassword(
        identity::PasswordChangeRequest request) override
    {
        if(!leaseActive()){wipe(request.rawToken);wipe(request.currentPassword);wipe(request.newPassword);return {identity::PasswordChangeOutcome::ServiceUnavailable};}
        const auto now = request.nowUtc;
        auto auditContext=request.auditContext;
        const auto current = m_sessionService.currentSession({request.rawToken, now, false});
        auto result = m_passwordChange.change(std::move(request));
        if(current.success){auditContext.sessionId=current.success->session.sessionId;auditContext.authzVersion=current.success->user.authzVersion;}
        auditContext.reasonCode=QStringLiteral("PASSWORD_CHANGE_REJECTED");
        if (current.succeeded() && result.outcome != identity::PasswordChangeOutcome::Success
            && !m_administrationRepository->appendAuthenticationAuditWithContext(
                u"identity.password.change", current.success->user.userId, u"failed", now,auditContext))
            return {identity::PasswordChangeOutcome::ServiceUnavailable};
        return leaseActive()?result:identity::PasswordChangeResult{identity::PasswordChangeOutcome::ServiceUnavailable};
    }

    identity::UserLookupResult lookupUser(
        identity::UserLookupRequest request) override
    {
        if(!leaseActive()){wipe(request.rawToken);return {identity::UserLookupOutcome::ServiceUnavailable};}
        auto result=m_userLookup.lookup(std::move(request));return leaseActive()?result:identity::UserLookupResult{identity::UserLookupOutcome::ServiceUnavailable};
    }

    identity::UserDirectoryResult listUsers(
        identity::UserDirectoryRequest request) override
    {
        if(!leaseActive()){wipe(request.rawToken);return {identity::UserLookupOutcome::ServiceUnavailable};}
        auto result=m_userLookup.list(std::move(request));return leaseActive()?result:identity::UserDirectoryResult{identity::UserLookupOutcome::ServiceUnavailable};
    }

    identity::ProjectDirectoryResult listProjects(
        identity::ProjectDirectoryRequest request) override
    {
        if(!leaseActive()){wipe(request.rawToken);return {identity::ProjectDirectoryOutcome::ServiceUnavailable};}
        auto result=m_projectDirectory.list(std::move(request));return leaseActive()?result:identity::ProjectDirectoryResult{identity::ProjectDirectoryOutcome::ServiceUnavailable};
    }

    identity::AdministrationResult administer(identity::AdministrationRequest request) override
    {
        if(!leaseActive()){wipe(request.rawToken);wipe(request.password);return {identity::AdministrationOutcome::ServiceUnavailable};}
        auto result=m_administration.execute(std::move(request));return leaseActive()?result:identity::AdministrationResult{identity::AdministrationOutcome::ServiceUnavailable};
    }

private:
    bool leaseActive() { return m_maintenance->verify(); }
    std::function<void()> m_leaseLost;
    std::unique_ptr<IdentityLease> m_maintenance;
    identity::SessionReaderFactory m_readerFactory;
    std::unique_ptr<MySqlIdentityRepository> m_identities;
    std::unique_ptr<MySqlAuthorizationRepository> m_authorizations;
    std::unique_ptr<MySqlSessionRepository> m_sessions;
    std::unique_ptr<MySqlIdentityAdministrationRepository> m_administrationRepository;
    ConfiguredPepperProvider m_peppers;
    int m_passwordMinimumCharacters = 15;
    identity::PasswordHasher m_hasher;
    identity::LoginAttemptLimiter m_attempts;
    identity::BoundedPasswordVerificationExecutor m_passwords;
    identity::AuthenticationService m_service;
    identity::SessionService m_sessionService;
    identity::PasswordChangeService m_passwordChange;
    identity::UserLookupService m_userLookup;
    identity::ProjectDirectoryService m_projectDirectory;
    identity::IdentityAdministrationService m_administration;
};

std::unique_ptr<identity::IIdentityBackend> connectBackend(
    const AppConfig::IdentitySettings &settings,
    const std::shared_ptr<const ISecretProvider> &secrets,
    QString *error)
{
    QString databasePassword;
    ScopedStringWipe passwordWipe(databasePassword);
    if(!settings.passwordPolicy.valid()) {if(error)*error=QStringLiteral("部署密码策略无效");return nullptr;}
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

    auto maintenance = std::make_unique<IdentityLease>();
    bool installedAdministrator = false;
    if (!maintenance->open(connection, databasePassword, installedAdministrator, error)) return nullptr;

    // Reopen only before a repository operation. Driver-level reconnect
    // could replace a session in the middle of an audit or password change.
    QStringList options;
    for (const auto &option : connection.connectOptions.split(u';', Qt::SkipEmptyParts)) {
        if (option.section(u'=', 0, 0).trimmed().compare(u"MYSQL_OPT_RECONNECT", Qt::CaseInsensitive) != 0)
            options.push_back(option);
    }
    options.push_back(QStringLiteral("MYSQL_OPT_RECONNECT=0"));
    connection.connectOptions = options.join(u';');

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

    auto administration = MySqlIdentityAdministrationRepository::connect(connection, databasePassword);
    if (!administration) {
        if (error) *error = QStringLiteral("MySQL 身份管理仓储初始化失败（%1）")
            .arg(administration.error().diagnosticCode);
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
        && !installedAdministrator) {
        QString bootstrapPassword = QStringLiteral("admin123");
        if (!settings.bootstrapInitialPasswordSecretRef.isEmpty()) {
            auto initialPassword = secrets->resolve(settings.bootstrapInitialPasswordSecretRef);
            if (!initialPassword.succeeded()) {
                if (error) *error = QStringLiteral("管理员引导口令 SecretRef 无法解析");
                return nullptr;
            }
            bootstrapPassword = QString::fromUtf8(initialPassword.value->bytes());
            if (!settings.passwordPolicy.accepts(bootstrapPassword, u"admin")) {
                if (error) *error = QStringLiteral("管理员引导口令不满足统一密码策略");
                return nullptr;
            }
        }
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
                       "可以使用初始化口令登录");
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
    if(installedAdministrator&&!existingDefaultAdministrator.value().has_value()) {
        if(error)*error=QStringLiteral("管理员凭据缺失，请停止实例后执行受控离线恢复");return nullptr;
    }

    const auto resolveDatabasePassword = [secrets, reference = settings.mysql.passwordSecretRef,
                                          allowEmpty = settings.mysql.allowEmptyPassword]() -> std::optional<QString> {
        if (allowEmpty)
            return QString{};
        const auto password = secrets->resolve(reference);
        if (!password.succeeded())
            return std::nullopt;
        return QString::fromUtf8(password.value->bytes());
    };
    if (!identities.value()->enableConnectionRecovery(resolveDatabasePassword)
        || !authorizations.value()->enableConnectionRecovery(resolveDatabasePassword)
        || !sessions.value()->enableConnectionRecovery(resolveDatabasePassword)
        || !administration.value()->enableConnectionRecovery(resolveDatabasePassword)) {
        if (error) *error = QStringLiteral("MySQL 认证连接恢复初始化失败");
        return nullptr;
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

    auto readerFactory = [connection, resolveDatabasePassword, lease = maintenance.get(),
                          minimum = settings.passwordPolicy.minimumCharacters]() -> identity::ReadOnlySessionLookup {
        auto password = resolveDatabasePassword();
        if (!password) return {};
        ScopedStringWipe wipePassword(*password);
        auto users = MySqlIdentityRepository::connect(connection, *password);
        if (!users || !users.value()->enableConnectionRecovery(resolveDatabasePassword)) return {};
        auto grants = MySqlAuthorizationRepository::connect(connection, *password);
        if (!grants || !grants.value()->enableConnectionRecovery(resolveDatabasePassword)) return {};
        auto tokens = MySqlSessionRepository::connect(connection, *password);
        if (!tokens || !tokens.value()->enableConnectionRecovery(resolveDatabasePassword)) return {};
        // Never move the reader after binding SessionService to its repositories.
        auto reader = std::shared_ptr<MySqlSessionReader>(new MySqlSessionReader{
            users.takeValue(), grants.takeValue(), tokens.takeValue()});
        return [reader, lease, minimum](identity::CurrentSessionRequest request) -> identity::CurrentSessionResult {
            if (request.recordActivity || !lease->verify()) {
                wipe(request.rawToken);
                return {};
            }
            auto result = reader->service.currentSession(std::move(request));
            if (!lease->verify()) return {};
            if (result.success) result.success->minimumPasswordCharacters = minimum;
            return result;
        };
    };
    return std::make_unique<MySqlAuthenticationBackend>(
        std::move(maintenance), identities.takeValue(), authorizations.takeValue(),
        sessions.takeValue(), administration.takeValue(), std::move(peppers),
        std::move(*dummy.record), std::move(readerFactory), settings);
}

}  // namespace

bool recoverMySqlAdministrator(const AppConfig::IdentitySettings &settings,
    const ISecretProvider &secrets,QStringView passwordSecretRef,quint64 expectedRowVersion,QString *error)
{
    if (!settings.enabled || !EnvironmentSecretProvider::isValidReference(passwordSecretRef)
        || !expectedRowVersion) {
        if(error)*error=QStringLiteral("离线恢复需要有效身份配置、口令 SecretRef 和账号 CAS 版本");
        return false;
    }
    QString databasePassword;ScopedStringWipe wipeDatabase(databasePassword);
    if(!settings.mysql.allowEmptyPassword) {
        auto secret=secrets.resolve(settings.mysql.passwordSecretRef);
        if(!secret.succeeded()){if(error)*error=QStringLiteral("恢复所需数据库 SecretRef 无法解析");return false;}
        databasePassword=QString::fromUtf8(secret.value->bytes());
    }
    MySqlProbeConfig connection;connection.host=settings.mysql.host;connection.port=settings.mysql.port;
    connection.databaseName=settings.mysql.databaseName;connection.username=settings.mysql.username;connection.connectOptions=settings.mysql.connectOptions;
    auto lease=persistence::mysql::MySqlIdentityMaintenance::acquire(connection,databasePassword);
    if(!lease){if(error)*error=QStringLiteral("请停止该实例身份服务后再恢复（%1）").arg(lease.error().diagnosticCode);return false;}
    auto secret=secrets.resolve(passwordSecretRef);
    if(!secret.succeeded()){if(error)*error=QStringLiteral("恢复口令 SecretRef 无法解析");return false;}
    QString temporary=QString::fromUtf8(secret.value->bytes());ScopedStringWipe wipeTemporary(temporary);
    if(!settings.passwordPolicy.accepts(temporary,u"admin")){if(error)*error=QStringLiteral("恢复口令不满足统一密码策略");return false;}
    const auto secretAlias=std::shared_ptr<const ISecretProvider>(&secrets,[](const ISecretProvider*){});
    ConfiguredPepperProvider peppers(secretAlias,settings.passwordPepperSecretRefs);
    auto hash=identity::PasswordHasher{}.create(temporary,peppers);
    if(!hash.succeeded()){if(error)*error=QStringLiteral("恢复口令摘要计算失败");return false;}
    auto recovered=lease.value()->recoverAdministrator(expectedRowVersion,*hash.record,QDateTime::currentDateTimeUtc());
    if(!recovered){if(error)*error=QStringLiteral("离线恢复未完成（%1），请核验记录后再操作").arg(recovered.error().diagnosticCode);return false;}
    return true;
}

bool inspectMySqlAdministrator(const AppConfig::IdentitySettings &settings,
    const ISecretProvider &secrets,identity::UserAccount *account,QString *error)
{
    if(!settings.enabled||!account){if(error)*error=QStringLiteral("身份配置未启用");return false;}
    QString password;ScopedStringWipe wipePassword(password);
    if(!settings.mysql.allowEmptyPassword) {
        auto secret=secrets.resolve(settings.mysql.passwordSecretRef);
        if(!secret.succeeded()){if(error)*error=QStringLiteral("数据库 SecretRef 无法解析");return false;}
        password=QString::fromUtf8(secret.value->bytes());
    }
    MySqlProbeConfig config;config.host=settings.mysql.host;config.port=settings.mysql.port;config.databaseName=settings.mysql.databaseName;config.username=settings.mysql.username;config.connectOptions=settings.mysql.connectOptions;
    auto lease=persistence::mysql::MySqlIdentityMaintenance::acquire(config,password);
    if(!lease){if(error)*error=QStringLiteral("请停止该实例身份服务后再查询恢复版本");return false;}
    const auto inspected=lease.value()->inspectAdministrator();
    if(!inspected){if(error)*error=QStringLiteral("无法读取管理员恢复版本（%1）").arg(inspected.error().diagnosticCode);return false;}
    *account=inspected.value();return true;
}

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
