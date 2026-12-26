#pragma once

#include <QByteArray>
#include <QHash>
#include <QJsonObject>
#include <QPair>
#include <QString>
#include <QVector>
#include <functional>
#include <memory>
#include <optional>

namespace powercommscada::transport {

// The application owns authorization/scope/request-generation evidence. The
// transport only supplies the actual enqueue operation. A false result means
// that enqueue was not called. Implementations must hold their short-lived
// security gate across both the final evidence check and this operation.
using OutboundGuard = std::function<bool(const std::function<void()> &enqueue)>;

/// 传输无关的请求视图。
///
/// 业务处理器只接触这一个类型，不接触具体 HTTP 库的请求对象，
/// 便于在入口组件替换时保持业务代码不变。
struct HttpRequest
{
    /// 大写形式的方法名，例如 GET / POST。
    QString method;
    /// 不含查询串的路径，例如 /api/v1/health。
    QString path;
    /// 保留百分号编码的查询串，不含前导 ?；业务边界自行校验允许字段。
    QString query;
    /// 请求头，键统一转为小写。
    QHash<QString, QString> headers;
    QByteArray body;
    /// 由传输层生成的请求标识，用于把用户可见错误与日志、审计关联。
    QString requestId;
    /// 实际 TCP 对端 IP 的规范字符串；转发头仍保留在 headers，不能替代该值。
    QString peerAddress;
};

/// 传输无关的响应。默认按 JSON 返回，与 contracts/http/v1 的契约一致。
struct HttpResponse
{
    int status = 200;
    QByteArray contentType = QByteArrayLiteral("application/json; charset=utf-8");
    QByteArray body;
    /// 允许同名响应头（例如多个 Set-Cookie）；名称和值必须是合法 HTTP 字节。
    QVector<QPair<QByteArray, QByteArray>> headers;
    OutboundGuard outboundGuard;

    static HttpResponse json(const QJsonObject &payload, int status = 200);
};

/// Optional instance write guard. Keep the returned lease until the handler
/// finishes, including when a client disconnects before the result is ready.
using RequestFence = std::function<std::shared_ptr<void>(
    const HttpRequest &, std::optional<HttpResponse> *)>;

/// C-API-06 要求的统一业务错误载荷。
///
/// 面向用户的信息不得包含 SQL、口令、堆栈或内部路径；具体原因写入服务端日志，
/// 由 requestId 关联。
QJsonObject makeErrorPayload(const QString &code,
                             const QString &message,
                             const QString &requestId,
                             const QString &resource);

}  // namespace powercommscada::transport
