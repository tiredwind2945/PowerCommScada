#include "powercommscada/app/RealtimePointWebSocketApi.h"

#include "powercommscada/app/ForwardIngress.h"
#include "powercommscada/app/RealtimePointHttpApi.h"
#include "powercommscada/transport/IWebSocketPeer.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QUrlQuery>

namespace powercommscada::app {

struct RealtimePointWebSocketApi::Client
{
    QPointer<transport::IWebSocketPeer> peer;
    transport::HttpRequest request;
    QString nodeId;
    QString projectId;
    QString pointId;
    QByteArray lastState;
    bool pending = false;
    bool dirty = false;
    bool resync = false;
    quint64 generation = 0;
};

namespace {
QByteArray envelope(QStringView type, QJsonValue value = {})
{
    QJsonObject object{{QStringLiteral("schemaVersion"), 1},
                       {QStringLiteral("messageType"), type.toString()}};
    if (type == u"PointState") object.insert(QStringLiteral("state"), value);
    else object.insert(QStringLiteral("reason"), value);
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}
}

RealtimePointWebSocketApi::RealtimePointWebSocketApi(
    RealtimePointHttpApi &http, ForwardIngress &ingress, QObject *parent)
    : QObject(parent), m_http(http)
{
    connect(&ingress, &ForwardIngress::pointStateChanged,
            this, &RealtimePointWebSocketApi::pointChanged);
    connect(&ingress, &ForwardIngress::pointPartitionChanged,
            this, &RealtimePointWebSocketApi::pointChanged);
    connect(&ingress, &ForwardIngress::pointDisplayValuesChanged, this,
            [this](const realtime::PointPartitionBatch &batch) {
        const auto clients = m_clients.values();
        for (const auto &client : clients) {
            if (client->nodeId != batch.identity.nodeId || client->projectId != batch.identity.projectId)
                continue;
            for (const auto &update : batch.updates) {
                if (client->pointId != update.point.pointId) continue;
                refresh(client);
                break;
            }
        }
    });
    m_recheck.setInterval(10000);
    connect(&m_recheck, &QTimer::timeout, this, [this] {
        const auto clients = m_clients.values();
        for (const auto &client : clients) refresh(client);
    });
    m_recheck.start();
}

void RealtimePointWebSocketApi::accept(
    const transport::HttpRequest &request, transport::IWebSocketPeer *peer)
{
    if (!peer || m_clients.size() >= MaximumClients) {
        if (peer) peer->close();
        return;
    }
    auto client = std::make_shared<Client>();
    client->peer = peer;
    client->request = request;
    const auto fields = QUrlQuery(request.query).queryItems(QUrl::FullyDecoded);
    for (const auto &field : fields) {
        if (field.first == QStringLiteral("nodeId")) client->nodeId = field.second;
        if (field.first == QStringLiteral("projectId")) client->projectId = field.second;
        if (field.first == QStringLiteral("pointId")) client->pointId = field.second;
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

void RealtimePointWebSocketApi::invalidateScopes(QStringView projectId)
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

void RealtimePointWebSocketApi::sendResync(
    const std::shared_ptr<Client> &client, QStringView reason)
{
    if (!client->peer || client->resync) return;
    client->resync = true;
    client->lastState.clear();
    client->request.headers.clear();
    ++m_resyncCount;
    emit client->peer->resyncRequired();
    if (client->peer)
        client->peer->closeWithText(envelope(u"ResyncRequired", reason.toString()), MaximumQueuedBytes);
}

void RealtimePointWebSocketApi::refresh(const std::shared_ptr<Client> &client)
{
    if (!client->peer || client->resync) return;
    if (client->pending) { client->dirty = true; return; }
    client->pending = true;
    const auto generation = ++client->generation;
    std::weak_ptr<Client> weak = client;
    const auto viewChanged = std::make_shared<bool>(false);
    m_http.readPoint(client->request, viewChanged).then(this,
        [this, weak, generation, viewChanged](transport::HttpResponse result) {
        const auto client = weak.lock();
        if (!client || !client->peer || !m_clients.contains(client->peer)
            || client->resync || client->generation != generation) return;
        client->pending = false;
        if (result.status == 200
            && client->peer->queuedBytes() > MaximumQueuedBytes) {
            sendResync(client, u"slowClient");
            return;
        }
        QByteArray output;
        if (result.status == 200) {
            if (result.body != client->lastState) {
                output = envelope(u"PointState",
                    QJsonDocument::fromJson(result.body).object());
            }
        } else if (result.status == 404) {
            const QByteArray marker = QByteArrayLiteral("notFound");
            if (client->lastState != marker) {
                output = envelope(u"PointUnavailable", QStringLiteral("notFound"));
            }
        } else if (result.status == 503) {
            sendResync(client, u"authUnavailable");
            return;
        } else {
            client->lastState.clear(); client->peer->abort();
            return;
        }
        if (!output.isEmpty()) {
            if (client->peer->queuedBytes() + output.size()
                    > MaximumQueuedBytes) {
                sendResync(client, u"slowClient");
                return;
            }
            // A denied guard never invokes enqueue. A full queue can still
            // replace pending data with a non-sensitive terminal notice.
            std::optional<bool> sent;
            const auto enqueue = [&] {
                if (client->generation == generation && client->peer && !client->resync)
                    sent = client->peer->sendText(output);
            };
            try {
                if (!result.outboundGuard) enqueue();
                else if (!result.outboundGuard(enqueue)) sent.reset();
            } catch (...) { sent.reset(); }
            if (!sent && *viewChanged) {
                // Coalesce updates while waiting to read the replacement view.
                client->pending = true;
                QTimer::singleShot(100, this, [this, weak, generation] {
                    const auto client = weak.lock();
                    if (!client || !client->peer || m_clients.value(client->peer) != client
                        || client->resync || client->generation != generation) return;
                    client->pending = false;
                    client->dirty = false;
                    refresh(client);
                });
                return;
            }
            if (!sent) { client->lastState.clear(); if (client->peer) client->peer->abort(); return; }
            if (!*sent) { sendResync(client, u"slowClient"); return; }
            client->lastState = result.status == 200 ? std::move(result.body) : QByteArrayLiteral("notFound");
        }
        if (client->dirty) {
            client->dirty = false;
            refresh(client);
        }
    });
}

void RealtimePointWebSocketApi::pointChanged(
    const QString &nodeId, const QString &projectId)
{
    const auto clients = m_clients.values();
    for (const auto &client : clients)
        if (client->nodeId == nodeId && client->projectId == projectId)
            refresh(client);
}

}  // namespace powercommscada::app
