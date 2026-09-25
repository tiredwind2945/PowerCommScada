#include "powercommscada/app/Application.h"
#include "powercommscada/app/AuthenticationComposition.h"
#include "powercommscada/app/AuthenticationHttpApi.h"
#include "powercommscada/app/SecretProvider.h"
#include "powercommscada/app/ForwardIngress.h"
#include "powercommscada/app/PointCheckpointService.h"
#include "powercommscada/app/PublicationComposition.h"
#include "powercommscada/app/PublicationDispatchService.h"
#include "powercommscada/app/RealtimePointHttpApi.h"
#include "powercommscada/app/RealtimePointWebSocketApi.h"
#include "powercommscada/app/WebShellHttpApi.h"

#include "powercommscada/transport/IHttpTransport.h"
#include "powercommscada/transport/QtHttpTransport.h"

#include "powercommscada/alarm/Module.h"
#include "powercommscada/control/Module.h"
#include "powercommscada/diagnostics/Module.h"
#include "powercommscada/equipment/Module.h"
#include "powercommscada/event/Module.h"
#include "powercommscada/history/Module.h"
#include "powercommscada/identity/Module.h"
#include "powercommscada/integration/forward/Module.h"
#include "powercommscada/integration/powercore/Module.h"
#include "powercommscada/persistence/Module.h"
#include "powercommscada/project/Module.h"
#include "powercommscada/realtime/Module.h"
#include "powercommscada/persistence/mysql/MySqlLogicalPointRepository.h"
#include "powercommscada/persistence/mysql/MySqlPointCheckpointRepository.h"
#include "powercommscada/rules/Module.h"
#include "powercommscada/screens/Module.h"

#include <QCoreApplication>
#include <QLoggingCategory>

#include <array>
#include <utility>

Q_LOGGING_CATEGORY(lcApp, "scada.app")

