#include "powercommscada/app/AppConfig.h"
#include "powercommscada/app/Application.h"

#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QLoggingCategory>
#include <QTimer>

#include <csignal>
#include <utility>

#include <atomic>

#ifndef POWERCOMMSCADA_VERSION
#  define POWERCOMMSCADA_VERSION "0.0.0"
#endif

namespace {

/// 停止信号只置位标志：信号处理器里只能做异步信号安全的事情。
/// 真正的优雅停止由主线程的定时器轮询后执行（REQ-REL-01）。
std::atomic_bool g_shutdownRequested{false};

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

    powercommscada::app::Application application(loadResult.config);

    QString startError;
    if (!application.start(&startError)) {
        qCritical().noquote() << QStringLiteral("启动失败：") << startError;
        return 3;
    }

    std::signal(SIGINT, handleShutdownSignal);
    std::signal(SIGTERM, handleShutdownSignal);

    QTimer shutdownPoll;
    shutdownPoll.setInterval(kShutdownPollIntervalMs);
    QObject::connect(&shutdownPoll, &QTimer::timeout, &app, [&application, &app]() {
        if (!g_shutdownRequested.exchange(false))
            return;

        qInfo() << "收到停止信号，开始优雅停止";
        application.stop();
        app.quit();
    });
    shutdownPoll.start();

    return app.exec();
}
