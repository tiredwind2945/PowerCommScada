#include "powercommscada/transport/QtHttpTransport.h"
#include <QFutureWatcher>
#include "powercommscada/transport/QtWebSocketPeer.h"

#include <QHostAddress>
#include <QHttpHeaders>
#include <QHttpServerResponder>
#include <QHttpServerWebSocketUpgradeResponse>
#include <QFuture>
#include <QJsonDocument>
#include <QLoggingCategory>
#include <QMultiHash>
#include <QNetworkRequest>
#include <QTcpServer>
#include <QWebSocket>
#include <QUuid>

#include <exception>
#include <algorithm>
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

HttpResponse httpError(int status, const QString &code, const QString &message,
                       const HttpRequest &request)
{
    auto response = HttpResponse::json(makeErrorPayload(code, message, request.requestId, request.path), status);
    response.headers.push_back({QByteArrayLiteral("Cache-Control"), QByteArrayLiteral("no-store")});
    return response;
}

}  // namespace

QtHttpTransport::QtHttpTransport(QObject *parent)
    : QObject(parent)
{
}

QtHttpTransport::~QtHttpTransport()
{
    stop();
}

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
    view.query = request.url().query(QUrl::FullyEncoded);
    view.body = request.body();
    view.peerAddress = request.remoteAddress().toString().toLower();

    const QMultiHash<QByteArray, QByteArray> rawHeaders = request.headers().toMultiHash();
    for (auto it = rawHeaders.cbegin(); it != rawHeaders.cend(); ++it) {
        const QString name = QString::fromLatin1(it.key()).toLower();
        const QString value = QString::fromUtf8(it.value());
        if (!view.headers.contains(name)) {
            view.headers.insert(name, value);
            continue;
        }
        // 安全敏感头不能被“最后一个覆盖”。Cookie 按 RFC 语义连接，其他重复头
        // 用逗号显式保留歧义，业务校验会拒绝 Origin/CSRF 等重复值。
        view.headers[name].append(
            name == QStringLiteral("cookie") ? QStringLiteral("; ")
                                              : QStringLiteral(","));
        view.headers[name].append(value);
    }

    view.requestId = view.headers.value(QStringLiteral("x-request-id"));
    if (view.requestId.isEmpty())
        view.requestId = QUuid::createUuid().toString(QUuid::WithoutBraces);

    return view;
}

HttpRequest QtHttpTransport::toRequestView(const QWebSocket &socket)
{
    HttpRequest view;
    view.method = QStringLiteral("GET");
    view.path = socket.requestUrl().path();
    view.query = socket.requestUrl().query(QUrl::FullyEncoded);
    view.peerAddress = socket.peerAddress().toString().toLower();
    const QNetworkRequest request = socket.request();
    for (const QByteArray &rawName : request.rawHeaderList()) {
        const QString name = QString::fromLatin1(rawName).toLower();
        const QString value = QString::fromUtf8(request.rawHeader(rawName));
        if (view.headers.contains(name)) {
            view.headers[name].append(name == QStringLiteral("cookie")
                ? QStringLiteral("; ") : QStringLiteral(","));
            view.headers[name].append(value);
        } else view.headers.insert(name, value);
    }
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

QHttpServerResponse QtHttpTransport::toQtResponse(HttpResponse response)
{
    QHttpServerResponse result(
        std::move(response.contentType), std::move(response.body),
        static_cast<QHttpServerResponse::StatusCode>(response.status));
    QHttpHeaders headers = result.headers();
    for (const auto &header : std::as_const(response.headers)) {
        if (!headers.append(QString::fromLatin1(header.first),
                            QString::fromLatin1(header.second))) {
            qCWarning(lcTransport) << "忽略非法响应头名称或值";
        }
    }
    result.setHeaders(std::move(headers));
    return result;
}

QFuture<HttpResponse> QtHttpTransport::dispatch(
    const HttpRequest &request)
{
    bool pathMatched = false;

    for (const RouteEntry &route : m_routes) {
        if (route.path != request.path)
            continue;

        pathMatched = true;

        if (route.method != toMethod(request.method))
            continue;

        if (!route.handler && !route.asyncHandler) {
            qCWarning(lcTransport) << "路由未绑定处理器：" << route.path;
            return QtFuture::makeReadyFuture(httpError(
                500, QStringLiteral("INTERNAL_ERROR"),
                QStringLiteral("服务内部错误"), request));
        }

        try {
            std::optional<HttpResponse> rejection;
            auto fence=m_requestFence?m_requestFence(request,&rejection):std::shared_ptr<void>{};
            if(rejection)return QtFuture::makeReadyFuture(std::move(*rejection));
            if (route.asyncHandler) {
                QFuture<HttpResponse> response = route.asyncHandler(request);
                if(fence){
                    // Keep the lock until the actual worker finishes, including
                    // when the browser disconnects and its response is canceled.
                    auto *watcher=new QFutureWatcher<HttpResponse>(this);
                    connect(watcher,&QFutureWatcher<HttpResponse>::finished,watcher,[watcher,fence=std::move(fence)]{watcher->deleteLater();});
                    watcher->setFuture(response);
                }
                // QFuture::then() 产生的合法待完成 continuation 在源任务结束前
                // isValid() 可能为 false，不能把该状态误判成无效 future。
                return response;
            }
            return QtFuture::makeReadyFuture(route.handler(request));
        } catch (const std::exception &) {
            qCWarning(lcTransport) << "路由处理器抛出异常：" << route.path;
            return QtFuture::makeReadyFuture(httpError(
                500, QStringLiteral("INTERNAL_ERROR"),
                QStringLiteral("服务内部错误"), request));
        } catch (...) {
            qCWarning(lcTransport) << "路由处理器抛出未知异常：" << route.path;
            return QtFuture::makeReadyFuture(httpError(
                500, QStringLiteral("INTERNAL_ERROR"),
                QStringLiteral("服务内部错误"), request));
        }
    }

    if (pathMatched) {
        return QtFuture::makeReadyFuture(httpError(
            405, QStringLiteral("METHOD_NOT_ALLOWED"),
            QStringLiteral("该资源不支持此请求方法"), request));
    }

    return QtFuture::makeReadyFuture(httpError(
        404, QStringLiteral("NOT_FOUND"),
        QStringLiteral("请求的资源不存在"), request));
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

    m_routes.push_back(
        RouteEntry{parsedMethod, path, std::move(handler), {}});

    if (pathAlreadyRegistered || !m_server)
        return;

    registerPathInServer(*m_server, path);
}

void QtHttpTransport::addAsyncRoute(const QString &method, const QString &path,
                                    AsyncHandler handler)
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

    m_routes.push_back(
        RouteEntry{parsedMethod, path, {}, std::move(handler)});
    if (pathAlreadyRegistered || !m_server)
        return;
    registerPathInServer(*m_server, path);
}

