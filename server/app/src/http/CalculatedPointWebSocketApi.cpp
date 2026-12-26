#include "powercommscada/app/CalculatedPointWebSocketApi.h"
#include "powercommscada/app/RealtimePointSetHttpApi.h"
#include <QJsonDocument>
#include <QJsonArray>
#include <QUrlQuery>
namespace powercommscada::app {
namespace {
std::optional<QPair<QString,QString>> query(const transport::HttpRequest &r){
    if(!r.body.isEmpty()||r.query.size()>180)return {};QUrlQuery q(r.query);const auto fields=q.queryItems(QUrl::FullyDecoded);
    if(fields.size()!=2)return {};QString project,point;
    for(const auto &field:fields){if(!project::isCalculationIdentifier(field.second))return {};
        if(field.first==u"projectId"&&project.isEmpty())project=field.second;
        else if(field.first==u"pointId"&&point.isEmpty())point=field.second;else return {};}
    if(project.isEmpty()||point.isEmpty())return {};return QPair<QString,QString>{project,point};
}
std::optional<QPair<QString,QStringList>> setQuery(const transport::HttpRequest &r){
    if(!r.body.isEmpty()||r.query.size()>16384)return {};
    const auto fields=QUrlQuery(r.query).queryItems(QUrl::FullyDecoded);if(fields.size()!=2)return {};
    QString project,encoded;bool hasProject=false,hasPoints=false;
    for(const auto &field:fields){
        if(field.first==u"projectId"&&!hasProject){project=field.second;hasProject=true;}
        else if(field.first==u"pointIds"&&!hasPoints){encoded=field.second;hasPoints=true;}else return {};
    }
    if(!hasProject||!hasPoints||!project::isCalculationIdentifier(project))return {};
    QJsonParseError error;const auto document=QJsonDocument::fromJson(encoded.toUtf8(),&error);
    if(error.error!=QJsonParseError::NoError||!document.isArray())return {};
    const auto array=document.array();if(array.isEmpty()||array.size()>100)return {};
    QStringList points;QSet<QString> unique;
    for(const auto &value:array){if(!value.isString()||!project::isCalculationIdentifier(value.toString())||unique.contains(value.toString()))return {};points.append(value.toString());unique.insert(value.toString());}
    return QPair<QString,QStringList>{project,points};
}
}
CalculatedPointWebSocketApi::CalculatedPointWebSocketApi(CalculationHttpApi &http,CalculationRuntime &runtime,QSet<QString> origins,QObject *parent)
    :QObject(parent),m_http(http),m_origins(std::move(origins)) {
    connect(&runtime,&CalculationRuntime::changed,this,[this](const QString &project,const QString &point){
        for(const auto &client:m_clients)if(client->project==project&&(client->point==point||client->pointSet.contains(point)))client->dirty=true;});
    m_flush.setInterval(100);connect(&m_flush,&QTimer::timeout,this,[this]{for(const auto &client:m_clients.values())if(client->dirty&&!client->pending)refresh(client);});m_flush.start();
    m_recheck.setInterval(2000);connect(&m_recheck,&QTimer::timeout,this,[this]{for(const auto &client:m_clients.values())refresh(client);});m_recheck.start();
}
bool CalculatedPointWebSocketApi::canAcceptSet(const transport::HttpRequest &r) const {
    const auto origin=r.headers.value("origin").trimmed();return m_clients.size()<MaximumClients&&!origin.isEmpty()
        &&!origin.contains(',')&&m_origins.contains(origin)&&RealtimePointSetHttpApi::hasSessionCookie(r)&&setQuery(r).has_value();
}
void CalculatedPointWebSocketApi::acceptSet(const transport::HttpRequest &r,transport::IWebSocketPeer *peer){
    if(!peer)return;if(!canAcceptSet(r)||m_clients.contains(peer)){peer->close();return;}
    const auto scope=*setQuery(r);auto client=std::make_shared<Client>();client->peer=peer;client->request=r;client->project=scope.first;client->points=scope.second;
    for(const auto &point:client->points)client->pointSet.insert(point);m_clients.insert(peer,client);
    connect(peer,&transport::IWebSocketPeer::disconnected,this,[this,peer]{m_clients.remove(peer);});
    connect(peer,&QObject::destroyed,this,[this,peer]{m_clients.remove(peer);});
    connect(peer,&transport::IWebSocketPeer::textReceived,this,[peer](const QString &){peer->abort();});refresh(client);
}
bool CalculatedPointWebSocketApi::canAccept(const transport::HttpRequest &r) const {
    const auto origin=r.headers.value("origin").trimmed();return m_clients.size()<MaximumClients&&!origin.isEmpty()
        &&!origin.contains(',')&&m_origins.contains(origin)&&RealtimePointSetHttpApi::hasSessionCookie(r)&&query(r).has_value();
}
void CalculatedPointWebSocketApi::accept(const transport::HttpRequest &r,transport::IWebSocketPeer *peer){
    if(!peer)return;if(!canAccept(r)||m_clients.contains(peer)){peer->close();return;}
    const auto scope=*query(r);auto client=std::make_shared<Client>();client->peer=peer;client->request=r;client->project=scope.first;client->point=scope.second;m_clients.insert(peer,client);
    connect(peer,&transport::IWebSocketPeer::disconnected,this,[this,peer]{m_clients.remove(peer);});
    connect(peer,&QObject::destroyed,this,[this,peer]{m_clients.remove(peer);});
    connect(peer,&transport::IWebSocketPeer::textReceived,this,[peer](const QString &){peer->abort();});refresh(client);
}
void CalculatedPointWebSocketApi::invalidateScopes(QStringView project){for(const auto &client:m_clients.values())if(project.isEmpty()||project==client->project){
    ++client->generation;client->request.headers.clear();client->prior.clear();if(client->peer){auto *peer=client->peer.data();m_clients.remove(peer);peer->abort();}}}
void CalculatedPointWebSocketApi::refresh(const std::shared_ptr<Client> &client){
    if(!client->peer||client->resync||!m_clients.contains(client->peer))return;if(client->pending){client->dirty=true;return;}
    client->dirty=false;client->pending=true;const auto generation=++client->generation;std::weak_ptr<Client> weak=client;
    auto response=client->points.isEmpty()?m_http.latest(client->request):m_http.latestSet(client->request,client->project,client->points);
    response.then(this,[this,weak,generation](transport::HttpResponse result){
        const auto client=weak.lock();if(!client||!client->peer||!m_clients.contains(client->peer)||client->generation!=generation)return;client->pending=false;
        if(result.status!=200){client->prior.clear();client->peer->abort();return;}
        if(result.body==client->prior)return;
        const auto message=client->points.isEmpty()
            ? QJsonDocument(QJsonObject{{"schemaVersion",1},{"messageType","CalculatedPoint"},{"point",QJsonDocument::fromJson(result.body).object()}}).toJson(QJsonDocument::Compact)
            : QJsonDocument(QJsonObject{{"schemaVersion",1},{"messageType","CalculatedPoints"},{"states",QJsonDocument::fromJson(result.body).object()}}).toJson(QJsonDocument::Compact);
        const auto resync = [&] {
            if (!client->peer || client->resync) return;
            client->resync = true;
            client->prior.clear();
            client->request.headers.clear();
            emit client->peer->resyncRequired();
            if (client->peer) client->peer->closeWithText(
                QByteArrayLiteral("{\"schemaVersion\":1,\"messageType\":\"ResyncRequired\",\"reason\":\"slowClient\"}"),
                MaximumQueuedBytes);
        };
        if (client->peer->queuedBytes() + message.size() > MaximumQueuedBytes) { resync(); return; }
        std::optional<bool> sent;
        const auto enqueue = [&] {
            if (client->peer && m_clients.contains(client->peer) && client->generation == generation)
                sent = client->peer->sendText(message);
        };
        try {
            if (!result.outboundGuard) enqueue();
            else if (!result.outboundGuard(enqueue)) sent.reset();
        } catch (...) { sent.reset(); }
        if (!sent) { client->prior.clear(); if (client->peer) client->peer->abort(); return; }
        if (!*sent) { resync(); return; }
        client->prior = result.body;
    });
}
}
