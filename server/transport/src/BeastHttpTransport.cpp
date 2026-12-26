#include "powercommscada/transport/BeastHttpTransport.h"
#include "powercommscada/transport/IWebSocketPeer.h"
#include <powercomm/network/NetworkRuntime.h>

#include <QCoreApplication>
#include <QFutureWatcher>
#include <QHttpHeaders>
#include <QLoggingCategory>
#include <QPointer>
#include <QSet>
#include <QUrl>
#include <QUuid>

Q_LOGGING_CATEGORY(lcTransport, "scada.transport")

namespace powercommscada::transport {
namespace {
namespace net = powercomm::network;
using Reply = std::shared_ptr<net::Reply>;

HttpResponse httpError(int status, const QString &code, const QString &message,
                       const HttpRequest &request)
{
    auto response = HttpResponse::json(makeErrorPayload(code, message, request.requestId, request.path), status);
    response.headers.push_back({QByteArrayLiteral("Cache-Control"), QByteArrayLiteral("no-store")});
    return response;
}

QUrl requestUrl(std::string_view target)
{
    return QUrl::fromEncoded(QByteArray::fromRawData(target.data(), qsizetype(target.size())), QUrl::StrictMode);
}

HttpRequest toRequest(const net::HttpRequest &request)
{
    HttpRequest view;
    const auto url = requestUrl(request.target);
    view.method = QString::fromStdString(request.method);
    view.path = url.path();
    view.query = url.query(QUrl::FullyEncoded);
    view.peerAddress = QString::fromStdString(request.peerAddress).toLower();
    view.body = QByteArray::fromStdString(request.body);
    for (const auto &[key, raw] : request.headers) {
        const auto name = QString::fromStdString(key);
        const auto value = QString::fromStdString(raw);
        auto it = view.headers.find(name);
        if (it == view.headers.end()) {
            view.headers.insert(name, value);
        } else {
            // Preserve ambiguity for Origin, CSRF and cookie validation.
            it->append(name == u"cookie" ? QStringLiteral("; ") : QStringLiteral(","));
            it->append(value);
        }
    }
    view.requestId = view.headers.value(QStringLiteral("x-request-id"));
    if (view.requestId.isEmpty())
        view.requestId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    return view;
}

net::SharedBytes outgoingBytes(const QByteArray &bytes)
{
    if (bytes.isEmpty()) return {};
    // fromRawData has no allocation to retain. Snapshot borrowed bytes before
    // handing them to another thread, otherwise share the Qt allocation.
    if (!bytes.capacity()) return bytes.toStdString();
    return net::SharedBytes(std::make_shared<const QByteArray>(bytes));
}

net::HttpResponse toResponse(const HttpResponse &value)
{
    net::HttpResponse response;
    response.status = value.status;
    response.contentType = value.contentType.toStdString();
    response.body = outgoingBytes(value.body);
    QHttpHeaders fields;
    for (const auto &header : value.headers) {
        if (fields.append(QString::fromLatin1(header.first), QString::fromLatin1(header.second)))
            response.headers.emplace_back(header.first.toStdString(), header.second.toStdString());
        else
            qCWarning(lcTransport) << "忽略非法响应头名称或值";
    }
    return response;
}

class BeastWebSocketPeer final : public IWebSocketPeer
{
public:
    explicit BeastWebSocketPeer(std::shared_ptr<net::WebSocket> socket, QObject *parent)
        : IWebSocketPeer(parent), m_socket(std::move(socket)) {}

    bool sendText(const QByteArray &utf8) override { return m_socket->sendText(outgoingBytes(utf8)); }
    qint64 queuedBytes() const override { return qint64(m_socket->queuedBytes()); }
    void close() override { m_socket->close(); }
    void closeWithText(const QByteArray &notice, qint64 maxQueuedBytes) override {
        m_socket->closeWithText(outgoingBytes(notice), std::size_t(qMax(qint64(0), maxQueuedBytes)));
    }
    void abort() override { m_socket->abort(); }

private:
    std::shared_ptr<net::WebSocket> m_socket;
};

void finish(const Reply &target, const HttpRequest &request, HttpResponse response)
{
    // Prepare the immutable payload before taking the authorization lock.
    // send() admits it to the connection queue synchronously under that lock.
    auto outgoing = toResponse(response);
    bool submitted = false;
    const auto enqueue = [&] {
        if (submitted) return;
        submitted = true;
        target->send(std::move(outgoing));
    };
    try {
        if (response.outboundGuard) response.outboundGuard(enqueue);
        else enqueue();
    } catch (...) { /* Never expose the original response after a guard failure. */ }
    if (!submitted) {
        const bool readOnly = request.method == u"GET" || request.method == u"HEAD";
        target->send(toResponse(httpError(readOnly ? 403 : 503,
            readOnly ? QStringLiteral("SCOPE_CHANGED") : QStringLiteral("SCOPE_RESULT_UNKNOWN"),
            readOnly ? QStringLiteral("授权范围已变化，请重新读取")
                     : QStringLiteral("操作结果暂不可披露，请按原操作 ID 核验"), request)));
    }
}

} // namespace

struct BeastHttpTransport::Impl
{
    struct SocketRoute {
        WebSocketGuard guard;
        WebSocketHandler handler;
    };
    net::NetworkRuntime runtime;
    RequestFence fence;
    BodyLimit bodyLimit;
    QHash<QString, QHash<QString, AsyncHandler>> routes;
    QHash<QString, SocketRoute> sockets;
    // Recreated for each listen. All queued deliveries from the old generation
    // cease when its context is destroyed, even if the port is reused.
    std::unique_ptr<QObject> delivery;
    QSet<BeastWebSocketPeer *> peers;
    quint64 resyncRequired = 0;

