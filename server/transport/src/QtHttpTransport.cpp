#include "powercommscada/transport/QtHttpTransport.h"

#include <QHostAddress>
#include <QHttpHeaders>
#include <QHttpServerResponder>
#include <QJsonDocument>
#include <QLoggingCategory>
#include <QMultiHash>
#include <QTcpServer>
#include <QUuid>

#include <utility>

Q_LOGGING_CATEGORY(lcTransport, "scada.transport")

namespace powercommscada::transport {
namespace {

const QByteArray kRequestIdHeader = QByteArrayLiteral("X-Request-Id");
const QByteArray kJsonContentType = QByteArrayLiteral("application/json; charset=utf-8");

/// 方法名与 Qt 枚举的唯一映射来源，避免两个方向各写一遍导致不一致。
struct MethodMapping
{
    QHttpServerRequest::Method method;
    const char *name;
};

constexpr MethodMapping kMethodMappings[] = {
    {QHttpServerRequest::Method::Get, "GET"},
    {QHttpServerRequest::Method::Post, "POST"},
    {QHttpServerRequest::Method::Put, "PUT"},
    {QHttpServerRequest::Method::Patch, "PATCH"},
    {QHttpServerRequest::Method::Delete, "DELETE"},
    {QHttpServerRequest::Method::Options, "OPTIONS"},
    {QHttpServerRequest::Method::Head, "HEAD"},
};

QString methodName(QHttpServerRequest::Method method)
{
    for (const MethodMapping &mapping : kMethodMappings) {
        if (mapping.method == method)
            return QString::fromLatin1(mapping.name);
    }
    return QStringLiteral("UNKNOWN");
}

}  // namespace

QtHttpTransport::QtHttpTransport(QObject *parent)
    : QObject(parent)
{
}

QtHttpTransport::~QtHttpTransport() = default;

QHttpServerRequest::Method QtHttpTransport::toMethod(const QString &method)
{
    const QString normalized = method.trimmed().toUpper();
    for (const MethodMapping &mapping : kMethodMappings) {
        if (normalized == QLatin1String(mapping.name))
            return mapping.method;
    }
    return QHttpServerRequest::Method::Unknown;
}

HttpRequest QtHttpTransport::toRequestView(const QHttpServerRequest &request)
{
    HttpRequest view;
    view.method = methodName(request.method());
    view.path = request.url().path();
    view.body = request.body();

    const QMultiHash<QByteArray, QByteArray> rawHeaders = request.headers().toMultiHash();
    for (auto it = rawHeaders.cbegin(); it != rawHeaders.cend(); ++it) {
        view.headers.insert(QString::fromLatin1(it.key()).toLower(), QString::fromUtf8(it.value()));
    }

    view.requestId = view.headers.value(QStringLiteral("x-request-id"));
    if (view.requestId.isEmpty())
        view.requestId = QUuid::createUuid().toString(QUuid::WithoutBraces);

    return view;
}

QHttpServerResponse QtHttpTransport::makeErrorResponse(int status,
                                                       const QString &code,
                                                       const QString &message,
                                                       const HttpRequest &request)
{
    const QJsonObject payload =
        makeErrorPayload(code, message, request.requestId, request.path);

    return QHttpServerResponse(kJsonContentType,
                               QJsonDocument(payload).toJson(QJsonDocument::Compact),
                               static_cast<QHttpServerResponse::StatusCode>(status));
}

QHttpServerResponse QtHttpTransport::dispatch(const HttpRequest &request)
{
    bool pathMatched = false;

    for (const RouteEntry &route : m_routes) {
        if (route.path != request.path)
            continue;

        pathMatched = true;

        if (route.method != toMethod(request.method))
            continue;

        if (!route.handler) {
            qCWarning(lcTransport) << "路由未绑定处理器：" << route.path;
            return makeErrorResponse(500, QStringLiteral("INTERNAL_ERROR"),
                                     QStringLiteral("服务内部错误"), request);
        }

        const HttpResponse response = route.handler(request);
        return QHttpServerResponse(QByteArray(response.contentType),
                                   QByteArray(response.body),
                                   static_cast<QHttpServerResponse::StatusCode>(response.status));
    }

    if (pathMatched) {
        return makeErrorResponse(405, QStringLiteral("METHOD_NOT_ALLOWED"),
                                 QStringLiteral("该资源不支持此请求方法"), request);
    }

    return makeErrorResponse(404, QStringLiteral("NOT_FOUND"),
                             QStringLiteral("请求的资源不存在"), request);
}

void QtHttpTransport::addRoute(const QString &method, const QString &path, Handler handler)
{
    const QHttpServerRequest::Method parsedMethod = toMethod(method);
    if (parsedMethod == QHttpServerRequest::Method::Unknown) {
        qCWarning(lcTransport) << "忽略无法识别的方法" << method << "路径" << path;
        return;
    }

    bool pathAlreadyRegistered = false;
    for (const RouteEntry &entry : m_routes) {
        if (entry.path == path) {
            pathAlreadyRegistered = true;
            break;
        }
    }

    m_routes.push_back(RouteEntry{parsedMethod, path, std::move(handler)});

    if (pathAlreadyRegistered || !m_server)
        return;

    registerPathInServer(*m_server, path);
}

void QtHttpTransport::registerPathInServer(QHttpServer &server, const QString &path)
{
    // 同一路径只向 Qt 路由注册一次；方法匹配与 405 应答统一由 dispatch 处理。
    server.route(path, QHttpServerRequest::Method::AnyKnown,
                 [this](const QHttpServerRequest &request) {
                     return dispatch(toRequestView(request));
                 });
}

bool QtHttpTransport::listen(const QString &address, quint16 port, QString *error)
{
    if (m_server) {
        if (error)
            *error = QStringLiteral("传输层已处于监听状态");
        return false;
    }

    const QHostAddress host(address);
    if (host.isNull()) {
        if (error)
            *error = QStringLiteral("无法解析监听地址：%1").arg(address);
        return false;
    }

    auto server = std::make_unique<QHttpServer>();

    // 未匹配路由返回契约中的错误载荷，避免暴露 Qt 默认页面或内部信息。
    server->setMissingHandler(server.get(),
                              [](const QHttpServerRequest &request,
                                 QHttpServerResponder &responder) {
                                  responder.sendResponse(makeErrorResponse(
                                      404, QStringLiteral("NOT_FOUND"),
                                      QStringLiteral("请求的资源不存在"),
                                      toRequestView(request)));
                              });

    for (const RouteEntry &route : m_routes)
        registerPathInServer(*server, route.path);

    // 不指定 parent：bind() 成功后由 QHttpServer 接管其生命周期。
    auto *listener = new QTcpServer();
    if (!listener->listen(host, port)) {
        const QString reason = listener->errorString();
        delete listener;
        if (error)
            *error = QStringLiteral("监听 %1:%2 失败：%3").arg(address).arg(port).arg(reason);
        return false;
    }

    if (!server->bind(listener)) {
        listener->close();
        delete listener;
        if (error)
            *error = QStringLiteral("绑定 HTTP 服务失败：%1:%2").arg(address).arg(port);
        return false;
    }

    m_listener = listener;
    m_server = std::move(server);

    qCInfo(lcTransport).noquote()
        << QStringLiteral("HTTP 传输层已监听 %1:%2").arg(address).arg(m_listener->serverPort());
    return true;
}

void QtHttpTransport::stop()
{
    if (m_listener) {
        // 先停止接受新连接；对象随 m_server 一起析构。
        m_listener->close();
        m_listener = nullptr;
    }

    if (m_server) {
        m_server.reset();
        qCInfo(lcTransport) << "HTTP 传输层已停止监听";
    }
}

quint16 QtHttpTransport::boundPort() const
{
    return m_listener ? m_listener->serverPort() : 0;
}

}  // namespace powercommscada::transport
