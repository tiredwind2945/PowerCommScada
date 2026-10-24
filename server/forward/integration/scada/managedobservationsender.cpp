#include "managedobservationsender.h"
#include <powercomm/forwardwire/RecoveryObservation.h>
#include <QDebug>
#include <QUuid>
namespace PowerCommForwarder::Scada {
namespace R=PowerComm::ForwardWire::Recovery;
ManagedObservationSender::ManagedObservationSender(DurableObservationQueue *q,ForwardWelcome w,QString p,std::function<bool(QByteArrayView)> send,QObject *parent)
    :QObject(parent),m_queue(q),m_welcome(std::move(w)),m_project(std::move(p)),m_send(std::move(send)){
    m_deadline.setSingleShot(true);m_deadline.setInterval(10000);connect(&m_deadline,&QTimer::timeout,this,&ManagedObservationSender::failed);
    connect(q,&DurableObservationQueue::pageReady,this,&ManagedObservationSender::page);connect(q,&DurableObservationQueue::stored,this,[this]{pump();});
    connect(q,&DurableObservationQueue::acknowledged,this,[this](const QString &s,quint64 n){if(m_suspended||!m_deleting||s!=m_batch["streamId"].toString()||n!=m_end)return;m_busy=m_deleting=false;m_batch={};m_deadline.stop();QTimer::singleShot(0,this,&ManagedObservationSender::pump);});
    QTimer::singleShot(0,this,&ManagedObservationSender::pump);
}
void ManagedObservationSender::pump(){if(m_suspended||m_busy||!m_queue)return;m_busy=true;m_request=QUuid::createUuid().toString(QUuid::WithoutBraces);m_deadline.start();m_queue->requestNextPage(m_request);}
void ManagedObservationSender::page(const QString &id,const QJsonObject &p){if(m_suspended||!m_busy||m_request!=id)return;m_request.clear();const auto rows=p["records"].toArray();if(rows.isEmpty()){m_busy=false;m_deadline.stop();return;}
    const auto version=rows.first().toObject()["schemaVersion"].toInt();
    if(version==2&&!m_welcome.negotiatedCapabilities.contains("recoveryObservationsV2")){
        // A lost capture can remove V2 from the next Hello while its original
        // durable rows remain pending. Keep that FIFO intact without taking
        // down the independent new current-point snapshot on every reconnect.
        suspend();m_busy=false;
        const QString reason=QStringLiteral("RECOVERY_OBSERVATIONS_V2_NOT_NEGOTIATED");
        qWarning().noquote()<<"FORWARD_RECOVERY_OBSERVATION_UPLOAD_SUSPENDED"<<reason;
        emit transportSuspended(reason);return;
    }
    QJsonObject b{{"protocolVersion","1"},{"schemaVersion",version},{"messageType","RecoveryObservationBatch"},{"projectId",m_project},{"nodeId",m_welcome.nodeId},{"instanceId",m_welcome.instanceId},{"configRevision",m_welcome.expectedConfigRevisions.value(m_project)},{"sessionEpoch",QString::number(m_welcome.sessionEpoch)},{"streamId",p["streamId"]}};
    QJsonArray selected;QByteArray bytes;for(const auto &v:rows){auto candidate=selected;candidate.append(v);b["records"]=candidate;const auto raw=R::encode(b);if(raw.size()>m_welcome.maxBatchBytes||raw.size()>R::MaximumBatchBytes)break;selected=std::move(candidate);bytes=raw;}
    b["records"]=selected;if(bytes.isEmpty()||!R::batch(b)||!m_send(bytes)){emit failed();return;}m_batch=std::move(b);m_end=selected.last().toObject()["sequence"].toString().toULongLong()+1;m_deadline.start();
}
bool ManagedObservationSender::acknowledge(const QJsonObject &a){if(m_suspended||!m_busy||m_deleting||!m_request.isEmpty()||m_batch.isEmpty()||!R::ack(a)||a["nextSequence"]!=QJsonValue(QString::number(m_end)))return false;
    for(const auto k:{"schemaVersion","projectId","nodeId","instanceId","configRevision","sessionEpoch","streamId"})if(a[k]!=m_batch[k])return false;
    m_deleting=true;m_queue->acknowledge(a["streamId"].toString(),m_end,a["checkpointId"].toString());return true;}
void ManagedObservationSender::suspend(){m_suspended=true;m_deadline.stop();m_request.clear();}
}
