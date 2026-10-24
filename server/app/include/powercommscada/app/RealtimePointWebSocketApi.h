#pragma once

#include "powercommscada/transport/HttpTypes.h"

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QTimer>

#include <memory>

namespace powercommscada::transport { class IWebSocketPeer; }
namespace powercommscada::app {
class RealtimePointHttpApi;
class ForwardIngress;

/// 单连接订阅一个稳定逻辑点；每次推送和周期检查均重新读取当前会话授权。
class RealtimePointWebSocketApi final : public QObject
{
    Q_OBJECT
public:
    static constexpr qsizetype MaximumClients = 64;
    static constexpr qint64 MaximumQueuedBytes = 64 * 1024;
    RealtimePointWebSocketApi(RealtimePointHttpApi &http,
                              ForwardIngress &ingress,
                              QObject *parent = nullptr);
    void accept(const transport::HttpRequest &request,
                transport::IWebSocketPeer *peer);
    void invalidateScopes(QStringView projectId = {});
    qsizetype activeSubscriptions() const { return m_clients.size(); }
    quint64 resyncCount() const { return m_resyncCount; }

private:
    struct Client;
    void refresh(const std::shared_ptr<Client> &client);
    void sendResync(const std::shared_ptr<Client> &client, QStringView reason);
    void pointChanged(const QString &nodeId, const QString &projectId);

    RealtimePointHttpApi &m_http;
    QHash<transport::IWebSocketPeer *, std::shared_ptr<Client>> m_clients;
    QTimer m_recheck;
    quint64 m_resyncCount = 0;
};

}  // namespace powercommscada::app
