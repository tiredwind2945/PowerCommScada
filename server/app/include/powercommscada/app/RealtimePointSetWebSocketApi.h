#pragma once

#include "powercommscada/transport/HttpTypes.h"

#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QSet>
#include <QTimer>

#include <memory>
#include <utility>

namespace powercommscada::transport { class IWebSocketPeer; }
namespace powercommscada::app {
class RealtimePointSetHttpApi;
class ForwardIngress;

/// 当前页的至多32个点共用一个连接；显示更新合并，授权每次推送及定期复核。
class RealtimePointSetWebSocketApi final : public QObject
{
    Q_OBJECT
public:
    static constexpr qsizetype MaximumClients = 64;
    static constexpr qint64 MaximumQueuedBytes = 1024 * 1024;

    RealtimePointSetWebSocketApi(RealtimePointSetHttpApi &http,
                                 ForwardIngress *ingress,
                                 QSet<QString> allowedOrigins,
                                 QObject *parent = nullptr);
    RealtimePointSetWebSocketApi(RealtimePointSetHttpApi &http,
                                 ForwardIngress &ingress,
                                 QSet<QString> allowedOrigins,
                                 QObject *parent = nullptr)
        : RealtimePointSetWebSocketApi(http, &ingress, std::move(allowedOrigins), parent) {}
    bool canAccept(const transport::HttpRequest &request) const;
    void accept(const transport::HttpRequest &request, transport::IWebSocketPeer *peer);
    void invalidateScopes(QStringView projectId = {});
    qsizetype activeSubscriptions() const { return m_clients.size(); }
    quint64 resyncCount() const { return m_resyncCount; }

private:
    struct Client;
    void markDirty(const std::shared_ptr<Client> &client);
    void schedule(const Client &client);
    void flush();
    void refresh(const std::shared_ptr<Client> &client);
    void sendResync(const std::shared_ptr<Client> &client, QStringView reason);
    void pointChanged(const QString &nodeId, const QString &projectId);

    RealtimePointSetHttpApi &m_http;
    QSet<QString> m_allowedOrigins;
    QHash<transport::IWebSocketPeer *, std::shared_ptr<Client>> m_clients;
    QTimer m_recheck;
    QTimer m_flush;
    QElapsedTimer m_clock;
    qint64 m_slowLogWindowEnd = 0;
    int m_slowLogs = 0;
    quint64 m_resyncCount = 0;
};

} // namespace powercommscada::app
