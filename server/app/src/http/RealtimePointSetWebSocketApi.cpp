#include "powercommscada/app/RealtimePointSetWebSocketApi.h"

#include "powercommscada/app/ForwardIngress.h"
#include "powercommscada/app/RealtimePointSetHttpApi.h"
#include "powercommscada/transport/IWebSocketPeer.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QLoggingCategory>
#include <QPointer>

namespace powercommscada::app {

struct RealtimePointSetWebSocketApi::Client
{
    QPointer<transport::IWebSocketPeer> peer;
    transport::HttpRequest request;
    RealtimePointSetQuery query;
    qint64 eligibleAt = 0;
    qint64 dirtyAt = 0;
    qint64 receiveLagMillis = -1;
    QHash<QString, QHash<QString, qsizetype>> pointIds;
    QByteArray lastState;
    std::array<realtime::UtcInstant, RealtimePointSetHttpApi::MaximumPoints> lastReceived{};
    std::shared_ptr<RealtimePointSetHttpApi::ReadTiming> pending;
    qint64 nextSlowLog = 0;
    bool dirty = false;
    bool resync = false;
    quint64 generation = 0;
};

namespace {
Q_LOGGING_CATEGORY(pointSetTiming, "powercommscada.realtime.pointSetTiming", QtWarningMsg)
constexpr int RefreshInterval = 100;
constexpr int SlowLogInterval = 5000;
constexpr int MaximumSlowLogs = 4;

QByteArray pointStates(const QByteArray &body)
{
    // The shared reader has already produced a complete, size-checked JSON
    // object. Embed it verbatim so the socket and HTTP see identical states.
    auto output = QByteArrayLiteral(R"({"messageType":"PointStates","schemaVersion":1,"states":)");
    output.reserve(output.size() + body.size() + 1);
    output.append(body).append('}');
    return output;
}
} // namespace

RealtimePointSetWebSocketApi::RealtimePointSetWebSocketApi(
    RealtimePointSetHttpApi &http, ForwardIngress *ingress,
    QSet<QString> allowedOrigins, QObject *parent)
    : QObject(parent), m_http(http), m_allowedOrigins(std::move(allowedOrigins)),
      m_recheck(this), m_flush(this)
{
    m_clock.start();
    if (ingress) {
        connect(ingress, &ForwardIngress::pointPartitionChanged,
                this, &RealtimePointSetWebSocketApi::pointChanged);
        const auto dirtyPoints = [this](const realtime::PointPartitionBatch &batch) {
            for (const auto &client : std::as_const(m_clients)) {
                if (client->resync || client->query.projectId != batch.identity.projectId) continue;
                const auto &pending = client->pending;
                const bool awaiting = pending && pending->sessionMicros < 0;
                if (client->dirty && !awaiting) continue;
                const auto points = client->pointIds.constFind(batch.identity.nodeId);
                if (points == client->pointIds.cend()) continue;
                for (const auto &update : batch.updates) {
                    const auto slot = points->constFind(update.point.pointId);
                    if (slot == points->cend()) continue;
                    if (awaiting) {
                        pending->pendingPoints.set(*slot);
                        const auto now = m_clock.elapsed();
                        if (pending->pendingUpdates == 0) pending->firstPendingMillis = now;
                        ++pending->pendingUpdates;
                        pending->lastPendingMillis = now;
                        if (client->dirty) continue;
                    }
                    markDirty(client);
                    // This is the first triggering observation, not necessarily
                    // the latest state selected after authorization.
                    const auto &time = update.point.receivedTime;
                    const auto now = QDateTime::currentMSecsSinceEpoch();
                    if (time.seconds >= now / 1000 - 60 && time.seconds <= now / 1000) {
                        const auto lag = now - time.seconds * 1000 - time.nanos / 1000000;
                        if (lag >= 0) client->receiveLagMillis = lag;
                    }
                    if (!awaiting) break;
                }
            }
        };
        connect(ingress, &ForwardIngress::pointValuesChanged, this, dirtyPoints);
        connect(ingress, &ForwardIngress::pointDisplayValuesChanged, this, dirtyPoints);
        connect(ingress,&ForwardIngress::pointCoverageChanged,this,[this](const QString &node,const QString &project,const QSet<QString> &changed){
            for(const auto &client:std::as_const(m_clients)){
                if(client->dirty||client->query.projectId!=project)continue;
                const auto points=client->pointIds.constFind(node);if(points==client->pointIds.cend())continue;
                for (auto point = points->cbegin(); point != points->cend(); ++point) {
                    if (changed.contains(point.key())) { markDirty(client); break; }
                }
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
    m_flush.setObjectName(QStringLiteral("realtimePointSetFlush"));
    m_flush.setSingleShot(true);
    m_flush.setTimerType(Qt::PreciseTimer);
    connect(&m_flush, &QTimer::timeout, this, &RealtimePointSetWebSocketApi::flush);
}

void RealtimePointSetWebSocketApi::markDirty(const std::shared_ptr<Client> &client)
{
    if (client->resync || client->dirty) return;
    client->dirty = true;
    client->dirtyAt = m_clock.elapsed();
    client->receiveLagMillis = -1;
    schedule(*client);
}

void RealtimePointSetWebSocketApi::schedule(const Client &client)
{
    if (client.pending || client.resync || !client.dirty) return;
    // One timer across all subscriptions. Coalesce a synchronous burst in
    // the next event turn, and never postpone an earlier client's deadline.
    const int delay = int(qMax<qint64>(0, client.eligibleAt - m_clock.elapsed()));
    if (!m_flush.isActive() || m_flush.remainingTime() > delay) m_flush.start(delay);
}

void RealtimePointSetWebSocketApi::flush()
{
    const auto clients = m_clients.values();
    for (const auto &client : clients) {
        if (!client->dirty || client->pending || client->resync || !client->peer) continue;
        if (client->eligibleAt <= m_clock.elapsed()) refresh(client);
        else schedule(*client);
    }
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
    client->query = query;
    qsizetype slot = 0;
    for (const auto &reference : query.points)
        client->pointIds[reference.nodeId].insert(reference.pointId, slot++);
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
        if (!projectId.isEmpty() && client->query.projectId != projectId) continue;
        ++client->generation;
        client->resync = true;
        client->pending.reset();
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
    client->lastState.clear();
    client->request.headers.clear();
    ++m_resyncCount;
    emit client->peer->resyncRequired();
    if (client->peer)
        client->peer->closeWithText(QJsonDocument(QJsonObject{
            {"messageType", "ResyncRequired"}, {"schemaVersion", 1}, {"reason", reason.toString()}
        }).toJson(QJsonDocument::Compact), MaximumQueuedBytes);
}

void RealtimePointSetWebSocketApi::refresh(const std::shared_ptr<Client> &client)
{
    if (!client->peer || client->resync) return;
    if (client->pending) { markDirty(client); return; }
    const auto now = m_clock.elapsed();
    const auto waitMillis = client->dirty ? now - client->dirtyAt : 0;
    const auto receiveLag = client->dirty ? client->receiveLagMillis : -1;
    const bool recheck = client->generation != 0 && !client->dirty;
    const auto priorDeadline = client->eligibleAt;
    client->eligibleAt = now + RefreshInterval;
    client->dirty = false;
    const auto generation = ++client->generation;
    std::weak_ptr<Client> weak = client;
    auto timing = std::make_shared<RealtimePointSetHttpApi::ReadTiming>();
    client->pending = timing;
    timing->elapsed.start();
    m_http.readPoints(client->request, client->query, RealtimePointSetHttpApi::ReadContext::PointSet,
                      {}, timing).then(this,
        [this, weak, generation, timing, waitMillis, receiveLag, recheck, priorDeadline](transport::HttpResponse result) {
        const auto client = weak.lock();
        if (!client || !client->peer || m_clients.value(client->peer) != client
            || client->resync || client->generation != generation) return;
        client->pending.reset();
        if (result.status == 503) {
            const auto code = QJsonDocument::fromJson(result.body).object()
                .value(QStringLiteral("code")).toString();
            sendResync(client, code == QStringLiteral("REALTIME_RESPONSE_LIMIT")
                ? u"responseLimit" : u"authUnavailable");
            return;
        }
        if (result.status != 200) { client->lastState.clear(); client->peer->abort(); return; }
        if (client->peer->queuedBytes() > MaximumQueuedBytes - 1024) {
            sendResync(client, u"slowClient");
            return;
        }
        // A periodic authorization check often sees only an unrelated
        // advance of the partition cursor. It must not consume the next
        // refresh slot of this subscription. Keep the existing deadline
        // for continuous changes and the follow-up read for a pending burst.
        const auto scheduleNext = [&](bool advanced) {
            if (recheck && !advanced) client->eligibleAt = priorDeadline;
            schedule(*client);
        };
        if (result.body == client->lastState) {
            scheduleNext(false);
            return;
        }
        const auto ready = timing->elapsed.nsecsElapsed() / 1000;
        const auto output = pointStates(result.body);
        if (client->peer->queuedBytes() + output.size() > MaximumQueuedBytes - 1024) {
            sendResync(client, u"slowClient");
            return;
        }
        std::optional<bool> sent;
        const auto enqueue = [&] {
            if (client->generation == generation && client->peer && !client->resync)
                sent = client->peer->sendText(output);
        };
        try {
            if (!result.outboundGuard) enqueue();
            else if (!result.outboundGuard(enqueue)) sent.reset();
        } catch (...) { sent.reset(); }
        if (!sent && timing->viewChanged) {
            markDirty(client);
            schedule(*client);
            return;
        }
        if (!sent) { client->lastState.clear(); if (client->peer) client->peer->abort(); return; }
        if (!*sent) { sendResync(client, u"slowClient"); return; }
        client->lastState = std::move(result.body);
        const auto total = timing->elapsed.nsecsElapsed() / 1000;
        // The triggering update can be older than the snapshot eventually
        // selected. Measure actual current samples only after guarded enqueue.
        // Skip the first observation in each slot and ignore clock outliers.
        const auto wallNow = QDateTime::currentMSecsSinceEpoch();
        bool advanced = false;
        int newSamples = 0;
        qint64 maxSampleAgeMillis = 0;
        for (qsizetype i = 0; i < client->query.points.size(); ++i) {
            const auto &received = timing->received[i];
            auto &previous = client->lastReceived[i];
            if (received.seconds <= 0 || received.nanos >= 1000000000
                || received.seconds > wallNow / 1000
                || received.seconds < previous.seconds
                || (received.seconds == previous.seconds && received.nanos <= previous.nanos)) continue;
            const auto age = wallNow - received.seconds * 1000 - received.nanos / 1000000;
            if (age < 0) continue;
            advanced = true;
            if (previous.seconds && age <= 60000) {
                ++newSamples;
                maxSampleAgeMillis = qMax(maxSampleAgeMillis, age);
            }
            previous = received;
        }
        scheduleNext(advanced);
        const bool slow = total + waitMillis * 1000 >= 500000 || maxSampleAgeMillis >= 500;
        const auto sentAt = m_clock.elapsed();
        if (slow && sentAt >= m_slowLogWindowEnd) {
            m_slowLogWindowEnd = sentAt + SlowLogInterval;
            m_slowLogs = 0;
        }
        // One long identity operation may delay several clients simultaneously.
        // Keep distinct samples while also bounding rapid reconnects.
        const bool warn = slow && sentAt >= client->nextSlowLog && m_slowLogs < MaximumSlowLogs;
        if (warn || pointSetTiming().isDebugEnabled()) {
            QJsonObject sample{{"schemaVersion", 1}, {"waitMillis", waitMillis},
                {"newSamples", newSamples}, {"maxSampleAgeMillis", maxSampleAgeMillis},
                {"recheck", int(recheck)},
                {"sessionMicros", timing->sessionMicros}, {"scopeMicros", timing->scopeMicros},
                {"snapshotMicros", ready - timing->sessionMicros - timing->scopeMicros},
                {"enqueueMicros", total - ready}, {"totalMicros", total}};
            const auto queue = timing->sessionQueueMicros;
            const auto backend = timing->sessionBackendMicros;
            if (queue >= 0 && backend >= 0 && backend <= timing->sessionMicros - queue) {
                sample["sessionQueueMicros"] = queue;
                sample["sessionBackendMicros"] = backend;
                // Includes request construction and returning to the app event loop.
                sample["sessionDispatchMicros"] = timing->sessionMicros - queue - backend;
            }
            if (receiveLag >= 0) sample["receiveToDirtyMillis"] = receiveLag;
            if (slow) {
                sample["at_ms"] = wallNow;
                sample["pendingUpdates"] = timing->pendingUpdates;
                sample["pendingPoints"] = qint64(timing->pendingPoints.count());
                sample["pendingSpanMillis"] = timing->lastPendingMillis - timing->firstPendingMillis;
            }
            const auto json = QJsonDocument(sample).toJson(QJsonDocument::Compact);
            if (warn) {
                ++m_slowLogs;
                client->nextSlowLog = sentAt + SlowLogInterval;
                qCWarning(pointSetTiming).noquote() << "POINT_SET_TIMING" << json;
            } else {
                qCDebug(pointSetTiming).noquote() << "POINT_SET_TIMING" << json;
            }
        }
    });
}

void RealtimePointSetWebSocketApi::pointChanged(const QString &nodeId,
                                               const QString &projectId)
{
    const auto clients = m_clients.values();
    for (const auto &client : clients)
        if (client->query.projectId == projectId && client->pointIds.contains(nodeId))
            markDirty(client);
}

} // namespace powercommscada::app
