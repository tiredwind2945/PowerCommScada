#include "powercommscada/app/WebShellHttpApi.h"

#include <QResource>
#include "../../../web/WebBuildManifest.h"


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
    : m_build(std::make_unique<PowerComm::WebDelivery::WebBuildManifest>())
{
    initializePowerCommScadaWebShellResources();
    m_build->load(QStringLiteral(":/powercommscada/web"), QStringLiteral("scada"), &m_buildError);
}

WebShellHttpApi::~WebShellHttpApi() = default;
bool WebShellHttpApi::buildValid() const { return m_build->valid(); }
QString WebShellHttpApi::buildError() const { return m_buildError; }
QStringList WebShellHttpApi::documentRoutes() const { return m_build->documentRoutes(); }
QHash<QString, QByteArray> WebShellHttpApi::assets() const
{
    QHash<QString, QByteArray> result;
    if (m_build->valid())
        for (auto it = m_build->assets().cbegin(); it != m_build->assets().cend(); ++it)
            result.insert(it.key(), it.value().mimeType);
    return result;
}

transport::HttpResponse WebShellHttpApi::asset(const QString &url) const
{
    transport::HttpResponse response;
    const auto *value = m_build->find(url);
    if (!value) {
        response.status = m_build->valid() ? 404 : 503;
        response.contentType = QByteArrayLiteral("text/plain; charset=utf-8");
        response.body = QByteArrayLiteral("Web resource unavailable");
        addSecurityHeaders(&response, false);
        return response;
    }
    response.contentType = value->mimeType;
    response.body = value->bytes;
    addSecurityHeaders(&response, value->mimeType.startsWith("text/html"));
    return response;
}

transport::HttpResponse WebShellHttpApi::index() const
{
    return asset(QStringLiteral("/index.html"));
}

}  // namespace powercommscada::app
