#include "managedobservationsender.h"
#include <powercomm/forwardwire/RecoveryObservation.h>
#include <QDebug>
#include <QLoggingCategory>
#include <QUuid>
namespace PowerCommForwarder::Scada {
namespace R=PowerComm::ForwardWire::Recovery;
Q_LOGGING_CATEGORY(observationTiming,"powercomm.forward.observationTiming",QtWarningMsg)
ManagedObservationSender::ManagedObservationSender(DurableObservationQueue *q,ForwardWelcome w,QString p,std::function<bool(QByteArrayView)> send,QObject *parent)
    :QObject(parent),m_queue(q),m_welcome(std::move(w)),m_project(std::move(p)),m_send(std::move(send)){
    m_deadline.setSingleShot(true);connect(&m_deadline,&QTimer::timeout,this,[this]{++m_timeouts;fail();});
    m_elapsed.start();
    m_resumeRead.setSingleShot(true);
    m_resumeRead.setTimerType(Qt::PreciseTimer);
    connect(&m_resumeRead,&QTimer::timeout,this,&ManagedObservationSender::pump);
    connect(q,&DurableObservationQueue::pageReady,this,&ManagedObservationSender::page);
    connect(q,&DurableObservationQueue::recordsCommitted,this,&ManagedObservationSender::pump);
    connect(q,&DurableObservationQueue::acknowledged,this,[this](const QString &s,quint64 n){
        if(m_suspended||s!=m_readStream)return;
        m_locallyPrunedNext=qMax(m_locallyPrunedNext,n);
        if(m_waitingForPrune&&m_inFlight.isEmpty()&&n>=m_after+1){
            m_waitingForPrune=false;m_readStream.clear();m_after=m_locallyPrunedNext=0;
            armDeadline();QTimer::singleShot(0,this,&ManagedObservationSender::pump);
        }
    });
    QTimer::singleShot(0,this,[this]{
        if(!m_welcome.negotiatedCapabilities.contains(R::TransportCapability)){fail();return;}
        pump();
    });
}
QJsonObject ManagedObservationSender::stats()const{
    return {{"deferredStreams",qint64(m_deferredStreams.size())},{"inFlightFrames",qint64(m_inFlight.size())},{"inFlightBytes",qint64(m_inFlightBytes)},
        {"peakFrames",qint64(m_peakFrames)},{"peakBytes",qint64(m_peakBytes)},
        {"sentFrames",QString::number(m_sentFrames)},{"acknowledgedFrames",QString::number(m_acknowledgedFrames)},
        {"rejectedDeferrals",QString::number(m_rejectedDeferrals)},{"rejectedReceipts",QString::number(m_rejectedReceipts)},{"timeouts",QString::number(m_timeouts)}};
}
void ManagedObservationSender::armDeadline(){
    m_deadline.stop();if(m_suspended)return;
    qint64 remaining=10000;bool pending=false;
    if(!m_request.isEmpty()){remaining=qMin(remaining,m_requestDeadline.remainingTime());pending=true;}
    if(!m_inFlight.isEmpty()){remaining=qMin(remaining,m_inFlight.first().deadline.remainingTime());pending=true;}
    if(m_waitingForPrune){remaining=qMin(remaining,m_pruneDeadline.remainingTime());pending=true;}
    if(pending)m_deadline.start(int(qMax(qint64(1),remaining)));
}
void ManagedObservationSender::resetPacing(){
    m_resumeRead.stop();
    m_pacer = {};
    m_delayedReads = 0;
}
void ManagedObservationSender::observeReceipt(qint64 age, quint64 acknowledgedNext){
    const auto now = m_elapsed.elapsed();
    if (m_suspended || m_transportPaused || !m_queue || !m_pacer.needsSample(now, age)) return;
    const auto q = m_queue->status();
    const auto next = q["nextSequence"].toString().toULongLong();
    const bool current = q["ready"].toBool() && q["captureActive"].toBool()
        && q["streamId"].toString() == m_readStream && next > m_after;
    const auto belowLimit = [](qint64 used, qint64 limit) {
        return used >= 0 && used < limit * 4 / 5;
    };
    const bool headroom = current && belowLimit(q["retainedCount"].toInteger(-1), q["maximumRetainedObservations"].toInteger())
        && belowLimit(q["retainedBytes"].toString().toLongLong(), q["maximumRetainedBytes"].toString().toLongLong());
    const auto unsent = current ? qint64(next - m_after - 1) : 0;
    // The ACK is a validated frame boundary no later than m_after + 1.
    // Local SQLite pruning may lag it, and sending alone is not progress.
    const auto unconfirmed = current ? qint64(next - acknowledgedNext) : 0;
    const auto previousInterval = m_pacer.intervalMilliseconds();
    m_pacer.observe(now, age, unsent, unconfirmed, headroom);
    if (!m_pacer.active()) m_resumeRead.stop();
    if (previousInterval != m_pacer.intervalMilliseconds())
        qInfo() << "OBSERVATION_REPLAY_PACING" << "active" << int(m_pacer.active())
                << "unsent" << unsent << "receipt_ms" << age << "delayed_reads" << m_delayedReads
                << "interval_ms" << m_pacer.intervalMilliseconds() << "unconfirmed" << unconfirmed;
}
void ManagedObservationSender::pump(){
    if(m_suspended||m_transportPaused||!m_queue||m_waitingForPrune||!m_request.isEmpty()
        ||m_inFlight.size()>=R::MaximumInFlightFrames||m_inFlightBytes>=R::MaximumInFlightBytes)return;
    if (m_resumeRead.isActive()) return;
    const auto now = m_elapsed.elapsed();
    if (const auto wait = m_pacer.waitMilliseconds(now)) {
        ++m_delayedReads;
        m_resumeRead.start(wait);
        return;
    }
    m_pacer.readStarted(now);
    m_request=QUuid::createUuid().toString(QUuid::WithoutBraces);m_requestDeadline=QDeadlineTimer(10000);armDeadline();
    if(m_readStream.isEmpty())m_queue->requestNextPage(m_request,int(R::MaximumBatchRecords),m_deferredStreams.keys());else m_queue->requestPage(m_request,m_readStream,m_after);
}
void ManagedObservationSender::page(const QString &id,const QJsonObject &p){
    if(m_suspended||m_request!=id)return;m_request.clear();
    // A read already queued when snapshot priority began may still return.
    // Discard this volatile page without moving m_after; resume re-reads the
    // original durable bytes. No fifth frame or extra page buffer is added.
    if(m_transportPaused){armDeadline();return;}
    const auto rows=p["records"].toArray();
    if(rows.isEmpty()){
        resetPacing();
        if(!m_readStream.isEmpty()&&m_inFlight.isEmpty()){
            if(m_locallyPrunedNext<m_after+1){m_waitingForPrune=true;m_pruneDeadline=QDeadlineTimer(10000);armDeadline();return;}
            m_readStream.clear();m_after=m_locallyPrunedNext=0;
            QTimer::singleShot(0,this,&ManagedObservationSender::pump);
        }
        armDeadline();return;
    }
    const auto stream=p["streamId"].toString();
    if(m_readStream.isEmpty()){
        m_readStream=stream;m_after=rows.first().toObject()["sequence"].toString().toULongLong()-1;
        m_locallyPrunedNext=m_after+1;m_lastAck={};m_acknowledgedContext={};m_acknowledgedStoreSequence=0;
    }else if(stream!=m_readStream){fail();return;}
    const auto version=rows.first().toObject()["schemaVersion"].toInt();
    QJsonObject b{{"protocolVersion","1"},{"schemaVersion",version},{"messageType","RecoveryObservationBatch"},{"projectId",m_project},{"nodeId",m_welcome.nodeId},{"instanceId",m_welcome.instanceId},{"configRevision",m_welcome.expectedConfigRevisions.value(m_project)},{"sessionEpoch",QString::number(m_welcome.sessionEpoch)},{"streamId",p["streamId"]}};
    const auto limit=qMin(qsizetype(m_welcome.maxBatchBytes),R::MaximumBatchBytes);
    // SQLite checked each stored representation against compact JSON. Add
    // exactly the envelope and inter-record commas, even for escaped UTF-8.
    // The selected frame is still validated independently before sending.
    const auto sizes=p["recordSizes"].toArray();
    if(sizes.size()!=rows.size()){fail();return;}
    b["records"]=QJsonArray{};
    auto length=R::encode(b).size();
    qsizetype count=0;
    for(const auto &size:sizes){
        const int recordBytes=size.toInt();
        if(recordBytes<=0){fail();return;}
        const auto addition=recordBytes+(count?1:0);
        if(addition>limit-length)break;
        length+=addition;++count;
    }
    if(!count){fail();return;}
    QJsonArray selected;
    if(count==rows.size())selected=rows;
    else for(qsizetype i=0;i<count;++i)selected.append(rows.at(i));
    b["records"]=selected;
    qsizetype checkedLength=0;
    QByteArray bytes;
    if(!R::batch(b,&checkedLength,&bytes)||checkedLength!=length||m_inFlight.size()>=R::MaximumInFlightFrames
        ||m_inFlightBytes+checkedLength>R::MaximumInFlightBytes){fail();return;}
    m_after=selected.last().toObject()["sequence"].toString().toULongLong();
    m_inFlight.append({b,bytes.size(),QDeadlineTimer(10000)});m_inFlightBytes+=bytes.size();++m_sentFrames;m_peakFrames=qMax(m_peakFrames,m_inFlight.size());m_peakBytes=qMax(m_peakBytes,m_inFlightBytes);armDeadline();
    if(!m_send(bytes)){fail();return;}
    m_pacer.sent(m_elapsed.elapsed(), count);
    pump(); // Only enqueues a bounded asynchronous read on the SQLite worker.
}
bool ManagedObservationSender::acknowledge(const QJsonObject &a){
    const auto reject=[this]{++m_rejectedReceipts;return false;};
    if(m_failed||!R::ack(a))return reject();
    if(a==m_lastAck)return true;
    qsizetype through=-1;
    for(qsizetype i=0;i<m_inFlight.size();++i){
        const auto &batch=m_inFlight[i].batch;
        const auto end=batch["records"].toArray().last().toObject()["sequence"].toString().toULongLong()+1;
        if(a["nextSequence"]!=QJsonValue(QString::number(end)))continue;
        for(const auto k:{"schemaVersion","projectId","nodeId","instanceId","configRevision","sessionEpoch","streamId"})if(a[k]!=batch[k])return reject();
        through=i;break;
    }
    if(through<0)return reject();
    // Cumulative persistence frees a prefix of the transport window. It must
    // never rewind m_after past later frames already sent on this connection.
    const auto oldestAckMillis=qMax(qint64(0),qint64(10000)-m_inFlight.first().deadline.remainingTime());
    const auto end=a["nextSequence"].toString().toULongLong();
    const auto tail=m_inFlight[through].batch["records"].toArray().last().toObject();
    m_acknowledgedContext=tail["context"].toObject();
    m_acknowledgedStoreSequence=tail["storeSequence"].toString().toULongLong();
    m_queue->acknowledge(a["streamId"].toString(),end,a["checkpointId"].toString());m_lastAck=a;
    m_acknowledgedFrames+=quint64(through+1);
    for(qsizetype i=0;i<=through;++i)m_inFlightBytes-=m_inFlight.takeFirst().bytes;
    observeReceipt(oldestAckMillis, end);
    if(observationTiming().isDebugEnabled()){
        auto counters=stats();counters["oldestAckMillis"]=oldestAckMillis;const auto queue=m_queue->status();
        for(const auto k:{"pendingWrites","pendingBytes","pendingReceipts","receiptCommits","combinedReceiptCommits",
                          "retainedCount","retainedBytes","committedBatches","lastWriteMicros","maximumWriteMicros",
                          "maximumPendingWrites","maximumPendingBytes","maximumRetainedObservations","maximumRetainedBytes",
                          "peakPendingWrites","peakPendingBytes","lastQueueWaitMicros","maximumQueueWaitMicros",
                          "lastCommitMicros","maximumCommitMicros","lastInsertMicros","lastReceiptMicros",
                          "lastReadMicros","groupedCommits","backlogCommits","peakCommitRows",
                          "walCheckpointRuns","walCheckpointIncomplete",
                          "walCheckpointFailures","maximumWalCheckpointMicros"})counters[k]=queue[k];
        qCDebug(observationTiming).noquote()<<"OBSERVATION_TRANSPORT_TIMING"<<R::encode(counters);
    }
    armDeadline();QTimer::singleShot(0,this,&ManagedObservationSender::pump);return true;
}
bool ManagedObservationSender::defer(const QJsonObject &notice){
    const auto reject=[this]{++m_rejectedDeferrals;return false;};
    if(m_failed||!R::validDeferred(notice))return reject();
    const auto stream=notice["streamId"].toString();
    if(m_deferredStreams.contains(stream))return m_deferredStreams.value(stream)==notice||reject();
    if(m_inFlight.isEmpty()||m_deferredStreams.size()>=R::MaximumDeferredStreams)return reject();
    const auto &batch=m_inFlight.first().batch;
    for(const auto k:{"schemaVersion","projectId","nodeId","instanceId","configRevision","sessionEpoch","streamId"})if(notice[k]!=batch[k])return reject();
    m_deferredStreams.insert(stream,notice);
    resetPacing();
    // This cancels only volatile transport work, never the retained bytes or
    // local durable high water. A new connection retries the original stream.
    m_inFlight.clear();m_inFlightBytes=0;m_request.clear();m_waitingForPrune=false;
    m_readStream.clear();m_after=m_locallyPrunedNext=0;m_lastAck={};m_acknowledgedContext={};m_acknowledgedStoreSequence=0;armDeadline();
    qWarning()<<"RECOVERY_OBSERVATION_STREAM_DEFERRED"<<stream;
    QTimer::singleShot(0,this,&ManagedObservationSender::pump);return true;
}
void ManagedObservationSender::fail(){m_failed=true;suspend();emit failed();}
void ManagedObservationSender::pauseTransport(bool paused){
    if(m_suspended||m_failed||m_transportPaused==paused)return;
    m_transportPaused=paused;
    if(paused)resetPacing();
    if(!paused)QTimer::singleShot(0,this,&ManagedObservationSender::pump);
}
bool ManagedObservationSender::snapshotTailWithinBudget(const QJsonObject &status,
    QStringView captureId,quint64 lastObservedInputStoreSequence)const{
    if(m_suspended||m_failed||m_lastAck.isEmpty()||!status["ready"].toBool()
        ||!status["captureActive"].toBool()||captureId.isEmpty()
        ||status["streamId"]!=m_lastAck["streamId"]
        ||status["recordSchemaVersion"]!=m_lastAck["schemaVersion"]
        ||m_acknowledgedContext["captureId"]!=QJsonValue(captureId.toString())
        ||m_acknowledgedContext["projectId"]!=QJsonValue(m_project)
        ||m_acknowledgedContext["nodeId"]!=QJsonValue(m_welcome.nodeId)
        ||m_acknowledgedContext["configRevision"]!=QJsonValue(m_welcome.expectedConfigRevisions.value(m_project)))return false;
    const auto canonical=[](const QJsonValue &value,quint64 *number){
        if(!value.isString())return false;bool ok=false;*number=value.toString().toULongLong(&ok);
        return ok&&*number>0&&QString::number(*number)==value.toString();
    };
    quint64 next=0,ack=0;
    const qint64 pending=status["pendingWrites"].toInteger(-1);
    if(!canonical(status["nextSequence"],&next)||!canonical(m_lastAck["nextSequence"],&ack)
        ||pending<0||QJsonValue(pending)!=status["pendingWrites"]
        ||quint64(pending)>R::MaximumBatchRecords||next<ack||next-ack>R::MaximumBatchRecords
        ||(lastObservedInputStoreSequence>m_acknowledgedStoreSequence
            &&lastObservedInputStoreSequence-m_acknowledgedStoreSequence>R::MaximumBatchRecords))return false;
    // A schema-2 fence can cover Store events beyond the last raw input.
    // Derived output never creates raw input debt, and its global sequence
    // must not prevent a fully acknowledged static source from taking a snapshot.
    return true;
}
void ManagedObservationSender::suspend(){m_suspended=true;resetPacing();m_deadline.stop();m_request.clear();}
}
