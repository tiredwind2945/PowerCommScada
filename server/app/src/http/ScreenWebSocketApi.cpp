#include "powercommscada/app/ScreenWebSocketApi.h"
#include "powercommscada/app/ScreenHttpApi.h"
#include "powercommscada/transport/IWebSocketPeer.h"
#include <QJsonDocument>
#include <QJsonArray>
#include <QPointer>
#include <QUrlQuery>
#include <QElapsedTimer>
namespace powercommscada::app {
namespace {
QMap<QString,QString> fields(const transport::HttpRequest &r){
    QMap<QString,QString> f;if(r.method!="GET"||!r.body.isEmpty()||r.query.size()>1024)return {};
    for(const auto &entry:QUrlQuery(r.query).queryItems(QUrl::FullyDecoded)){
        if(f.contains(entry.first)||!QStringList{"projectId","screenId","revisionId","rowVersion","deviceKey"}.contains(entry.first))return {};
        if(entry.first=="rowVersion"){bool ok=false;const auto n=entry.second.toULongLong(&ok);if(!ok||!n||entry.second!=QString::number(n))return {};}
        else if(!screens::isScreenIdentifier(entry.second))return {};
        f.insert(entry.first,entry.second);
    }
    for(const auto &key:{"projectId","screenId","revisionId","rowVersion"})if(!f.contains(key))return {};
    return f;
}
}
struct ScreenWebSocketApi::Client {
    QPointer<transport::IWebSocketPeer> peer;
    transport::HttpRequest request;
    QMap<QString,QString> fields;
    RealtimePointSetQuery query;
    QMap<QString,QJsonObject> previous;
    QElapsedTimer verified, emitted;
    bool pending=false, loaded=false, initial=true;
    bool requiresEquipmentRead = true;
    quint64 sequence=0;
};
ScreenWebSocketApi::ScreenWebSocketApi(ScreenHttpApi &s,RealtimePointSetHttpApi &p,QSet<QString> origins,QObject *parent)
    :QObject(parent),m_screens(s),m_points(p),m_origins(std::move(origins)){
    m_timer.setInterval(200);connect(&m_timer,&QTimer::timeout,this,[this]{for(const auto &c:m_clients.values())tick(c);});m_timer.start();
}
bool ScreenWebSocketApi::canAccept(const transport::HttpRequest &r)const{
    return m_clients.size()<64&&m_origins.contains(r.headers.value("origin"))&&RealtimePointSetHttpApi::hasSessionCookie(r)&&!fields(r).isEmpty();
}
void ScreenWebSocketApi::accept(const transport::HttpRequest &r,transport::IWebSocketPeer *peer){
    if(!peer)return;if(!canAccept(r)||m_clients.contains(peer)){peer->close();return;}
    auto c=std::make_shared<Client>();c->peer=peer;c->request=r;c->fields=fields(r);c->query.projectId=c->fields["projectId"];m_clients.insert(peer,c);
    connect(peer,&transport::IWebSocketPeer::disconnected,this,[this,peer]{m_clients.remove(peer);});
    connect(peer,&QObject::destroyed,this,[this,peer]{m_clients.remove(peer);});
    connect(peer,&transport::IWebSocketPeer::textReceived,this,[this,c](const QString &){close(c);});tick(c);
}
void ScreenWebSocketApi::close(const std::shared_ptr<Client> &c){
    if(!c->peer)return;auto peer=c->peer;m_clients.remove(peer);c->previous.clear();c->request.headers.clear();peer->abort();
}
void ScreenWebSocketApi::invalidateScopes(QStringView p){for(const auto &c:m_clients.values())if(p.isEmpty()||c->query.projectId==p)close(c);}
void ScreenWebSocketApi::tick(const std::shared_ptr<Client> &c){
    if(!c->peer||!m_clients.contains(c->peer)||c->pending)return;
    if(c->peer->queuedBytes()>1024*1024-512*1024){close(c);return;}
    if(!c->loaded||c->verified.elapsed()>=10000){
        auto request=c->request;request.path="/api/v1/screens/published";QUrlQuery q;q.addQueryItem("projectId",c->fields["projectId"]);q.addQueryItem("screenId",c->fields["screenId"]);request.query=q.toString(QUrl::FullyEncoded);
        c->pending=true;m_screens.published(request).then(this,[this,c](transport::HttpResponse response){
            if(!c->peer||!m_clients.contains(c->peer))return;c->pending=false;
            const auto body=QJsonDocument::fromJson(response.body).object();
            if(response.status!=200||body["revisionId"]!=c->fields["revisionId"]||body["rowVersion"]!=c->fields["rowVersion"]){close(c);return;}
            const auto scene=body["scene"].toObject();
            if (scene["projectId"] != c->query.projectId || scene["screenId"] != c->fields["screenId"]) {
                close(c); return;
            }
            const bool collector = scene.contains("collector");
            const auto device = c->fields.value("deviceKey");
            if (!device.isEmpty()) {
                bool found = false;
                for (const auto &value : scene["collector"].toObject()["devices"].toArray())
                    found |= value.toObject()["key"] == device;
                if (!found) { close(c); return; }
            }
            c->requiresEquipmentRead = collector || ScreenHttpApi::requiresEquipmentRead(scene);
            c->query.expectedRevision = c->fields["revisionId"];
            c->query.points.clear();
            const auto visible = collector ? screens::collectorRuntimeScene(scene, device) : scene;
            for (const auto &ref : screens::screenPointReferences(visible))
                c->query.points.append({ref.nodeId, ref.pointId});
            const auto limit = device.isEmpty() ? screens::MaximumOrdinaryScreenPoints : 288;
            if (c->query.points.size() > limit) { close(c); return; }
            c->loaded=true;c->verified.start();tick(c);
        });return;
    }
    c->pending=true;m_points.latestScreenPoints(c->request,c->query,c->requiresEquipmentRead).then(this,[this,c](transport::HttpResponse response){
        if(!c->peer||!m_clients.contains(c->peer))return;c->pending=false;
        if(response.status!=200){close(c);return;}
        const auto body=QJsonDocument::fromJson(response.body).object();QJsonArray changed;QMap<QString,QJsonObject> next;
        for(const auto &v:body["points"].toArray()){
            auto item=v.toObject();auto state=item["state"].toObject();
            state.remove("nextSequence");state.remove("snapshotSequence");if(!state.isEmpty())item["state"]=state;
            if(!state.isEmpty()&&state["configRevision"]!=c->fields["revisionId"]){close(c);return;}
            const auto key=item["nodeId"].toString()+u'\n'+item["pointId"].toString();next.insert(key,item);
            if(c->initial||c->previous.value(key)!=item)changed.append(item);
        }
        if(!c->initial&&changed.isEmpty()&&c->emitted.isValid()&&c->emitted.elapsed()<1000)return;
        QJsonObject message{{"schemaVersion",1},{"messageType",c->initial?"ScreenSnapshot":"ScreenDelta"},{"sequence",QString::number(c->sequence+1)},
            {"projectId",c->fields["projectId"]},{"screenId",c->fields["screenId"]},{"revisionId",c->fields["revisionId"]},{"rowVersion",c->fields["rowVersion"]},{"deviceKey",c->fields.value("deviceKey")},{"points",changed}};
        const auto bytes=QJsonDocument(message).toJson(QJsonDocument::Compact);
        if(bytes.size()>512*1024||c->peer->queuedBytes()+bytes.size()>1024*1024){close(c);return;}
        bool sent=false;const auto enqueue=[&]{if(c->peer&&m_clients.contains(c->peer))sent=c->peer->sendText(bytes);};
        try{if(response.outboundGuard)response.outboundGuard(enqueue);else enqueue();}catch(...){sent=false;}
        if(!sent){close(c);return;}++c->sequence;c->previous=std::move(next);c->initial=false;c->emitted.restart();
    });
}
}
