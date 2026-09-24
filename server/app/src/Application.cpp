#include "powercommscada/app/Application.h"
#include "powercommscada/app/AuthenticationComposition.h"
#include "powercommscada/app/AuthenticationHttpApi.h"
#include "powercommscada/app/SecretProvider.h"
#include "powercommscada/app/ForwardIngress.h"
#include "powercommscada/app/PublicationComposition.h"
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
const QString kWebRootPath = QStringLiteral("/");
const QString kLoginPagePath = QStringLiteral("/login");
const QString kWorkspacePagePath = QStringLiteral("/workspaces");
const QString kOpsPagePath = QStringLiteral("/ops");
const QString kEngineeringPagePath = QStringLiteral("/engineering");
const QString kDiagnosticsPagePath = QStringLiteral("/diagnostics");
const QString kWebStylesPath = QStringLiteral("/assets/login.css");
const QString kWebScriptPath = QStringLiteral("/assets/login.js");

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
            m_publicationPreparation = createMySqlPublicationPreparationWorker(
                m_config.identity, m_secrets, error);
        }
        if (!m_publicationPreparation || !m_publicationPreparation->start(error)) {
            if (m_publicationPreparation) m_publicationPreparation->stop();
            m_authentication->stop();
            m_modules.stopAll();
            return false;
        }
    }

    if (!m_routesRegistered) {
        registerRoutes();
        m_routesRegistered = true;
    }

    if (m_config.forwardIngress.enabled) {
        if (!m_forwardIngress)
            m_forwardIngress = std::make_unique<ForwardIngress>();
        if (!m_forwardIngress->start(m_config.forwardIngress, error)) {
            if (m_publicationPreparation) m_publicationPreparation->stop();
            if (m_authentication) m_authentication->stop();
            m_modules.stopAll();
            return false;
        }
    }

    if (!m_transport->listen(m_config.http.listenAddress, m_config.http.port, error)) {
        if (m_forwardIngress) m_forwardIngress->stop();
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
    if (m_forwardIngress) m_forwardIngress->stop();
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
    }

    m_transport->addRoute(QStringLiteral("GET"), kHealthPath,
                          [this](const transport::HttpRequest &) {
                              return transport::HttpResponse::json(m_health.buildReport());
                          });

    if (m_config.identity.enabled && m_authentication) {
        AuthenticationHttpPolicy policy;
        for (const QString &origin : m_config.identity.allowedOrigins)
            policy.allowedOrigins.insert(origin);
        m_authenticationHttpApi = std::make_unique<AuthenticationHttpApi>(
            *m_authentication, std::move(policy));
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
    }
}

}  // namespace powercommscada::app
