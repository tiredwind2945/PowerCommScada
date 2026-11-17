#include "powercommscada/app/LocalForwardRealtimeApi.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>
#include <QUrlQuery>

namespace powercommscada::app {
struct LocalForwardRealtimeApi::Client {
    QPointer<transport::IWebSocketPeer> peer;
    transport::HttpRequest request;
    QSet<QString> pointIds;
    QString epoch, lastUnavailable;
    quint64 after=0;
    bool pending=false;
};
namespace {
constexpr int MaximumClients=8;
constexpr qint64 MaximumQueuedBytes=512*1024;
bool parsePoints(const QString &query,QSet<QString> *ids) {
    const auto fields=QUrlQuery(query).queryItems(QUrl::FullyDecoded);
    if (fields.isEmpty() || fields.size()>256) return false;
    for (const auto &field : fields) {
        if (field.first!="pointId" || field.second.isEmpty() || field.second.size()>128 || ids->contains(field.second)) return false;
        ids->insert(field.second);
    }
    return true;
}
}
LocalForwardRealtimeApi::LocalForwardRealtimeApi(LocalForwardHttpApi &http,AuthenticationHttpPolicy policy,QObject *parent)
    : QObject(parent),m_http(http),m_policy(std::move(policy)) {
    m_timer.setInterval(100);
    connect(&m_timer,&QTimer::timeout,this,[this] {
        const auto clients=m_clients.values();
        if (!clients.isEmpty()) { m_nextClient%=clients.size(); refresh(clients[m_nextClient]); m_nextClient=(m_nextClient+1)%clients.size(); }
    });
    m_timer.start();
}
bool LocalForwardRealtimeApi::canAccept(const transport::HttpRequest &request) const {
    if (m_clients.size()>=MaximumClients || !session_http::originAllowed(request,m_policy) || !request.body.isEmpty()) return false;
    auto cookie=session_http::cookie(request,session_http::kSessionCookieName);
    const bool valid=cookie.state==session_http::CookieState::Found && session_http::canonicalToken(cookie.value);
    session_http::wipe(cookie.value); QSet<QString> points;
    return valid && parsePoints(request.query,&points);
}
void LocalForwardRealtimeApi::accept(const transport::HttpRequest &request,transport::IWebSocketPeer *peer) {
    if (!peer) return;
    if (!canAccept(request) || m_clients.contains(peer)) { peer->abort(); return; }
    auto client=std::make_shared<Client>(); client->peer=peer; client->request=request; client->request.method="GET";
    parsePoints(request.query,&client->pointIds); m_clients.insert(peer,client);
    connect(peer,&transport::IWebSocketPeer::disconnected,this,[this,peer]{m_clients.remove(peer);});
    connect(peer,&QObject::destroyed,this,[this,peer]{m_clients.remove(peer);});
    connect(peer,&transport::IWebSocketPeer::textReceived,this,[peer](const QString &){peer->abort();});
    refresh(client);
}
bool LocalForwardRealtimeApi::send(const std::shared_ptr<Client> &client,const QJsonObject &payload) {
    if (!client->peer) return false;
    const auto bytes=QJsonDocument(payload).toJson(QJsonDocument::Compact);
    if (bytes.size()>MaximumQueuedBytes || client->peer->queuedBytes()>MaximumQueuedBytes-bytes.size()
        || !client->peer->sendText(bytes)) { client->peer->abort(); return false; }
    return true;
}
void LocalForwardRealtimeApi::refresh(const std::shared_ptr<Client> &client) {
    if (!client->peer || client->pending) return;
    client->pending=true; auto request=client->request;
    const bool snapshot=client->epoch.isEmpty();
    if (!snapshot) {
        QUrlQuery query; query.addQueryItem("epoch",client->epoch); query.addQueryItem("after",QString::number(client->after));
        request.query=query.query(QUrl::FullyEncoded);
    }
    std::weak_ptr<Client> weak=client;
    m_http.handle(request,snapshot?LocalForwardHttpApi::Action::Points:LocalForwardHttpApi::Action::Changes)
        .then(this,[this,weak,snapshot](transport::HttpResponse response) {
        const auto client=weak.lock();
        if (!client || !client->peer || !m_clients.contains(client->peer)) return;
        client->pending=false;
        if (response.status==401 || response.status==403) { client->peer->abort(); return; }
        const auto body=QJsonDocument::fromJson(response.body).object();
        if (response.status!=200) {
            const auto code=body.value("code").toString("UNAVAILABLE");
            if (code=="WORKER_BUSY") return;
            if (code=="AUTH_UNAVAILABLE") { client->peer->abort(); return; }
            client->epoch.clear();
            if (client->lastUnavailable!=code) {
                client->lastUnavailable=code;
                send(client,{{"schemaVersion",1},{"type","unavailable"},{"code",code}});
            }
            return;
        }
        const auto epoch=body.value("streamEpoch").toString(); bool ok=false;
        const auto next=body.value("nextSequence").toString().toULongLong(&ok);
        if (epoch.isEmpty() || !ok || !next || !body.value("points").isArray()) { client->peer->abort(); return; }
        client->lastUnavailable.clear();
        if (snapshot) {
            client->epoch=epoch; client->after=next-1;
            send(client,{{"schemaVersion",1},{"type","snapshot"},{"generation",body.value("generation")},
                {"sha256",body.value("sha256")},{"streamEpoch",epoch},{"nextSequence",QString::number(next)},
                {"droppedEvents",body.value("droppedEvents")},{"points",body.value("points")}});
            return;
        }
        if (epoch!=client->epoch) { client->epoch.clear(); send(client,{{"schemaVersion",1},{"type","unavailable"},{"code","RESYNC_REQUIRED"}}); return; }
        QJsonArray selected;
        for (const auto &value : body.value("points").toArray()) {
            const auto event=value.toObject(); bool sequenceOk=false; const auto sequence=event.value("sequence").toString().toULongLong(&sequenceOk);
            if (!sequenceOk || sequence!=client->after+1) { client->peer->abort(); return; }
            client->after=sequence;
            if (client->pointIds.contains(event.value("id").toString())) selected.append(event);
        }
        if (!selected.isEmpty()) send(client,{{"schemaVersion",1},{"type","changes"},{"streamEpoch",epoch},
            {"afterSequence",QString::number(client->after)},{"droppedEvents",body.value("droppedEvents")},{"points",selected}});
    });
}
}
