#include "powercommscada/app/WebShellHttpApi.h"

#include <QFile>
#include <QLoggingCategory>
#include <QResource>

Q_LOGGING_CATEGORY(lcWebShell, "scada.web.shell")

void initializePowerCommScadaWebShellResources()
{
    Q_INIT_RESOURCE(powercommscada_web_shell);
}

namespace powercommscada::app {
namespace {

void addSecurityHeaders(transport::HttpResponse *response, bool document)
{
    response->headers.push_back(
        {QByteArrayLiteral("Cache-Control"), QByteArrayLiteral("no-store")});
    response->headers.push_back(
        {QByteArrayLiteral("X-Content-Type-Options"), QByteArrayLiteral("nosniff")});
    response->headers.push_back(
        {QByteArrayLiteral("Referrer-Policy"), QByteArrayLiteral("no-referrer")});
    response->headers.push_back(
        {QByteArrayLiteral("Cross-Origin-Resource-Policy"),
         QByteArrayLiteral("same-origin")});
    if (!document)
        return;

    response->headers.push_back(
        {QByteArrayLiteral("Content-Security-Policy"),
         QByteArrayLiteral(
             "default-src 'self'; script-src 'self'; worker-src 'self'; style-src 'self'; "
             "img-src 'self' data:; connect-src 'self' ws: wss:; base-uri 'none'; "
             "frame-ancestors 'none'; form-action 'self'")});
    response->headers.push_back(
        {QByteArrayLiteral("X-Frame-Options"), QByteArrayLiteral("DENY")});
}

}  // namespace

WebShellHttpApi::WebShellHttpApi()
{
    initializePowerCommScadaWebShellResources();
}

transport::HttpResponse WebShellHttpApi::index() const
{
    return resource(QStringLiteral(
                        ":/powercommscada/web/shell/index.html"),
                    QByteArrayLiteral("text/html; charset=utf-8"), true);
}

transport::HttpResponse WebShellHttpApi::stylesheet() const
{
    auto response = resource(QStringLiteral(
                        ":/powercommscada/web/shell/login.css"),
                    QByteArrayLiteral("text/css; charset=utf-8"), false);
    if (response.status != 200)
        return response;
    auto workspace = resource(QStringLiteral(
                        ":/powercommscada/web/shell/workspace-home.css"),
                    QByteArrayLiteral("text/css; charset=utf-8"), false);
    if (workspace.status != 200)
        return workspace;
    response.body.append('\n');
    response.body.append(workspace.body);
    return response;
}

transport::HttpResponse WebShellHttpApi::script() const
{
    auto shared = resource(QStringLiteral(
                        ":/powercommscada/web/shell/communication-inputs-v1.js"),
                    QByteArrayLiteral("text/javascript; charset=utf-8"), false);
    if (shared.status != 200)
        return shared;
    auto response = resource(QStringLiteral(
                        ":/powercommscada/web/shell/login.js"),
                    QByteArrayLiteral("text/javascript; charset=utf-8"), false);
    if (response.status == 200)
        response.body.prepend(shared.body + '\n');
    return response;
}

transport::HttpResponse WebShellHttpApi::channelScript() const
{
    return resource(QStringLiteral(":/powercommscada/web/shell/channel-ui.js"),
                    QByteArrayLiteral("text/javascript; charset=utf-8"), false);
}

transport::HttpResponse WebShellHttpApi::channelStylesheet() const
{
    return resource(QStringLiteral(":/powercommscada/web/shell/channel-ui.css"),
                    QByteArrayLiteral("text/css; charset=utf-8"), false);
}

transport::HttpResponse WebShellHttpApi::cadLayoutWorker() const
{
    return resource(QStringLiteral(":/powercommscada/web/shell/cad-layout-worker.js"),
                    QByteArrayLiteral("text/javascript; charset=utf-8"), false);
}

transport::HttpResponse WebShellHttpApi::homeAsset(HomeAsset asset) const
{
    // Only compiled assets are addressable; request paths never reach QFile.
    QString path;
    switch (asset) {
    case HomeAsset::Brand: path = QStringLiteral("home-brand.png"); break;
    case HomeAsset::Buildings: path = QStringLiteral("buildings.svg"); break;
    case HomeAsset::Monitor: path = QStringLiteral("monitor.svg"); break;
    case HomeAsset::Gear: path = QStringLiteral("gear.svg"); break;
    case HomeAsset::Wrench: path = QStringLiteral("wrench.svg"); break;
    case HomeAsset::User: path = QStringLiteral("user.svg"); break;
    case HomeAsset::ArrowRight: path = QStringLiteral("arrow-right.svg"); break;
    case HomeAsset::ArrowRightWhite: path = QStringLiteral("arrow-right-white.svg"); break;
    case HomeAsset::Info: path = QStringLiteral("info.svg"); break;
    }
    if (path.isEmpty()) {
        transport::HttpResponse response;
        response.status = 404;
        response.contentType = QByteArrayLiteral("text/plain; charset=utf-8");
        response.body = QByteArrayLiteral("Web shell asset unavailable");
        addSecurityHeaders(&response, false);
        return response;
    }
    return resource(QStringLiteral(":/powercommscada/web/shell/home/") + path,
                    asset == HomeAsset::Brand ? QByteArrayLiteral("image/png")
                                             : QByteArrayLiteral("image/svg+xml"), false);
}

transport::HttpResponse WebShellHttpApi::resource(
    QStringView path, QByteArray contentType, bool document)
{
    QFile file(path.toString());
    transport::HttpResponse response;
    if (!file.open(QIODevice::ReadOnly)) {
        qCCritical(lcWebShell).noquote()
            << QStringLiteral("无法读取内置 Web 资源：%1").arg(path);
        response.status = 500;
        response.contentType = QByteArrayLiteral("text/plain; charset=utf-8");
        response.body = QByteArrayLiteral("Web shell resource unavailable");
        addSecurityHeaders(&response, false);
        return response;
    }
    response.contentType = std::move(contentType);
    response.body = file.readAll();
    addSecurityHeaders(&response, document);
    return response;
}

}  // namespace powercommscada::app
