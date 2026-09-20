#include "powercommscada/app/Application.h"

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

}  // namespace

Application::Application(AppConfig config, QObject *parent)
    : QObject(parent)
    , m_config(std::move(config))
    , m_health(QCoreApplication::applicationName(), QCoreApplication::applicationVersion())
    , m_transport(std::make_unique<transport::QtHttpTransport>())
{
}

Application::~Application() = default;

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

    if (!m_routesRegistered) {
        registerRoutes();
        m_routesRegistered = true;
    }

    if (!m_transport->listen(m_config.http.listenAddress, m_config.http.port, error)) {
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
    m_modules.stopAll();
    m_started = false;
    qCInfo(lcApp) << "服务端已停止";
}

quint16 Application::listeningPort() const
{
    return m_started ? m_transport->boundPort() : 0;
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

    m_transport->addRoute(QStringLiteral("GET"), kHealthPath,
                          [this](const transport::HttpRequest &) {
                              return transport::HttpResponse::json(m_health.buildReport());
                          });
}

}  // namespace powercommscada::app