namespace powercommscada::app {
namespace {

/// 所有业务接口统一挂在 /api/v1 之下（C-API-01）。
const QString kHealthPath = QStringLiteral("/api/v1/health");
const QString kLoginPath = QStringLiteral("/api/v1/auth/login");
const QString kCurrentSessionPath = QStringLiteral("/api/v1/auth/me");
const QString kLogoutPath = QStringLiteral("/api/v1/auth/logout");
const QString kPasswordChangePath = QStringLiteral("/api/v1/auth/password");
const QString kUserLookupPath = QStringLiteral("/api/v1/iam/users");
const QString kProjectDirectoryPath = QStringLiteral("/api/v1/projects");
const QString kPublicationTaskPath = QStringLiteral("/api/v1/publication-tasks");
const QString kRealtimePointPath = QStringLiteral("/api/v1/realtime/points/latest");
const QString kRealtimeSubscribePath =
    QStringLiteral("/api/v1/realtime/points/subscribe");
const QString kPublicationDispatchPath =
    QStringLiteral("/api/v1/publication-tasks/dispatch");
const QString kWebRootPath = QStringLiteral("/");
const QString kLoginPagePath = QStringLiteral("/login");
const QString kWorkspacePagePath = QStringLiteral("/workspaces");
const QString kOpsPagePath = QStringLiteral("/ops");
const QString kEngineeringPagePath = QStringLiteral("/engineering");
const QString kDiagnosticsPagePath = QStringLiteral("/diagnostics");
const QString kWebStylesPath = QStringLiteral("/assets/login.css");
const QString kWebScriptPath = QStringLiteral("/assets/login.js");

using CheckpointRepository = persistence::mysql::MySqlPointCheckpointRepository;
using CheckpointConnection =
    persistence::DbResult<std::unique_ptr<CheckpointRepository>>;

CheckpointConnection connectCheckpointRepository(
    const AppConfig::IdentitySettings &settings,
    const std::shared_ptr<const ISecretProvider> &secrets)
{
    if (!settings.enabled || !secrets)
        return CheckpointConnection::failure({
            persistence::DbErrorCode::Unavailable,
            QStringLiteral("实时检查点需要身份数据库连接"),
            QStringLiteral("POINT_CHECKPOINT_DATABASE_UNCONFIGURED"), false});
    QString password;
    if (!settings.mysql.allowEmptyPassword) {
        const auto secret = secrets->resolve(settings.mysql.passwordSecretRef);
        if (!secret.succeeded())
            return CheckpointConnection::failure({
                persistence::DbErrorCode::Unavailable,
                QStringLiteral("无法解析检查点数据库口令引用"),
                QStringLiteral("POINT_CHECKPOINT_SECRET_UNAVAILABLE"), true});
        password = QString::fromUtf8(secret.value->bytes());
    }
    persistence::mysql::MySqlProbeConfig connection;
    connection.host = settings.mysql.host;
    connection.port = settings.mysql.port;
    connection.databaseName = settings.mysql.databaseName;
    connection.username = settings.mysql.username;
    connection.connectOptions = settings.mysql.connectOptions;
    auto repository = CheckpointRepository::connect(connection, password);
    password.fill(QChar{});
    password.clear();
    return repository;
}

persistence::DbResult<void> persistCheckpoint(
    const AppConfig::IdentitySettings &settings,
    const std::shared_ptr<const ISecretProvider> &secrets,
    const realtime::PointCheckpoint &checkpoint)
{
    using Result = persistence::DbResult<void>;
    auto repository = connectCheckpointRepository(settings, secrets);
    if (!repository) return Result::failure(repository.error());
    auto previous = repository.value()->load(checkpoint.projectId, checkpoint.nodeId);
    if (!previous) return Result::failure(previous.error());
    if (previous.value() && previous.value()->checkpointId == checkpoint.checkpointId)
        return Result::success();
    const std::optional<QString> expected = previous.value()
        ? std::optional{previous.value()->checkpointId} : std::nullopt;
    auto write = repository.value()->replace(checkpoint, expected);
    if (write) return write;
    if (write.error().code != persistence::DbErrorCode::CommitResultUnknown)
        return write;
    // 提交期间失联时，用新连接按内容摘要查证，不能推断提交成功。
    repository = connectCheckpointRepository(settings, secrets);
    if (!repository) return Result::failure(repository.error());
    auto verified = repository.value()->load(checkpoint.projectId, checkpoint.nodeId);
    if (verified && verified.value()
        && verified.value()->checkpointId == checkpoint.checkpointId)
        return Result::success();
    return verified ? Result::failure(write.error())
                    : Result::failure(verified.error());
}

}  // namespace

Application::Application(AppConfig config, QObject *parent)
    : QObject(parent)
    , m_config(std::move(config))
    , m_health(QCoreApplication::applicationName(), QCoreApplication::applicationVersion())
    , m_transport(std::make_unique<transport::QtHttpTransport>())
    , m_secrets(std::make_shared<EnvironmentSecretProvider>())
{
}

Application::~Application()
{
    stop();
}

bool Application::start(QString *error)
{
    if (m_started) {
        if (error)
            *error = QStringLiteral("应用已启动，重复调用 start()");
        return false;
    }

    if (!m_modulesRegistered && !registerModules(error))
        return false;
    if (!m_modules.startAll(error))
        return false;

    if (m_config.identity.enabled) {
        if (!m_authentication) {
            m_authentication = createMySqlAuthenticationWorker(
                m_config.identity, m_secrets, error);
        }
        if (!m_authentication || !m_authentication->start(error)) {
            if (m_authentication)
                m_authentication->stop();
            m_modules.stopAll();
            return false;
        }
        if (!m_publicationPreparation) {
            QSet<QString> startupProjectIds;
            if (m_config.forwardIngress.enabled) {
                for (const auto &registration : m_config.forwardIngress.registrations)
                    for (const QString &projectId : registration.projectIds)
                        startupProjectIds.insert(projectId);
            }
            m_publicationPreparation = createMySqlPublicationPreparationWorker(
                m_config.identity, m_secrets, std::move(startupProjectIds), error);
        }
        if (!m_publicationPreparation || !m_publicationPreparation->start(error)) {
            if (m_publicationPreparation) m_publicationPreparation->stop();
            m_authentication->stop();
            m_modules.stopAll();
            return false;
        }
        const auto recovered = m_publicationPreparation->recoverySummary();
        if (recovered.failedBeforeActivation
            || recovered.actualUnknownAfterActivation)
            qCWarning(lcApp).noquote()
                << QStringLiteral("已恢复中断发布任务：准备阶段失败 %1，节点实际状态未知 %2")
                       .arg(recovered.failedBeforeActivation)
                       .arg(recovered.actualUnknownAfterActivation);
    }

    if (m_config.forwardIngress.enabled) {
        if (!m_forwardIngress)
            m_forwardIngress = std::make_unique<ForwardIngress>();
        if (!m_pointCheckpointService) {
            m_pointCheckpointService = std::make_unique<PointCheckpointService>(
                [settings = m_config.identity, secrets = m_secrets](
                    const realtime::PointCheckpoint &checkpoint) {
                    return persistCheckpoint(settings, secrets, checkpoint);
                });
        }
        const auto activeRevisions = m_publicationPreparation
            ? m_publicationPreparation->startupActiveRevisions()
            : QHash<QString, QString>{};
        ForwardIngress::PublishedBindingsLoader publishedBindings =
            [settings = m_config.identity, secrets = m_secrets](
                QStringView projectId, QStringView nodeId,
                QStringView revisionId, QString *loadError)
                -> std::optional<QHash<QString,
                    integration::forward_::TrustedSnapshotBinding>> {
            if (!settings.enabled || !secrets) {
                if (loadError) *loadError = QStringLiteral("已发布点位需要身份数据库连接");
                return std::nullopt;
            }
            QString password;
            if (!settings.mysql.allowEmptyPassword) {
                const auto secret = secrets->resolve(settings.mysql.passwordSecretRef);
                if (!secret.succeeded()) {
                    if (loadError) *loadError = QStringLiteral("无法解析点位数据库口令引用");
                    return std::nullopt;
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
                persistence::mysql::MySqlLogicalPointRepository::connect(
                    connection, password);
            password.fill(QChar{});
            password.clear();
            if (!repository) {
                if (loadError) *loadError = QStringLiteral("无法连接已发布点位仓储");
                return std::nullopt;
            }
            const auto result = repository.value()->publishedInputBindings(
                projectId, revisionId, nodeId);
            if (!result) {
                if (loadError) *loadError = result.error().userMessage;
                return std::nullopt;
            }
            QHash<QString, integration::forward_::TrustedSnapshotBinding> bindings;
            for (auto it = result.value().cbegin(); it != result.value().cend(); ++it)
                bindings.insert(it.key(), {it->bindingId, it->channelId});
            return bindings;
        };
        ForwardIngress::CheckpointLoader checkpointLoader =
            [settings = m_config.identity, secrets = m_secrets](
                QStringView projectId, QStringView nodeId, QString *loadError)
                -> std::optional<realtime::PointCheckpoint> {
            auto repository = connectCheckpointRepository(settings, secrets);
            if (!repository) {
                if (loadError) *loadError = repository.error().userMessage;
                return std::nullopt;
            }
            auto checkpoint = repository.value()->load(projectId, nodeId);
            if (!checkpoint) {
                if (loadError) *loadError = checkpoint.error().userMessage;
                return std::nullopt;
            }
            return checkpoint.takeValue();
        };
        if (!m_forwardIngress->start(m_config.forwardIngress,
                                     activeRevisions, error,
                                     std::move(publishedBindings),
                                     std::move(checkpointLoader),
                                     m_pointCheckpointService.get())) {
            m_forwardIngress->stop();
            stopPointCheckpoints();
            if (m_publicationPreparation) m_publicationPreparation->stop();
            if (m_authentication) m_authentication->stop();
            m_modules.stopAll();
            return false;
        }
        if (m_authentication && m_publicationPreparation) {
            if (!m_publicationDispatch)
                m_publicationDispatch = std::make_unique<PublicationDispatchService>(
                    *m_authentication, *m_publicationPreparation, *m_forwardIngress);
            m_publicationDispatch->resume();
        }
    }

    if (!m_routesRegistered) {
        registerRoutes();
        m_routesRegistered = true;
    }

    if (!m_transport->listen(m_config.http.listenAddress, m_config.http.port, error)) {
        if (m_publicationDispatch) {
            m_publicationDispatch->stop();
        }
        if (m_forwardIngress) m_forwardIngress->stop();
        stopPointCheckpoints();
        if (m_publicationPreparation) m_publicationPreparation->stop();
        if (m_authentication)
            m_authentication->stop();
        m_modules.stopAll();
        return false;
    }

    m_started = true;

    qCInfo(lcApp).noquote() << QStringLiteral("服务端已就绪：http://%1:%2/api/v1")
                                   .arg(m_config.http.listenAddress)
                                   .arg(m_transport->boundPort());
    return true;
}

void Application::stop()
{
    if (!m_started)
        return;

    // 顺序要求：先停止接受外部请求，再停止内部模块，避免停机过程中继续受理新操作。
    qCInfo(lcApp) << "开始优雅停止";
    m_transport->stop();
    if (m_publicationDispatch) {
        m_publicationDispatch->stop();
    }
    if (m_forwardIngress) m_forwardIngress->stop();
    stopPointCheckpoints();
    if (m_publicationPreparation) {
        QString publicationError;
        if (!m_publicationPreparation->stop(&publicationError)) {
            qCWarning(lcApp).noquote()
                << QStringLiteral("发布准备工作线程停止失败：%1")
                       .arg(publicationError);
        }
    }
    if (m_authentication) {
        QString authenticationError;
        if (!m_authentication->stop(&authenticationError)) {
            qCWarning(lcApp).noquote()
                << QStringLiteral("认证工作线程停止失败：%1")
                       .arg(authenticationError);
        }
    }
    m_modules.stopAll();
    m_started = false;
    qCInfo(lcApp) << "服务端已停止";
}

void Application::stopPointCheckpoints()
{
    if (!m_pointCheckpointService) return;
    m_pointCheckpointService->stop();
    const quint64 dropped = m_pointCheckpointService->droppedOnStopCount();
    if (dropped > 0)
        qCWarning(lcApp).noquote()
            << QStringLiteral("实时检查点停止时有 %1 个待写视图未保存")
                   .arg(dropped);
    m_pointCheckpointService.reset();
}

quint16 Application::listeningPort() const
{
    return m_started ? m_transport->boundPort() : 0;
}

quint16 Application::forwardListeningPort() const
{
    return m_started && m_forwardIngress ? m_forwardIngress->listeningPort() : 0;
}

bool Application::registerModules(QString *error)
{
    const std::array modules = {
        powercommscada::persistence::createModule(),
        powercommscada::identity::createModule(),
        powercommscada::project::createModule(),
        powercommscada::equipment::createModule(),
        powercommscada::integration::powercore::createModule(),
        powercommscada::integration::forward_::createModule(),
        powercommscada::realtime::createModule(),
        powercommscada::alarm::createModule(),
        powercommscada::event::createModule(),
        powercommscada::history::createModule(),
        powercommscada::control::createModule(),
        powercommscada::rules::createModule(),
        powercommscada::screens::createModule(),
        powercommscada::diagnostics::createModule(),
    };

    for (auto module : modules) {
        if (!m_modules.add(std::move(module), error))
            return false;
    }
    m_modulesRegistered = true;
    return true;
}

void Application::registerRoutes()
{
    m_webShellHttpApi = std::make_unique<WebShellHttpApi>();
    const std::array shellPaths = {
        kWebRootPath, kLoginPagePath, kWorkspacePagePath, kOpsPagePath,
        kEngineeringPagePath, kDiagnosticsPagePath,
    };
    for (const QString &path : shellPaths) {
        m_transport->addRoute(
            QStringLiteral("GET"), path,
            [this](const transport::HttpRequest &) {
                return m_webShellHttpApi->index();
            });
    }
    m_transport->addRoute(
        QStringLiteral("GET"), kWebStylesPath,
        [this](const transport::HttpRequest &) {
            return m_webShellHttpApi->stylesheet();
        });
    m_transport->addRoute(
        QStringLiteral("GET"), kWebScriptPath,
        [this](const transport::HttpRequest &) {
            return m_webShellHttpApi->script();
        });

    m_health.addCheck(QStringLiteral("module-lifecycle"), [this]() {
        if (m_modules.isStarted()) {
            return HealthCheckResult{
                QStringLiteral("ok"),
                QStringLiteral("模块边界已装配；不表示对应业务能力已经实现")};
        }
        return HealthCheckResult{QStringLiteral("failed"), QStringLiteral("模块生命周期未启动")};
    });

    m_health.addCheck(QStringLiteral("transport"), [this]() {
        if (m_transport->boundPort() != 0)
            return HealthCheckResult{};

        return HealthCheckResult{QStringLiteral("failed"), QStringLiteral("HTTP 传输层未监听")};
    });

    if (m_config.forwardIngress.enabled) {
        m_health.addCheck(QStringLiteral("forward-ingress"), [this]() {
            return m_forwardIngress && m_forwardIngress->listeningPort() != 0
                ? HealthCheckResult{}
                : HealthCheckResult{QStringLiteral("failed"),
                                    QStringLiteral("Forward TLS 入口未监听")};
        });
        m_health.addCheck(QStringLiteral("point-checkpoints"), [this]() {
            if (!m_pointCheckpointService)
                return HealthCheckResult{QStringLiteral("failed"),
                    QStringLiteral("实时检查点写入服务未装配")};
            const bool backlogAfterFailure = m_pointCheckpointService->failureCount() > 0
                && m_pointCheckpointService->pendingStreams() > 0;
            const bool rejected = m_pointCheckpointService->rejectedCount() > 0;
            return HealthCheckResult{backlogAfterFailure || rejected
                    ? QStringLiteral("degraded") : QStringLiteral("ok"),
                QStringLiteral("saved=%1; pending=%2; failures=%3; rejected=%4; coalesced=%5")
                    .arg(m_pointCheckpointService->savedCount())
                    .arg(m_pointCheckpointService->pendingStreams())
                    .arg(m_pointCheckpointService->failureCount())
                    .arg(m_pointCheckpointService->rejectedCount())
                    .arg(m_pointCheckpointService->coalescedCount())};
        });
    }

    m_transport->addRoute(QStringLiteral("GET"), kHealthPath,
                          [this](const transport::HttpRequest &) {
                              return transport::HttpResponse::json(m_health.buildReport());
                          });

    if (m_config.identity.enabled && m_authentication) {
        AuthenticationHttpPolicy policy;
        for (const QString &origin : m_config.identity.allowedOrigins)
            policy.allowedOrigins.insert(origin);
        const QSet<QString> allowedOrigins = policy.allowedOrigins;
        m_authenticationHttpApi = std::make_unique<AuthenticationHttpApi>(
            *m_authentication, std::move(policy), TrustedRequestSource{},
            m_publicationPreparation.get(),
            [this](project::PublicationTask task, QString rawSessionToken) {
                if (!m_publicationDispatch)
                    return QtFuture::makeReadyValueFuture(
                        PublicationDispatchStartResult::Unavailable);
                return m_publicationDispatch->start(
                    std::move(task), std::move(rawSessionToken));
            });
        if (m_forwardIngress) {
            m_realtimePointHttpApi = std::make_unique<RealtimePointHttpApi>(
                *m_authentication,
                [this](QStringView nodeId, QStringView projectId) {
                    return m_forwardIngress->pointSnapshot(nodeId, projectId);
                });
            m_transport->addAsyncRoute(
                QStringLiteral("GET"), kRealtimePointPath,
                [this](const transport::HttpRequest &request) {
                    return m_realtimePointHttpApi->latestPoint(request);
                });
            m_realtimePointWebSocketApi =
                std::make_unique<RealtimePointWebSocketApi>(
                    *m_realtimePointHttpApi, *m_forwardIngress);
            m_health.addCheck(QStringLiteral("realtime-subscriptions"), [this] {
                return HealthCheckResult{QStringLiteral("ok"),
                    QStringLiteral("active=%1; resyncRequired=%2")
                        .arg(m_realtimePointWebSocketApi->activeSubscriptions())
                        .arg(m_realtimePointWebSocketApi->resyncCount())};
            });
            m_transport->addWebSocketRoute(
                kRealtimeSubscribePath,
                [allowedOrigins](const transport::HttpRequest &request) {
                    const QString origin = request.headers.value(
                        QStringLiteral("origin")).trimmed();
                    return request.method == QStringLiteral("GET")
                        && !origin.isEmpty() && !origin.contains(u',')
                        && request.query.size() <= 240
                        && request.headers.value(QStringLiteral("cookie")).size()
                               <= 8192
                        && allowedOrigins.contains(origin);
                },
                [this](const transport::HttpRequest &request,
                       transport::IWebSocketPeer *peer) {
                    m_realtimePointWebSocketApi->accept(request, peer);
                });
        }
        m_transport->addAsyncRoute(
            QStringLiteral("POST"), kLoginPath,
            [this](const transport::HttpRequest &request) {
                return m_authenticationHttpApi->login(request);
            });
        m_transport->addAsyncRoute(
            QStringLiteral("GET"), kCurrentSessionPath,
            [this](const transport::HttpRequest &request) {
                return m_authenticationHttpApi->currentSession(request);
            });
        m_transport->addAsyncRoute(
            QStringLiteral("POST"), kLogoutPath,
            [this](const transport::HttpRequest &request) {
                return m_authenticationHttpApi->logout(request);
            });
        m_transport->addAsyncRoute(
            QStringLiteral("POST"), kPasswordChangePath,
            [this](const transport::HttpRequest &request) {
                return m_authenticationHttpApi->changePassword(request);
            });
        m_transport->addAsyncRoute(
            QStringLiteral("GET"), kUserLookupPath,
            [this](const transport::HttpRequest &request) {
                const QStringList fields = request.query.split(u'&');
                for (const QString &field : fields) {
                    if (field.startsWith(QStringLiteral("userId=")))
                        return m_authenticationHttpApi->lookupUser(request);
                }
                return m_authenticationHttpApi->listUsers(request);
            });
        m_transport->addAsyncRoute(
            QStringLiteral("GET"), kProjectDirectoryPath,
            [this](const transport::HttpRequest &request) {
                return m_authenticationHttpApi->listProjects(request);
            });
        m_transport->addAsyncRoute(
            QStringLiteral("GET"), kPublicationTaskPath,
            [this](const transport::HttpRequest &request) {
                return m_authenticationHttpApi->publicationTask(request);
            });
        m_transport->addAsyncRoute(
            QStringLiteral("POST"), kPublicationTaskPath,
            [this](const transport::HttpRequest &request) {
                return m_authenticationHttpApi->createPublicationTask(request);
            });
        m_transport->addAsyncRoute(
            QStringLiteral("POST"), kPublicationDispatchPath,
            [this](const transport::HttpRequest &request) {
                return m_authenticationHttpApi->dispatchPublicationTask(request);
            });
    }
}

}  // namespace powercommscada::app
