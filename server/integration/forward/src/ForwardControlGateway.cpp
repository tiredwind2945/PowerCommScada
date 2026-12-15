#include "powercommscada/integration/forward/ForwardControlGateway.h"

#include <QJsonDocument>
#include <QUuid>
#include <limits>
#include <utility>

namespace powercommscada::integration::forward_ {
using control::ControlAction;
using control::ControlParameter;
using control::ControlParameterType;
using control::ControlStatus;
using Decision=ForwardControlSession::Decision;
using transport::QtTlsFrameConnection;

namespace {
constexpr qsizetype GatewayFrameLimit=2048;
bool samePeer(const ForwardControlPeer &a,const ForwardControlPeer &b){
    return a.upstreamId==b.upstreamId&&a.actor.actorId==b.actor.actorId
        &&a.actor.sessionId==b.actor.sessionId&&a.actor.authzVersion==b.actor.authzVersion
        &&a.actor.system==b.actor.system;
}
bool scoped(QStringView project,const QVector<ForwardControlRoute> &routes){
    if(!control::isControlIdentifier(project)||routes.isEmpty()||routes.size()>256)return false;
    for(const auto &route:routes)if(route.projectId!=project)return false;
    return true;
}
}
ForwardControlGateway::ForwardControlGateway(QString project,QVector<ForwardControlRoute> routes,
    control::ControlService &service,control::IControlRepository &repository,CredentialLookup lookup,bool enabled)
    : m_project(std::move(project)),m_lookup(std::move(lookup)),m_enabled(enabled&&scoped(m_project,routes)),
      m_admission(service,std::move(routes),[this](QStringView handle){return peer(handle);},m_enabled),
      m_session(m_admission,service,repository)
{
    connect(&m_listener,&transport::QtTlsFrameServer::peerConnected,this,&ForwardControlGateway::connected);
    m_timer.setInterval(100);
    connect(&m_timer,&QTimer::timeout,this,[this]{
        const auto handles=m_clients.keys();
        for(const auto &handle:handles){
            const auto client=m_clients.value(handle);
            if(!peer(handle)||(!client.operation.isEmpty()&&client.deadline.hasExpired()))
                client.connection->close();
        }
    });
}
ForwardControlGateway::~ForwardControlGateway(){close();}

bool ForwardControlGateway::listen(const QSslConfiguration &config,quint16 port){
    if(!m_enabled||!m_lookup||!m_listener.listen(QHostAddress::LocalHost,port,config))return false;
    m_timer.start();
    return true;
}
quint16 ForwardControlGateway::serverPort() const{return m_listener.serverPort();}
void ForwardControlGateway::close(){
    m_timer.stop();
    m_listener.close();
}
std::optional<TrustedControlGateway> ForwardControlGateway::credential(QByteArrayView fingerprint) const{
    if(!m_enabled||!m_lookup||fingerprint.size()!=64)return {};
    try{
        auto c=m_lookup(fingerprint);
        if(c&&c->projectId==m_project&&control::isControlIdentifier(c->peer.upstreamId)
            &&control::isControlIdentifier(c->peer.actor.actorId)&&!c->peer.actor.system
            &&!c->peer.actor.sessionId.isEmpty()&&c->peer.actor.authzVersion)return c;
    }catch(...){}
    return {};
}
std::optional<ForwardControlPeer> ForwardControlGateway::peer(QStringView handle) const{
    const auto client=m_clients.constFind(handle.toString());
    if(client==m_clients.cend())return {};
    const auto current=credential(client->connection->peerCertificateSha256());
    if(!current||!samePeer(current->peer,client->identity.peer))return {};
    return current->peer;
}
void ForwardControlGateway::connected(QtTlsFrameConnection *connection){
    const auto identity=credential(connection->peerCertificateSha256());
    if(!identity){connection->close();return;}
    // One live authenticated transport per exact gateway identity. A new
    // transport never inherits a previous selection or execution token.
    for(const auto &client:m_clients)
        if(client.identity.peer.upstreamId==identity->peer.upstreamId){connection->close();return;}
    const auto handle=QUuid::createUuid().toString(QUuid::WithoutBraces);
    m_clients.insert(handle,Client{connection,*identity});
    connection->setReceiveLimit(GatewayFrameLimit);
    connection->setSendQueueLimit(16*1024);
    connect(connection,&QtTlsFrameConnection::disconnected,this,[this,handle]{forget(handle);});
    connect(connection,&QtTlsFrameConnection::frameReceived,this,[this,handle](const QByteArray &p){receive(handle,p);});
}
void ForwardControlGateway::forget(const QString &handle){
    // Invalidate admission before notifying the coordinator, so no closing
    // transport can start another operation through a current credential.
    m_clients.remove(handle);
    m_session.abandon(handle,QDateTime::currentDateTimeUtc());
}
bool ForwardControlGateway::reply(const Client &client,QStringView op,QStringView stage,QStringView result){
    const QJsonObject envelope{{"schemaVersion",1},{"sequence",QString::number(client.lastSequence)},
        {"operation",op.toString()},{"stage",stage.toString()},{"result",result.toString()}};
    return client.connection->send(QJsonDocument(envelope).toJson(QJsonDocument::Compact));
}
void ForwardControlGateway::receive(const QString &handle,const QByteArray &payload){
    auto it=m_clients.find(handle);
    if(it==m_clients.end())return;
    const auto command=QJsonDocument::fromJson(payload).object();
    const auto sequenceText=command["sequence"].toString();
    bool sequenceOkay=false;
    const auto sequence=sequenceText.toUInt(&sequenceOkay);
    const auto op=command["operation"].toString(),stage=command["stage"].toString(),
        point=command["point"].toString(),value=command["value"].toString();
    const auto actionName=command["action"].toString();
    auto action=ControlAction::Open;
    const bool validAction=control::parseControlAction(actionName,&action)
        &&(action==ControlAction::Open||action==ControlAction::Close||action==ControlAction::Setpoint);
    const bool setpoint=action==ControlAction::Setpoint;
    if(!peer(handle)||command.size()!=7||command["schemaVersion"]!=1||!command["value"].isString()
        ||!validAction||!control::isControlIdentifier(op)||!control::isControlIdentifier(point)
        ||(setpoint?(value.isEmpty()||value.size()>64):!value.isEmpty())
        ||!sequenceOkay||QString::number(sequence)!=sequenceText
        ||it->lastSequence==std::numeric_limits<quint32>::max()||sequence!=it->lastSequence+1
        ||it->awaiting||(stage!="select"&&stage!="execute"&&stage!="cancel")
        ||(!it->operation.isEmpty()&&it->deadline.hasExpired())){
        it->connection->close();return;
    }
    it->lastSequence=sequence;
    const auto parameter=setpoint?ControlParameter{ControlParameterType::Decimal,value}:ControlParameter{};
    const auto now=QDateTime::currentDateTimeUtc();
    auto decision=Decision::Rejected;
    if(stage=="select"&&it->operation.isEmpty()){
        decision=m_session.select(handle,point,action,now.addSecs(25),now,parameter,op);
        if(decision==Decision::Accepted){it->operation=op;it->deadline=QDeadlineTimer(25000);}
    }else if(stage!="select"&&it->operation==op){
        decision=stage=="execute"?m_session.execute(handle,point,action,now,parameter)
                                 :m_session.cancel(handle,point,action,now,parameter);
        if(decision==Decision::Pending)it->awaiting=true;
        if(decision==Decision::Accepted||decision==Decision::Rejected){
            m_session.abandon(handle,now);
            it->operation.clear();
        }
    }
    if(decision==Decision::NoReply){it->connection->close();return;}
    const auto current=*it;
    if(!reply(current,op,stage,decision==Decision::Accepted?u"accepted":decision==Decision::Pending?u"pending":u"rejected"))
        current.connection->close();
}
Decision ForwardControlGateway::deliverReceipt(QStringView project,QStringView command,quint64 generation,
    ControlStatus status){
    if(project!=m_project)return Decision::NoReply;
    const auto now=QDateTime::currentDateTimeUtc();
    const auto handles=m_clients.keys();
    for(const auto &handle:handles){
        const auto client=m_clients.value(handle);
        if(!client.awaiting)continue;
        const auto decision=m_session.receipt(handle,project,command,generation,status,now);
        if(decision!=Decision::Accepted&&decision!=Decision::Rejected)continue;
        if(!peer(handle)||client.deadline.hasExpired()||!reply(client,client.operation,u"execute",
            decision==Decision::Accepted?u"protocol-accepted":u"rejected")){
            client.connection->close();
            return Decision::NoReply;
        }
        auto &current=m_clients[handle];
        current.awaiting=false;current.operation.clear();
        return decision;
    }
    return Decision::NoReply;
}
}
