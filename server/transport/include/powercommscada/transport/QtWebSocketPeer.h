#pragma once

#include "powercommscada/transport/IWebSocketPeer.h"

#include <QWebSocket>

#include <memory>

namespace powercommscada::transport {

class QtWebSocketPeer final : public IWebSocketPeer
{
    Q_OBJECT
public:
    explicit QtWebSocketPeer(std::unique_ptr<QWebSocket> socket,
                             QObject *parent = nullptr);
    ~QtWebSocketPeer() override;
    bool sendText(const QByteArray &utf8) override;
    qint64 queuedBytes() const override;
    void close() override;
    void abort() override;

private:
    std::unique_ptr<QWebSocket> m_socket;
};

}  // namespace powercommscada::transport
