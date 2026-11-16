#include "managedscadatlsclient.h"
#include <powercomm/forwardwire/ProtocolEvents.h>
#include <QJsonDocument>
namespace PowerCommForwarder::Scada {
namespace P=PowerComm::ForwardWire::ProtocolEvents;
void ManagedScadaTlsClient::startProtocolEvents(){
    auto queue=m_configService?m_configService->protocolQueue():nullptr;
    if(!queue||!m_welcome||!m_welcome->negotiatedCapabilities.contains(P::Capability))return;
    m_protocolTimer.setInterval(250);
    connect(&m_protocolTimer,&QTimer::timeout,this,&ManagedScadaTlsClient::pumpProtocolEvents,Qt::UniqueConnection);
    connect(queue,&DurableProtocolQueue::pageReady,this,[this](const QJsonArray &events,const QString &id){
        if(!m_protocolPagePending||id!=m_protocolPageId)return;m_protocolPagePending=false;
        if(!m_active||!m_welcome||dataSuspendedByActivation()||events.isEmpty())return;
        QJsonObject batch{{"protocolVersion","1"},{"schemaVersion",1},{"messageType","ProtocolEventBatch"},
            {"projectId",m_configService->activeProjectId()},{"nodeId",m_welcome->nodeId},{"instanceId",m_welcome->instanceId},{"sessionEpoch",QString::number(m_welcome->sessionEpoch)},{"events",events}};
        auto bounded=events;const auto maximum=qMin(P::MaximumBatchBytes,m_welcome->maxBatchBytes-4);
        while(!bounded.isEmpty()&&P::bytes(batch).size()>maximum){bounded.removeLast();batch["events"]=bounded;}
        if(!P::batch(batch)){m_protocolTimer.stop();return;}
        if(m_socket.bytesToWrite()>(64 * 1024 * 1024)/4)return;
        m_protocolBatch=batch;m_protocolDeadline.start();
        if(!send(P::bytes(batch)))closeWithReason("PROTOCOL_EVENT_SEND_FAILED");
    });
    connect(queue,&DurableProtocolQueue::acknowledged,this,[this](bool ok,const QString &id){
        if(!m_protocolAckPending||id!=m_protocolAckId)return;m_protocolAckPending=false;m_protocolBatch={};m_protocolDeadline.invalidate();
        if(!ok)m_protocolTimer.stop();
    });
    m_protocolTimer.start();
}
void ManagedScadaTlsClient::pumpProtocolEvents(){
    if(!m_active||!m_welcome||!m_configService||dataSuspendedByActivation()||!m_protocolBatch.isEmpty()||m_protocolAckPending||m_protocolPagePending){
        if(!m_protocolBatch.isEmpty()&&!m_protocolAckPending&&m_protocolDeadline.isValid()&&m_protocolDeadline.elapsed()>=10000)closeWithReason("PROTOCOL_EVENT_ACK_TIMEOUT");return;
    }
    if(m_socket.bytesToWrite()>(64 * 1024 * 1024)/4||m_configService->activeProjectId().isEmpty()
        ||m_configService->isApplying()||m_welcome->expectedConfigRevisions.value(m_configService->activeProjectId())!=m_configService->actualRevision())return;
    auto queue=m_configService->protocolQueue();if(!queue)return;
    m_protocolPageId=P::uuid();
    m_protocolPagePending=queue->requestPage(m_configService->activeProjectId(),m_welcome->nodeId,m_protocolPageId);
}
bool ManagedScadaTlsClient::acceptProtocolEventAck(const QJsonObject &ack){
    if(!m_welcome||!m_configService||m_protocolBatch.isEmpty()||m_protocolAckPending
        ||!m_welcome->negotiatedCapabilities.contains(P::Capability) )return false;
    auto expected=P::acknowledgement(m_protocolBatch);
    if(ack["status"]==QJsonValue("retry")){expected["status"]="retry";if(ack!=expected)return false;m_protocolBatch={};m_protocolDeadline.invalidate();m_protocolTimer.setInterval(1000);return true;}
    if(ack!=expected)return false;
    m_protocolTimer.setInterval(250);
    auto queue=m_configService->protocolQueue();m_protocolAckId=P::uuid();if(!queue||!queue->acknowledge(m_protocolBatch["events"].toArray(),m_protocolAckId))return false;
    m_protocolAckPending=true;return true;
}
}
