#pragma once

#include "powercommscada/transport/IHttpTransport.h"

#include <QHttpServer>
#include <QHttpServerRequest>
#include <QHttpServerResponse>
#include <QObject>
#include <QSet>

#include <memory>
#include <optional>
#include <vector>

class QTcpServer;
class QWebSocket;

namespace powercommscada::transport {
class QtWebSocketPeer;

/// 基于 Qt HTTP Server 的传输实现。
///
/// Qt 6.10 起 QHttpServer 不再提供 listen()：监听由调用方持有的 QTcpServer 完成，
/// 再通过 QAbstractHttpServer::bind() 交由其托管（bind 成功后该 QTcpServer
/// 会被重新 parent 到 QHttpServer）。
///
/// 路由表保存在本类而不是 QHttpServer 中：stop() 会整体释放 QHttpServer，
/// 重新 listen() 时按路由表重建，因此 stop / listen 可以安全地反复调用。
class QtHttpTransport final : public QObject, public IHttpTransport
{
    Q_OBJECT

public:
    explicit QtHttpTransport(QObject *parent = nullptr);
    ~QtHttpTransport() override;
    using RequestFence = std::function<std::shared_ptr<void>(const HttpRequest &, std::optional<HttpResponse> *)>;
    void setRequestFence(RequestFence fence) { m_requestFence=std::move(fence); }

    bool listen(const QString &address, quint16 port, QString *error) override;
    void stop() override;
    quint16 boundPort() const override;
    void addRoute(const QString &method, const QString &path, Handler handler) override;
    void addAsyncRoute(const QString &method, const QString &path,
                       AsyncHandler handler) override;
    void addWebSocketRoute(const QString &path, WebSocketGuard guard,
                           WebSocketHandler handler) override;

private:
    struct RouteEntry
    {
        QHttpServerRequest::Method method = QHttpServerRequest::Method::Unknown;
        QString path;
        Handler handler;
        AsyncHandler asyncHandler;
    };
    struct WebSocketEntry
    {
        QString path;
        WebSocketGuard guard;
        WebSocketHandler handler;
    };

    /// 把大写方法名映射为 Qt 枚举；无法识别时返回 Unknown。
    static QHttpServerRequest::Method toMethod(const QString &method);

    static HttpRequest toRequestView(const QHttpServerRequest &request);
    static HttpRequest toRequestView(const QWebSocket &socket);

    /// 统一的方法匹配与错误应答：路径匹配但方法不符返回 405，无匹配路径返回 404。
    QFuture<HttpResponse> dispatch(const HttpRequest &request);

    static QHttpServerResponse toQtResponse(HttpResponse response);

    static QHttpServerResponse makeErrorResponse(int status,
                                                 const QString &code,
                                                 const QString &message,
                                                 const HttpRequest &request);

    void registerPathInServer(QHttpServer &server, const QString &path);
    void registerWebSocketEntry(QHttpServer &server, const WebSocketEntry &entry);
    void acceptWebSocket(QHttpServer &server);

    /// 路由表跨 listen / stop 保留。
    std::vector<RouteEntry> m_routes;
    std::vector<WebSocketEntry> m_webSocketRoutes;
    QSet<QtWebSocketPeer *> m_webSocketPeers;
    /// 每次 listen() 重建；stop() 时释放。
    std::unique_ptr<QHttpServer> m_server;
    /// 由 m_server 托管生命周期，本指针仅用于查询端口与关闭监听。
    QTcpServer *m_listener = nullptr;
    quint64 m_requestGeneration = 1;
    RequestFence m_requestFence;
};

}  // namespace powercommscada::transport