void QtHttpTransport::addWebSocketRoute(const QString &path,
                                       WebSocketGuard guard,
                                       WebSocketHandler handler)
{
    if (path.isEmpty() || !guard || !handler) return;
    m_webSocketRoutes.push_back({path, std::move(guard), std::move(handler)});
    if (m_server) registerWebSocketEntry(*m_server, m_webSocketRoutes.back());
}

void QtHttpTransport::registerWebSocketEntry(
    QHttpServer &server, const WebSocketEntry &entry)
{
    server.addWebSocketUpgradeVerifier(&server,
        [this, path = entry.path, guard = entry.guard](const QHttpServerRequest &request) {
            if (request.url().path() != path)
                return QHttpServerWebSocketUpgradeResponse::passToNext();
            if (request.method() != QHttpServerRequest::Method::Get
                || m_webSocketPeers.size() >= 64 || !guard(toRequestView(request)))
                return QHttpServerWebSocketUpgradeResponse::deny(403, QByteArrayLiteral("Forbidden"));
            return QHttpServerWebSocketUpgradeResponse::accept();
        });
}

void QtHttpTransport::acceptWebSocket(QHttpServer &server)
{
    while (server.hasPendingWebSocketConnections()) {
        auto socket = server.nextPendingWebSocketConnection();
        if (!socket) break;
        HttpRequest request = toRequestView(*socket);
        const auto route = std::find_if(m_webSocketRoutes.cbegin(),
            m_webSocketRoutes.cend(), [&](const WebSocketEntry &entry) {
                return entry.path == request.path;
            });
        if (route == m_webSocketRoutes.cend() || m_webSocketPeers.size() >= 64
            || !route->guard(request)) {
            socket->close();
            continue;
        }
        auto *peer = new QtWebSocketPeer(std::move(socket), this);
        m_webSocketPeers.insert(peer);
        connect(peer, &QObject::destroyed, this,
            [this, peer] { m_webSocketPeers.remove(peer); });
        connect(peer, &IWebSocketPeer::disconnected,
                peer, &QObject::deleteLater);
        route->handler(request, peer);
    }
}

void QtHttpTransport::registerPathInServer(QHttpServer &server, const QString &path)
{
    // 同一路径只向 Qt 路由注册一次；方法匹配与 405 应答统一由 dispatch 处理。
    server.route(path, QHttpServerRequest::Method::AnyKnown,
                 [this, context = &server](const QHttpServerRequest &request,
                                           QHttpServerResponder &responder) {
        const auto view = toRequestView(request);
        const auto generation = m_requestGeneration;
        auto target = std::make_shared<QHttpServerResponder>(std::move(responder));
        dispatch(view).then(context, [this, target, view, generation](HttpResponse value) {
            if (generation != m_requestGeneration) return;
            bool enqueued = false;
            const auto enqueue = [&] {
                if (enqueued || generation != m_requestGeneration) return;
                target->sendResponse(toQtResponse(std::move(value)));
                enqueued = true;
            };
            try {
                const auto guard = value.outboundGuard;
                if (guard) guard(enqueue);
                else enqueue();
            } catch (...) { /* fail closed without disclosing the original body */ }
            if (!enqueued) {
                const bool readOnly = view.method == QStringLiteral("GET") || view.method == QStringLiteral("HEAD");
                target->sendResponse(toQtResponse(httpError(readOnly ? 403 : 503,
                    readOnly ? QStringLiteral("SCOPE_CHANGED") : QStringLiteral("SCOPE_RESULT_UNKNOWN"),
                    readOnly ? QStringLiteral("授权范围已变化，请重新读取")
                             : QStringLiteral("操作结果暂不可披露，请按原操作 ID 核验"), view)));
            }
        }).onFailed(context, [target, view] {
            target->sendResponse(toQtResponse(httpError(503, QStringLiteral("SERVICE_UNAVAILABLE"),
                QStringLiteral("服务暂不可用"), view)));
        }).onCanceled(context, [target, view] {
            target->sendResponse(toQtResponse(httpError(503, QStringLiteral("SERVICE_UNAVAILABLE"),
                QStringLiteral("服务暂不可用"), view)));
        });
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

    for (const WebSocketEntry &entry : m_webSocketRoutes)
        registerWebSocketEntry(*server, entry);
    connect(server.get(), &QHttpServer::newWebSocketConnection,
            this, [this, source = server.get()] { acceptWebSocket(*source); });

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
    ++m_requestGeneration;
    const auto peers = m_webSocketPeers.values();
    for (auto *peer : peers) {
        peer->abort();
        delete peer;
    }
    m_webSocketPeers.clear();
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
