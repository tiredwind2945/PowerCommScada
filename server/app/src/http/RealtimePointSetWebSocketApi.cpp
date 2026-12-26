#include "powercommscada/app/RealtimePointSetWebSocketApi.h"

#include "powercommscada/app/ForwardIngress.h"
#include "powercommscada/app/RealtimePointSetHttpApi.h"
#include "powercommscada/transport/IWebSocketPeer.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>

namespace powercommscada::app {

struct RealtimePointSetWebSocketApi::Client
{
    QPointer<transport::IWebSocketPeer> peer;
    transport::HttpRequest request;
    QString projectId;
    QSet<QString> nodeIds;
    QHash<QString, QSet<QString>> pointIds;
    QByteArray lastState;
    bool pending = false;
    bool dirty = false;
    bool resync = false;
    quint64 generation = 0;
};

namespace {
QByteArray envelope(QStringView type, QJsonValue value)
{
    return QJsonDocument(QJsonObject{
        {QStringLiteral("schemaVersion"), 1},
        {QStringLiteral("messageType"), type.toString()},
        {type == u"PointStates" ? QStringLiteral("states") : QStringLiteral("reason"), value}
    }).toJson(QJsonDocument::Compact);
}
} // namespace

RealtimePointSetWebSocketApi::RealtimePointSetWebSocketApi(
    RealtimePointSetHttpApi &http, ForwardIngress *ingress,
    QSet<QString> allowedOrigins, QObject *parent)
    : QObject(parent), m_http(http), m_allowedOrigins(std::move(allowedOrigins)),
      m_recheck(this), m_flush(this)
{
    if (ingress) {
        connect(ingress, &ForwardIngress::pointPartitionChanged,
                this, &RealtimePointSetWebSocketApi::pointChanged);
        const auto dirtyPoints = [this](const realtime::PointPartitionBatch &batch) {
                const auto clients = m_clients.values();
                for (const auto &client : clients) {
                    if (client->dirty || client->projectId != batch.identity.projectId) continue;
                    const auto points = client->pointIds.constFind(batch.identity.nodeId);
                    if (points == client->pointIds.cend()) continue;
                    for (const auto &update : batch.updates)
                        if (points->contains(update.point.pointId)) { client->dirty = true; break; }
                }
            };
        connect(ingress, &ForwardIngress::pointValuesChanged, this, dirtyPoints);
        connect(ingress, &ForwardIngress::pointDisplayValuesChanged, this, dirtyPoints);
        connect(ingress,&ForwardIngress::pointCoverageChanged,this,[this](const QString &node,const QString &project,const QSet<QString> &changed){
            for(const auto &client:m_clients){
                if(client->dirty||client->projectId!=project)continue;
                const auto points=client->pointIds.constFind(node);if(points==client->pointIds.cend())continue;
                for(const auto &point:*points)if(changed.contains(point)){client->dirty=true;break;}
            }
        });
    }
    m_recheck.setObjectName(QStringLiteral("realtimePointSetRecheck"));
    m_recheck.setInterval(10000);
    connect(&m_recheck, &QTimer::timeout, this, [this] {
        const auto clients = m_clients.values();
        for (const auto &client : clients) refresh(client);
    });
    m_recheck.start();
    m_flush.setInterval(100);
    connect(&m_flush, &QTimer::timeout, this, [this] {
        const auto clients = m_clients.values();
        for (const auto &client : clients)
            if (client->dirty && !client->pending) refresh(client);
    });
    m_flush.start();
}

bool RealtimePointSetWebSocketApi::canAccept(const transport::HttpRequest &request) const
{
    const auto origin = request.headers.value(QStringLiteral("origin")).trimmed();
    return m_clients.size() < MaximumClients
        && !origin.isEmpty() && !origin.contains(u',')
        && m_allowedOrigins.contains(origin)
        && RealtimePointSetHttpApi::hasSessionCookie(request)
        && RealtimePointSetHttpApi::parseQuery(request).has_value();
}

void RealtimePointSetWebSocketApi::accept(
    const transport::HttpRequest &request, transport::IWebSocketPeer *peer)
{
    if (!peer) return;
    if (!canAccept(request) || m_clients.contains(peer)) {
        peer->close();
        return;
    }
    const auto query = *RealtimePointSetHttpApi::parseQuery(request);
    auto client = std::make_shared<Client>();
    client->peer = peer;
    client->request = request;
    client->projectId = query.projectId;
    for (const auto &reference : query.points) {
        client->nodeIds.insert(reference.nodeId);
        client->pointIds[reference.nodeId].insert(reference.pointId);
    }
    m_clients.insert(peer, client);
    connect(peer, &transport::IWebSocketPeer::disconnected,
            this, [this, peer] { m_clients.remove(peer); });
    connect(peer, &QObject::destroyed,
            this, [this, peer] { m_clients.remove(peer); });
    connect(peer, &transport::IWebSocketPeer::textReceived,
            this, [peer](const QString &) { peer->close(); });
    refresh(client);
}

void RealtimePointSetWebSocketApi::invalidateScopes(QStringView projectId)
{
    const auto clients = m_clients.values();
    for (const auto &client : clients) {
        if (!projectId.isEmpty() && client->projectId != projectId) continue;
        ++client->generation;
        client->resync = true;
        client->pending = false;
        client->dirty = false;
        client->lastState.clear();
        client->request.headers.clear();
        if (client->peer) {
            auto *peer = client->peer.data();
            m_clients.remove(peer);
            peer->abort();
        }
    }
}

void RealtimePointSetWebSocketApi::sendResync(
    const std::shared_ptr<Client> &client, QStringView reason)
{
    if (!client->peer || client->resync) return;
    client->resync = true;
    ++m_resyncCount;
    emit client->peer->resyncRequired();
    const QByteArray message = envelope(u"ResyncRequired", reason.toString());
    // A congested peer may not have room for even the resync frame; never grow
    // the declared send queue to report its own overflow.
    if (client->peer->queuedBytes() + message.size() > MaximumQueuedBytes
        || !client->peer->sendText(message)) {
        client->peer->close();
        return;
    }
    QPointer<transport::IWebSocketPeer> peer = client->peer;
    QTimer::singleShot(1000, this, [peer] { if (peer) peer->close(); });
}

void RealtimePointSetWebSocketApi::refresh(const std::shared_ptr<Client> &client)
{
    if (!client->peer || client->resync) return;
    if (client->pending) { client->dirty = true; return; }
    client->pending = true;
    client->dirty = false;
    const auto generation = ++client->generation;
    std::weak_ptr<Client> weak = client;
    m_http.latestPoints(client->request).then(this,
        [this, weak, generation](transport::HttpResponse result) {
        const auto client = weak.lock();
        if (!client || !client->peer || !m_clients.contains(client->peer)
            || client->resync || client->generation != generation) return;
        client->pending = false;
        if (result.status == 503) {
            const auto code = QJsonDocument::fromJson(result.body).object()
                .value(QStringLiteral("code")).toString();
            sendResync(client, code == QStringLiteral("REALTIME_RESPONSE_LIMIT")
                ? u"responseLimit" : u"authUnavailable");
            if (client->peer) client->peer->abort();
            return;
        }
        if (result.status != 200) { client->lastState.clear(); client->peer->abort(); return; }
        if (client->peer->queuedBytes() > MaximumQueuedBytes - 1024) {
            sendResync(client, u"slowClient");
            return;
        }
        if (result.body == client->lastState) return;
        const auto output = envelope(u"PointStates",
            QJsonDocument::fromJson(result.body).object());
        if (client->peer->queuedBytes() + output.size() > MaximumQueuedBytes - 1024) {
            sendResync(client, u"slowClient");
            return;
        }
        bool sent = false;
        const auto enqueue = [&] {
            if (client->generation == generation && client->peer && !client->resync)
                sent = client->peer->sendText(output);
        };
        try { if (result.outboundGuard) result.outboundGuard(enqueue); else enqueue(); }
        catch (...) { sent = false; }
        if (!sent) { client->lastState.clear(); if (client->peer) client->peer->abort(); return; }
        client->lastState = std::move(result.body);
    });
}

void RealtimePointSetWebSocketApi::pointChanged(const QString &nodeId,
                                               const QString &projectId)
{
    const auto clients = m_clients.values();
    for (const auto &client : clients)
        if (client->projectId == projectId && client->nodeIds.contains(nodeId))
            client->dirty = true;
}

} // namespace powercommscada::app