    void upgrade(const HttpRequest &view, const Reply &target)
    {
        const auto route = sockets.value(view.path);
        if (view.method != u"GET" || !view.body.isEmpty() || !route.guard || !route.guard(view)) {
            target->send(toResponse(httpError(403, "UPGRADE_REJECTED", QStringLiteral("拒绝订阅"), view)));
            return;
        }
        auto peer = std::make_shared<QPointer<BeastWebSocketPeer>>();
        net::WebSocketCallbacks callbacks;
        callbacks.opened = [this, view, route, peer](std::shared_ptr<net::WebSocket> socket) {
            // The application policy or endpoint capacity may change during the handshake.
            if (!route.guard(view)) {
                socket->abort();
                return;
            }
            auto *client = new BeastWebSocketPeer(std::move(socket), delivery.get());
            *peer = client;
            peers.insert(client);
            connect(client, &IWebSocketPeer::resyncRequired, delivery.get(), [this] { ++resyncRequired; });
            connect(client, &QObject::destroyed, delivery.get(), [this, client] { peers.remove(client); });
            connect(client, &IWebSocketPeer::disconnected, client, &QObject::deleteLater);
            route.handler(view, client);
        };
        callbacks.text = [peer](std::string text) {
            if (*peer) emit (*peer)->textReceived(QString::fromStdString(text));
        };
        callbacks.disconnected = [peer] {
            if (*peer) emit (*peer)->disconnected();
        };
        target->upgrade(std::move(callbacks));
    }

    QFuture<HttpResponse> dispatch(const HttpRequest &view)
    {
        auto route = routes.constFind(view.path);
        if (route == routes.cend())
            return QtFuture::makeReadyValueFuture(httpError(404, "NOT_FOUND", QStringLiteral("请求的资源不存在"), view));
        const auto handler = route->value(view.method);
        if (!handler)
            return QtFuture::makeReadyValueFuture(httpError(405, "METHOD_NOT_ALLOWED", QStringLiteral("该资源不支持此请求方法"), view));

        std::optional<HttpResponse> rejection;
        auto lock = fence ? fence(view, &rejection) : std::shared_ptr<void>{};
        if (rejection) return QtFuture::makeReadyValueFuture(std::move(*rejection));
        auto future = handler(view);
        if (lock) {
            // A write continues to protect the instance after the peer disconnects
            // or the listener stops. Tie the lease to the real worker completion.
            auto *watcher = new QFutureWatcher<HttpResponse>(QCoreApplication::instance());
            connect(watcher, &QFutureWatcher<HttpResponse>::finished, watcher,
                    [watcher, lock = std::move(lock)] { watcher->deleteLater(); });
            watcher->setFuture(future);
        }
        return future;
    }

