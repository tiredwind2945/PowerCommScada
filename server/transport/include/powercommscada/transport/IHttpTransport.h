#pragma once

#include "powercommscada/transport/HttpTypes.h"

#include <QFuture>
#include <QString>
#include <functional>

namespace powercommscada::transport {
class IWebSocketPeer;

/// HTTP 传输适配的抽象边界。
///
/// 需求文档 §3.2 与 REQ-FWD-11 的同一条思路：契约固定、传输可替换。
/// 业务模块只依赖本接口；替换为其他入口组件时，不改动任何业务代码。
///
/// 安全边界：Qt HTTP Server 官方限定用于本地或可信网络，不应直接暴露互联网
/// （需求文档 §3.2 / T1）。生产入口的 TLS、请求限制与资源服务由安装包一并部署
/// 并维护的入口组件承担。
class IHttpTransport
{
public:
    /// 业务路由处理器。
    ///
    /// 处理器必须自行完成鉴权与数据范围过滤（REQ-AUTH-07）：传输层不做授权判断，
    /// 前端隐藏菜单也不构成授权。
    using Handler = std::function<HttpResponse(const HttpRequest &)>;
    /// 异步处理器必须返回最终会完成的 future；不得在入口线程等待数据库或密码任务。
    using AsyncHandler =
        std::function<QFuture<HttpResponse>(const HttpRequest &)>;
    using WebSocketGuard = std::function<bool(const HttpRequest &)>;
    using WebSocketHandler =
        std::function<void(const HttpRequest &, IWebSocketPeer *)>;

    virtual ~IHttpTransport() = default;

    /// 绑定监听地址。失败返回 false，并通过 error 给出可读原因。
    virtual bool listen(const QString &address, quint16 port, QString *error) = 0;

    /// 停止接受新请求并释放监听。可重复调用。
    virtual void stop() = 0;

    /// 实际生效的监听端口；未监听时为 0。
    virtual quint16 boundPort() const = 0;

    /// 注册路由。method 使用大写方法名（GET / POST / PUT / PATCH / DELETE）。
    virtual void addRoute(const QString &method, const QString &path, Handler handler) = 0;
    virtual void addAsyncRoute(const QString &method, const QString &path,
                               AsyncHandler handler) = 0;
    /// 升级守卫同步检查 Origin/容量；业务会话及订阅授权在连接接受后异步校验。
    virtual void addWebSocketRoute(const QString &path, WebSocketGuard guard,
                                   WebSocketHandler handler) = 0;
};

}  // namespace powercommscada::transport
