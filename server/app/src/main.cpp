#include "powercommscada/app/AppConfig.h"
#include "powercommscada/app/Application.h"
#include "powercommscada/app/SystemInfoService.h"
namespace powercommscada::app { int rcdInspectorMain(); }
#include "powercommscada/app/AuthenticationComposition.h"
#include "powercommscada/app/LocalForwardMain.h"
#include "powercommscada/app/InstanceMain.h"
#include "../../shared/maintenance/ProcessMaintenance.h"
#include <QDeadlineTimer>

#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QLoggingCategory>
#include <QTimer>
#include <QJsonDocument>
#include <QJsonObject>

#include <csignal>
#include <functional>
#include <utility>

#include <atomic>

#ifndef POWERCOMMSCADA_VERSION
#  define POWERCOMMSCADA_VERSION "0.0.0"
#endif

namespace {

/// 停止信号只置位标志：信号处理器里只能做异步信号安全的事情。
/// 真正的优雅停止由主线程的定时器轮询后执行（REQ-REL-01）。
std::atomic_bool g_shutdownRequested{false};
volatile std::sig_atomic_t g_maintenanceRequested = 0;
extern "C" void handleMaintenanceSignal(int) { g_maintenanceRequested = 1; }

/// 200ms 的轮询间隔对运维操作足够及时，又不引入可感知开销。
constexpr int kShutdownPollIntervalMs = 200;

extern "C" void handleShutdownSignal(int)
{
    g_shutdownRequested.store(true);
}

}  // namespace

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    if (app.arguments() == QStringList{app.arguments().value(0), QStringLiteral("--internal-system-info-probe")})
        return powercommscada::app::systemInfoProbeMain();
    if (app.arguments() == QStringList{app.arguments().value(0), QStringLiteral("--internal-rcd-inspector")})
        return powercommscada::app::rcdInspectorMain();
    if (app.arguments().contains(QStringLiteral("--forward-local")))
        return powercommscada::app::runLocalForwardMain(app);
    if (app.arguments().contains(QStringLiteral("--instance")))
        return powercommscada::app::runInstanceMain(app);
    QCoreApplication::setApplicationName(QStringLiteral("powercommscada-server"));
    QCoreApplication::setApplicationVersion(QStringLiteral(POWERCOMMSCADA_VERSION));
    QCoreApplication::setOrganizationName(QStringLiteral("PowerComm"));

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("PowerCommSCADA 服务端"));
    parser.addHelpOption();
    parser.addVersionOption();

    const QCommandLineOption configOption(
        QStringList{QStringLiteral("c"), QStringLiteral("config")},
        QStringLiteral("启动配置文件路径（JSON）。默认：<可执行文件目录>/server.json"),
        QStringLiteral("path"));
    parser.addOption(configOption);
    const QCommandLineOption recoverOption(QStringLiteral("recover-administrator"),QStringLiteral("停止实例后，执行有审计的本机管理员恢复"));
    const QCommandLineOption inspectRecoveryOption(QStringLiteral("inspect-administrator-recovery"),QStringLiteral("停止实例后只读查询管理员 CAS 版本，不返回凭据"));
    const QCommandLineOption recoverySecretOption(QStringLiteral("recovery-password-secret-ref"),QStringLiteral("一次性恢复口令 SecretRef，禁止直接传入口令"),QStringLiteral("env:NAME"));
    const QCommandLineOption recoveryVersionOption(QStringLiteral("recovery-expected-row-version"),QStringLiteral("管理员当前行版本，防止覆盖并发修改"),QStringLiteral("version"));
    parser.addOptions({recoverOption,inspectRecoveryOption,recoverySecretOption,recoveryVersionOption});
    parser.process(app);

    const QString configPath = parser.isSet(configOption)
                                   ? parser.value(configOption)
                                   : powercommscada::app::AppConfig::defaultPath();

    const powercommscada::app::AppConfigLoadResult loadResult =
        powercommscada::app::loadAppConfig(configPath);
    if (!loadResult.ok()) {
        for (const QString &error : std::as_const(loadResult.errors))
            qCritical().noquote() << QStringLiteral("配置错误：") << error;
        return 2;
    }

    if(parser.isSet(inspectRecoveryOption)) {
        if(parser.isSet(recoverOption)||parser.isSet(recoverySecretOption)||parser.isSet(recoveryVersionOption)) {
            qCritical().noquote()<<QStringLiteral("恢复版本查询不能同时提交恢复参数");return 2;
        }
        powercommscada::app::EnvironmentSecretProvider secrets;powercommscada::identity::UserAccount account;QString inspectError;
        if(!powercommscada::app::inspectMySqlAdministrator(loadResult.config.identity,secrets,&account,&inspectError)) {
            qCritical().noquote()<<inspectError;return 4;
        }
        qInfo().noquote()<<QJsonDocument(QJsonObject{{"userId",account.userId},{"rowVersion",QString::number(account.rowVersion)},{"enabled",account.enabled},{"passwordChangeRequired",account.passwordChangeRequired}}).toJson(QJsonDocument::Compact);
        return 0;
    }
    if (parser.isSet(recoverOption)) {
        bool versionOk=false;const auto expected=parser.value(recoveryVersionOption).toULongLong(&versionOk);
        if(!versionOk || !expected || QString::number(expected)!=parser.value(recoveryVersionOption)) {
            qCritical().noquote()<<QStringLiteral("离线恢复必须提供规范的 recovery-expected-row-version");return 2;
        }
        powercommscada::app::EnvironmentSecretProvider secrets;QString recoveryError;
        if(!powercommscada::app::recoverMySqlAdministrator(loadResult.config.identity,secrets,
            parser.value(recoverySecretOption),expected,&recoveryError)) {
            qCritical().noquote()<<recoveryError;return 4;
        }
        qInfo().noquote()<<QStringLiteral("管理员已恢复为身份管理权限；旧会话及原授权已撤销，首次登录须修改一次性口令");
        return 0;
    }
    if(parser.isSet(recoverySecretOption)||parser.isSet(recoveryVersionOption)) {
        qCritical().noquote()<<QStringLiteral("恢复参数只能与 recover-administrator 一起使用");return 2;
    }

    std::unique_ptr<powercommscada::app::Application> application;
    powercomm::maintenance::ProcessMaintenance maintenance(QStringLiteral("Scada"));
    if (!maintenance.initialize()) return 4;
    bool reloadingBusiness = false;
    bool maintenanceInProgress = false;
    std::function<bool()> startApplication;
    startApplication = [&] {
        application = std::make_unique<powercommscada::app::Application>(loadResult.config);
        QObject::connect(application.get(), &powercommscada::app::Application::businessRuntimeRestartRequested,
            &app, [&] {
                if (reloadingBusiness) return;
                reloadingBusiness = true;
                // Let the committed selection response leave the old transport.
                // The Web waits for runtimeReady before requesting business data.
                QTimer::singleShot(250, &app, [&] {
                    if (maintenanceInProgress || g_maintenanceRequested || g_shutdownRequested.load()) return;
                    application->stop();
                    application.reset();
                    if (!startApplication()) { app.exit(3); return; }
                    reloadingBusiness = false;
                });
            });
        QString startError;
        if (application->start(&startError)) return true;
        qCritical().noquote() << QStringLiteral("启动失败：") << startError;
        return false;
    };
    if (!startApplication()) return 3;

    std::signal(SIGINT, handleShutdownSignal);
    std::signal(SIGTERM, handleShutdownSignal);
#ifdef Q_OS_LINUX
    if (maintenance.enabled()) std::signal(SIGUSR1, handleMaintenanceSignal);
#endif

    QTimer shutdownPoll;
    shutdownPoll.setInterval(kShutdownPollIntervalMs);
    QObject::connect(&shutdownPoll, &QTimer::timeout, &app, [&application, &app, &maintenance, &shutdownPoll, &maintenanceInProgress]() {
        if (g_maintenanceRequested) {
            g_maintenanceRequested = 0;
            if (!maintenance.acceptRequest()) return;
            maintenanceInProgress = true;
            shutdownPoll.stop();
            QString error;
            const bool drained = bool(application->stopForRecovery(QDeadlineTimer(120000), &error));
            const bool persisted = maintenance.complete(drained);
            app.exit(drained && persisted ? 0 : 4);
            return;
        }
        if (!g_shutdownRequested.exchange(false))
            return;

        qInfo() << "收到停止信号，开始优雅停止";
        application->stop();
        app.quit();
    });
    shutdownPoll.start();

    return app.exec();
}