    void handle(net::HttpRequest raw, Reply target)
    {
        if (!target->active()) return;
        auto view = toRequest(raw);
        const bool upgrading = raw.upgrade;
        raw = {};
        try {
            if (view.path.isEmpty()) {
                target->send(toResponse(httpError(400, "INVALID_REQUEST", QStringLiteral("请求格式无效"), view)));
                return;
            }
            if (upgrading) {
                upgrade(view, target);
                return;
            }
            auto future = dispatch(view);
            // Retain only the minimal error context across the asynchronous boundary.
            view.body.clear();
            view.headers.clear();
            view.query.clear();
            const auto unavailable = [target, view] {
                target->send(toResponse(httpError(503, "SERVICE_UNAVAILABLE", QStringLiteral("服务暂不可用"), view)));
            };
            // Static assets and synchronous routes already have their result.
            // Never wait on an unfinished future on the application thread.
            if (future.isFinished() && !future.isCanceled() && future.isResultReadyAt(0)) {
                try {
                    if (target->active()) finish(target, view, future.result());
                } catch (...) { unavailable(); }
                return;
            }
            auto *context = delivery.get();
            future.then(context, [target, view](HttpResponse response) {
                if (target->active()) finish(target, view, std::move(response));
            }).onFailed(context, unavailable).onCanceled(context, unavailable);
        } catch (...) {
            qCWarning(lcTransport) << "路由处理器抛出异常";
            target->send(toResponse(httpError(500, "INTERNAL_ERROR", QStringLiteral("服务内部错误"), view)));
        }
    }
};

BeastHttpTransport::BeastHttpTransport(RequestFence fence, BodyLimit bodyLimit)
    : m_impl(std::make_unique<Impl>())
{
    m_impl->fence = std::move(fence);
    m_impl->bodyLimit = std::move(bodyLimit);
}

BeastHttpTransport::~BeastHttpTransport()
{
    stop();
}

void BeastHttpTransport::addRoute(const QString &method, const QString &path, Handler handler)
{
    addAsyncRoute(method, path, [handler = std::move(handler)](const auto &request) {
        return QtFuture::makeReadyValueFuture(handler(request));
    });
}

void BeastHttpTransport::addAsyncRoute(const QString &method, const QString &path, AsyncHandler handler)
{
    const auto key = method.trimmed().toUpper();
    static const QSet<QString> methods{"GET", "POST", "PUT", "PATCH", "DELETE", "OPTIONS", "HEAD"};
    if (!methods.contains(key) || path.isEmpty() || !handler) return;
    auto &byMethod = m_impl->routes[path];
    if (!byMethod.contains(key)) byMethod.insert(key, std::move(handler));
}

void BeastHttpTransport::addWebSocketRoute(const QString &path, WebSocketGuard guard,
                                           WebSocketHandler handler)
{
    if (!path.isEmpty() && guard && handler && !m_impl->sockets.contains(path))
        m_impl->sockets.insert(path, Impl::SocketRoute{std::move(guard), std::move(handler)});
}

bool BeastHttpTransport::listen(const QString &address, quint16 port, QString *error)
{
    if (m_impl->delivery) {
        if (error) *error = QStringLiteral("传输层已处于监听状态");
        return false;
    }
    m_impl->delivery = std::make_unique<QObject>();
    m_impl->resyncRequired = 0;
    net::ListenerOptions options;
    options.post = [context = m_impl->delivery.get()](std::function<void()> callback) {
        QMetaObject::invokeMethod(context, std::move(callback), Qt::QueuedConnection);
    };
    options.request = [this](net::HttpRequest request, Reply reply) {
        m_impl->handle(std::move(request), std::move(reply));
    };
    options.error = [](int status, std::string code) {
        HttpRequest view;
        view.requestId = QUuid::createUuid().toString(QUuid::WithoutBraces);
        return toResponse(httpError(status, QString::fromStdString(code),
                                    status == 503 ? QStringLiteral("服务暂不可用") : QStringLiteral("请求被拒绝"), view));
    };
    if (m_impl->bodyLimit) {
        options.bodyLimit = [limit = m_impl->bodyLimit](std::string_view method, std::string_view target) {
            return limit(QString::fromLatin1(method.data(), qsizetype(method.size())), requestUrl(target).path());
        };
    }
    std::string reason;
    if (!m_impl->runtime.listen(address.toStdString(), port, std::move(options), reason)) {
        m_impl->delivery.reset();
        if (error) *error = QStringLiteral("监听 %1:%2 失败：%3").arg(address).arg(port).arg(QString::fromStdString(reason));
        return false;
    }
    qCInfo(lcTransport).noquote() << QStringLiteral("HTTP 传输层已监听 %1:%2").arg(address).arg(boundPort());
    return true;
}

void BeastHttpTransport::stop()
{
    if (!m_impl->delivery) return;
    for (auto *peer : std::as_const(m_impl->peers)) peer->abort();
    m_impl->runtime.stop();
    m_impl->delivery.reset();
    m_impl->peers.clear();
}

quint16 BeastHttpTransport::boundPort() const
{
    return m_impl->runtime.boundPort();
}

QJsonObject BeastHttpTransport::networkMetrics() const
{
    const auto metrics = m_impl->runtime.metrics();
    return {
        {"networkActiveHttp", QString::number(metrics.activeHttp)},
        {"networkPeakHttp", QString::number(metrics.peakHttp)},
        {"networkActiveWebSockets", QString::number(metrics.activeWebSockets)},
        {"networkPeakWebSockets", QString::number(metrics.peakWebSockets)},
        {"networkRequests", QString::number(metrics.requests)},
        {"networkBytesRead", QString::number(metrics.bytesRead)},
        {"networkBytesWritten", QString::number(metrics.bytesWritten)},
        {"networkQueuedBytes", QString::number(metrics.queuedBytes)},
        {"networkPeakQueuedBytes", QString::number(metrics.peakQueuedBytes)},
        {"networkRejected", QString::number(metrics.rejected)},
        {"networkTimeouts", QString::number(metrics.timeouts)},
        {"networkDisconnected", QString::number(metrics.disconnected)},
        {"networkInFlightBytes", QString::number(metrics.inFlightBytes)},
        {"networkResyncRequired", QString::number(m_impl->resyncRequired)},
        {"networkIoWaitUs", QString::number(metrics.ioWaitUs)},
        {"networkApplicationWaitUs", QString::number(metrics.applicationWaitUs)},
        {"networkP50Ms", QString::number(metrics.p50Ms)},
        {"networkP95Ms", QString::number(metrics.p95Ms)},
        {"networkP99Ms", QString::number(metrics.p99Ms)}
    };
}

} // namespace powercommscada::transport
