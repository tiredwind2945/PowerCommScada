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
             "default-src 'self'; script-src 'self'; style-src 'self'; "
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
    return resource(QStringLiteral(
                        ":/powercommscada/web/shell/login.css"),
                    QByteArrayLiteral("text/css; charset=utf-8"), false);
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
