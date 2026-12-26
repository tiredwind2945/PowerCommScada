#pragma once

#include "powercommscada/transport/IHttpTransport.h"

#include <QObject>
#include <QStringView>
#include <memory>

namespace powercommscada::transport {

/// The network runtime owns all sockets. Routes, guards and peers run on the
/// owning Qt thread, including when a request is completed by a worker.
class BeastHttpTransport final : public QObject, public IHttpTransport
{
public:
    // Invoked on IO threads before reading a body. Supply an immutable lookup.
    using BodyLimit = std::function<std::size_t(QStringView method, QStringView path)>;

    explicit BeastHttpTransport(RequestFence fence = {}, BodyLimit bodyLimit = {});
    ~BeastHttpTransport() override;

    bool listen(const QString &address, quint16 port, QString *error) override;
    void stop() override;
    quint16 boundPort() const override;
    void addRoute(const QString &method, const QString &path, Handler handler) override;
    void addAsyncRoute(const QString &method, const QString &path, AsyncHandler handler) override;
    void addWebSocketRoute(const QString &path, WebSocketGuard guard,
                           WebSocketHandler handler) override;

    QJsonObject networkMetrics() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace powercommscada::transport
