#include "durableobservationqueue.h"
#include "managedobservationsender.h"
#include "managedreconnect.h"
#include <powercomm/forwardwire/RecoveryObservation.h>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QProcess>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTimer>
#include <QSemaphore>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QUuid>
#include <QtTest>
#include <cstdio>
#include <atomic>
using PowerCommForwarder::DurableObservationQueue;
namespace R=PowerComm::ForwardWire::Recovery;
namespace {
QJsonObject context(){return {{"projectId","project-1"},{"nodeId","node-1"},{"configRevision","revision-1"},{"captureId","capture-1"},{"monotonicEpoch","epoch-1"}};}
QJsonObject point(){return {{"pointId","point-1"},{"bindingId","binding-1"},{"channelId","channel-1"},{"sourceGeneration","1"},{"sequence","1"},
    {"value",QJsonObject{{"kind","uint64"},{"value","18446744073709551615"}}},
    {"quality",QJsonObject{{"validity","suspect"},{"freshness","fresh"},{"test",true},{"substituted",false},{"raw",QJsonObject{{"protocol","iec104"},{"bits","255"}}}}},
    {"sourceTime",QJsonObject{{"seconds","1720000000"},{"nanos",123000000},{"precision","millisecond"},{"trust","untrusted"}}},
    {"receivedTime",QJsonObject{{"seconds","1720000001"},{"nanos",456000000}}}};}
bool open(DurableObservationQueue &q,const QString &path){QSignalSpy s(&q,&DurableObservationQueue::ready);q.open(path);return (s.size()||s.wait(3000))&&s[0][0].toBool();}
QString begin(DurableObservationQueue &q,int version=1){QSignalSpy s(&q,&DurableObservationQueue::captureStarted);if(!q.beginCapture(context(),version)||(!s.size()&&!s.wait(3000)))return {};return s[0][0].toString();}
QJsonObject proof(quint64 store=9,quint64 mono=100000000){return {{"schemaVersion",1},{"observedTime",QJsonObject{{"seconds","1720000001"},{"nanos",0}}},{"previousSequence","0"},{"previousMonotonicNanos","0"},{"nodeState","running"},{"sources",QJsonArray{QJsonObject{{"pointId","point-1"},{"bindingId","binding-1"},{"channelId","channel-1"},{"sourceGeneration","1"},{"lastRawSequence","0"},{"lastStoreSequence",QString::number(store)},{"lastMonotonicNanos",QString::number(mono)},{"validity","valid"}}}},{"channels",QJsonArray{QJsonObject{{"channelId","channel-1"},{"generation","1"},{"state","running"}}}}};}
QJsonArray page(DurableObservationQueue &q,const QString &id){
    const auto request=QUuid::createUuid().toString(QUuid::WithoutBraces);
    QSignalSpy s(&q,&DurableObservationQueue::pageReady);q.requestPage(request,id);QElapsedTimer deadline;deadline.start();
    do{
        for(const auto &reply:s)if(reply[0].toString()==request)return reply[1].toJsonObject()["records"].toArray();
        s.wait(qMax(1,3000-int(deadline.elapsed())));
    }while(deadline.elapsed()<3000);
    QTest::qFail("matching observation page did not arrive",__FILE__,__LINE__);return {};
}
}
class DurableObservationTests:public QObject{
    Q_OBJECT
private slots:
    void managedReconnectBoundsEarlyRecovery() {
        PowerCommForwarder::Scada::ManagedReconnect retry;
        for(int wait:{1000,2000,4000,8000,16000,30000,30000})
            QCOMPARE(retry.nextDelay(true,500),wait); // never admitted
        retry.admitted();
        QCOMPARE(retry.nextDelay(true,500),1000);
        QCOMPARE(retry.nextDelay(true,500),2000);
        for(int attempt=0;attempt<8;++attempt)QCOMPARE(retry.nextDelay(true,500),2500);
        QCOMPARE(retry.nextDelay(true,500),30000);
        retry.admitted();
        QCOMPARE(retry.nextDelay(true,500),1000);
        QCOMPARE(retry.nextDelay(false,500),2000);
        QCOMPARE(retry.nextDelay(true,500),4000);
    }
    void maintenanceClosesCaptureAndRetainsSequence();
    void finishPreservesAlreadyAcceptedRowsWithoutReceipt();
    void durableIdentityTypesAndReceipt();
    void batchesCommitBeforeReceiptsAndFenceExactPrefixes();
    void invalidBatchHasNoPartialDurableObservations();
    void storageFailureRollsBackWholeBatchBeforeGap();
    void receiptAndAppendShareAtomicCommit_data();
    void receiptAndAppendShareAtomicCommit();
    void receiptGroupCommitsOnlyAfterAllPrefixesValidate();
    void senderPassesConfirmedRowsBeforeLocalPruneAndReconnects();
    void senderWindowAndCumulativeReceipts();
    void senderSnapshotAdmissionChecksCurrentTailAndCapture();
    void senderSnapshotAdmissionAcceptsClockFenceBeyondLastRawInput();
    void senderSnapshotAdmissionWithContinuousInputAndDelayedReceipts();
    void senderSnapshotPriorityRereadsAnOutstandingPage();
    void senderRejectsLegacyTransport();
    void senderSendFailureRetainsOriginals();
    void senderDeferralPreservesBytesAndOtherCaptures();
    void senderDeferralBudgetIsBounded();
    void suspendedSenderDrainsOnlyItsOldWindow_data();
    void suspendedSenderDrainsOnlyItsOldWindow();
    void pendingByteBudgetRejectsAndReleasesCredits();
    void capacityAccountingSurvivesReceiptsAndRestart();
    void explicitRetentionBudgetKeepsMemoryBoundsAndAccountsPhysicalPages();
    void smallerRetentionBudgetKeepsExistingDatabasePageHeadroom();
    void smallerRetentionBudgetPreservesBacklog_data();
    void smallerRetentionBudgetPreservesBacklog();
    void capacityAndInvalidInputCloseCaptureWithGap();
    void capacityGapSurvivesRestartWithoutLosingPrefix();
    void processKillCreatesInterruptionGap();
    void stoppedBackupRestorePreservesCompleteEvidence();
    void validationRejectsLossyValuesAndClockForms();
    void cursorFencesExactlyTheAcceptedPrefix();
    void senderDeletesOnlyOnExactDurableReceipt();
    void senderUsesLargestPrefixWithinByteBudget();
    void v2ClockFenceLinksCursorAndAckedOrigins();
    void v2ClockStallExplicitGapAndSenderVersion();
    void newTransportArchivesV2BacklogWithoutEnablingLiveMono();
    void schema1DatabaseMigratesWithoutRelabeling();
};
void DurableObservationTests::maintenanceClosesCaptureAndRetainsSequence()
{
    QTemporaryDir directory;const auto path=directory.filePath("observations.db");QString stream;
    {
        DurableObservationQueue queue;QVERIFY(open(queue,path));stream=begin(queue);QVERIFY(!stream.isEmpty());
        QVERIFY(queue.observe(point(),1,100000000));
        QVERIFY(queue.closeForMaintenance());
        QVERIFY(!queue.closeForMaintenance());
    }
    {
        DurableObservationQueue queue;QVERIFY(open(queue,path));
        const auto rows=page(queue,stream);QCOMPARE(rows.size(),3);
        QCOMPARE(rows.last().toObject()["kind"].toString(),QStringLiteral("gap"));
        QCOMPARE(rows.last().toObject()["reason"].toString(),QStringLiteral("captureStopped"));
        QVERIFY(queue.closeForMaintenance());
    }
}

void DurableObservationTests::finishPreservesAlreadyAcceptedRowsWithoutReceipt(){
    QTemporaryDir dir;DurableObservationQueue queue;QVERIFY(open(queue,dir.filePath("finish.sqlite")));
    const auto stream=begin(queue);QVERIFY(!stream.isEmpty());
    QSignalSpy acknowledged(&queue,&DurableObservationQueue::acknowledged),failed(&queue,&DurableObservationQueue::failed);
    auto first=point(),second=point();second["sequence"]="2";
    QVERIFY(queue.observeBatch({{first,1,10},{second,2,20}}));
    QVERIFY(queue.finishCapture());QTRY_VERIFY(!queue.status()["captureActive"].toBool());
    const auto rows=page(queue,stream);QCOMPARE(rows.size(),4);
    QCOMPARE(rows[1].toObject()["kind"],QJsonValue("observation"));QCOMPARE(rows[2].toObject()["kind"],QJsonValue("observation"));
    QCOMPARE(rows.last().toObject()["reason"],QJsonValue("captureStopped"));
    QCOMPARE(queue.status()["retainedCount"].toInt(),2);QCOMPARE(acknowledged.size(),0);QCOMPARE(failed.size(),0);
}

void DurableObservationTests::durableIdentityTypesAndReceipt(){
    QTemporaryDir dir;QString stream;{
        DurableObservationQueue q;QVERIFY(open(q,dir.filePath("observations.db")));stream=begin(q);QVERIFY(!stream.isEmpty());
        QSignalSpy stored(&q,&DurableObservationQueue::stored);QVERIFY(q.observe(point(),9,123456789));QTRY_COMPARE(stored.size(),1);
        const auto rows=page(q,stream);QCOMPARE(rows.size(),2);QCOMPARE(rows[0].toObject()["reason"].toString(),QString("captureStarted"));
        QCOMPARE(rows[1].toObject()["point"].toObject(),point());QCOMPARE(rows[1].toObject()["monotonicNanos"].toString(),QString("123456789"));
        QSignalSpy ack(&q,&DurableObservationQueue::acknowledged);q.acknowledge(stream,3,"checkpoint-1");QTRY_COMPARE(ack.size(),1);QVERIFY(page(q,stream).isEmpty());
    }
    DurableObservationQueue q;QVERIFY(open(q,dir.filePath("observations.db")));const auto rows=page(q,stream);QCOMPARE(rows.size(),1);QCOMPARE(rows[0].toObject()["reason"].toString(),QString("captureStopped"));
}
void DurableObservationTests::batchesCommitBeforeReceiptsAndFenceExactPrefixes(){
    QTemporaryDir dir;const auto path=dir.filePath("batch.db");DurableObservationQueue q;
    QVERIFY(open(q,path));const auto stream=begin(q);QVERIFY(!stream.isEmpty());
    std::atomic_int visible{-1};
    QObject::connect(&q,&DurableObservationQueue::stored,&q,[&](const QString &,quint64 sequence){
        if(sequence!=2)return;const auto name=QUuid::createUuid().toString();int count=-2;
        {auto db=QSqlDatabase::addDatabase("QSQLITE",name);db.setDatabaseName(path);
            if(db.open()){QSqlQuery query(db);if(query.exec("SELECT COUNT(*) FROM recovery_observations")&&query.next())count=query.value(0).toInt();query.finish();db.close();}}
        QSqlDatabase::removeDatabase(name);visible=count;
    },Qt::DirectConnection);
    QVector<DurableObservationQueue::Observation> batch;
    for(quint64 i=1;i<=64;++i)batch.append({point(),i,i*100});
    QSignalSpy stored(&q,&DurableObservationQueue::stored),cursors(&q,&DurableObservationQueue::cursorReady);
    QSignalSpy commits(&q,&DurableObservationQueue::recordsCommitted);
    QVERIFY(q.observeBatch(batch));QVERIFY(q.requestCursor("batch-fence",64,6400));
    QVERIFY(q.observeBatch({{point(),65,6500},{point(),66,6600}}));
    QTRY_COMPARE(stored.size(),66);QTRY_COMPARE(cursors.size(),1);
    QTRY_COMPARE(commits.size(),2);
    QCOMPARE(visible.load(),65); // initial gap plus the complete first transaction
    QCOMPARE(cursors[0][1].toJsonObject()["nextSequence"].toString(),QString("66"));
    QCOMPARE(cursors[0][1].toJsonObject()["lastStoreSequence"].toString(),QString("64"));
    QCOMPARE(q.status()["committedBatches"].toString(),QString("2"));
    QVERIFY(!q.observeBatch(QVector<DurableObservationQueue::Observation>(DurableObservationQueue::MaximumBatchObservations+1,{point(),67,6700})));
}
void DurableObservationTests::receiptGroupCommitsOnlyAfterAllPrefixesValidate(){
    QTemporaryDir dir;DurableObservationQueue q;QVERIFY(open(q,dir.filePath("receipt-group.db")));
    const auto stream=begin(q);QVERIFY(!stream.isEmpty());QVector<DurableObservationQueue::Observation> observations;
    for(quint64 i=1;i<=300;++i)observations.append({point(),i,i*100});
    QSignalSpy stored(&q,&DurableObservationQueue::stored),ack(&q,&DurableObservationQueue::acknowledged),failed(&q,&DurableObservationQueue::failed);
    QVERIFY(q.observeBatch(observations));QTRY_COMPARE(stored.size(),300);
    q.acknowledge(stream,101,"checkpoint-1");q.acknowledge(stream,201,"checkpoint-2");q.acknowledge(stream,302,"checkpoint-3");
    QCOMPARE(ack.size(),0);QTRY_COMPARE(ack.size(),3);QCOMPARE(q.status()["receiptCommits"].toString(),QString("1"));
    QVERIFY(page(q,stream).isEmpty());QCOMPARE(q.status()["retainedCount"].toInt(),0);
    QVERIFY(q.observeBatch({{point(),301,30100},{point(),302,30200}}));QTRY_COMPARE(stored.size(),302);
    q.acknowledge(stream,303,"checkpoint-valid");q.acknowledge(stream,300,"checkpoint-regressed");
    QTRY_COMPARE(failed.size(),1);QCOMPARE(ack.size(),3);QCOMPARE(page(q,stream).size(),2);
}
void DurableObservationTests::pendingByteBudgetRejectsAndReleasesCredits(){
    QTemporaryDir dir;DurableObservationQueue q;QVERIFY(open(q,dir.filePath("pending-bytes.db")));
    QVERIFY(!begin(q).isEmpty());auto large=point();large["value"]=QJsonObject{{"kind","text"},{"value",QString(4096,'x')}};QVERIFY(R::point(large));
    QSemaphore entered,release;
    QObject::connect(&q,&DurableObservationQueue::stored,&q,[&](const QString &,quint64 sequence){
        if(sequence==2){entered.release();release.acquire();}
    },Qt::DirectConnection);
    QVERIFY(q.observe(point(),1,100));const bool blocked=entered.tryAcquire(1,3000);
    if(!blocked){release.release();QVERIFY(blocked);}
    bool rejected=false;quint64 sequence=2;
    const int countLimit=q.status()["maximumPendingWrites"].toInt();
    for(int batch=0;batch<=countLimit/64&&!rejected;++batch){QVector<DurableObservationQueue::Observation> input;
        for(int i=0;i<64;++i,++sequence)input.append({large,sequence,sequence*100});
        rejected=!q.observeBatch(std::move(input));
    }
    const auto budget=q.status();release.release(); // release even when a later assertion fails
    QVERIFY(rejected);QVERIFY(budget["pendingWrites"].toInt()<countLimit);
    QVERIFY(budget["pendingBytes"].toString().toLongLong()<=DurableObservationQueue::MaximumPendingBytes);
    QCOMPARE(budget["pendingRejections"].toString(),QString("1"));
    QTRY_COMPARE(q.status()["pendingWrites"].toInt(),0);QCOMPARE(q.status()["pendingBytes"].toString(),QString("0"));
    QTRY_VERIFY(!q.status()["captureActive"].toBool());
}
void DurableObservationTests::senderPassesConfirmedRowsBeforeLocalPruneAndReconnects(){
    QTemporaryDir dir;DurableObservationQueue q;QVERIFY(open(q,dir.filePath("sender-pruning.db")));
    const auto stream=begin(q);QVERIFY(!stream.isEmpty());QSignalSpy stored(&q,&DurableObservationQueue::stored),pruned(&q,&DurableObservationQueue::acknowledged);
    for(quint64 start=1;start<=2500;start+=1000){QVector<DurableObservationQueue::Observation> batch;
        for(quint64 i=start;i<qMin(start+1000,quint64(2501));++i)batch.append({point(),i,i*100});
        QVERIFY(q.observeBatch(batch));QTRY_COMPARE(stored.size(),int(qMin(start+999,quint64(2500))));}
    PowerCommForwarder::Scada::ForwardWelcome welcome;welcome.nodeId="node-1";welcome.instanceId="instance-1";
    welcome.sessionEpoch=7;welcome.maxBatchBytes=1024*1024;welcome.expectedConfigRevisions.insert("project-1","revision-1");
    welcome.negotiatedCapabilities={R::TransportCapability,"recoveryObservationsV1"};QList<QJsonObject> sent;QList<int> pruneCounts;
    PowerCommForwarder::Scada::ManagedObservationSender sender(&q,welcome,"project-1",[&](QByteArrayView bytes){
        sent.append(QJsonDocument::fromJson(bytes.toByteArray()).object());pruneCounts.append(pruned.size());return true;});
    QTRY_COMPARE(sent.size(),3);QCOMPARE(pruneCounts[1],0);
    const auto end=sent[1]["records"].toArray().last().toObject()["sequence"].toString().toULongLong()+1;
    QVERIFY(sender.acknowledge(R::receipt(sent[1],"checkpoint-second",end)));sender.suspend();
    QList<QJsonObject> resumed;welcome.sessionEpoch=8;
    PowerCommForwarder::Scada::ManagedObservationSender next(&q,welcome,"project-1",[&](QByteArrayView bytes){
        resumed.append(QJsonDocument::fromJson(bytes.toByteArray()).object());return true;});
    QTRY_COMPARE(resumed.size(),1);QCOMPARE(resumed[0]["records"],sent[2]["records"]);
    QVERIFY(next.acknowledge(R::receipt(resumed[0],"checkpoint-last",2502)));QTRY_VERIFY(page(q,stream).isEmpty());
}
void DurableObservationTests::senderWindowAndCumulativeReceipts(){
    QTemporaryDir dir;DurableObservationQueue q;QVERIFY(open(q,dir.filePath("window.db")));
    const auto stream=begin(q);QSignalSpy stored(&q,&DurableObservationQueue::stored);
    for(quint64 start=1;start<=7000;start+=1000){QVector<DurableObservationQueue::Observation> batch;
        for(quint64 i=start;i<start+1000;++i)batch.append({point(),i,i*100});
        QVERIFY(q.observeBatch(batch));QTRY_COMPARE(stored.size(),int(start+999));}
    PowerCommForwarder::Scada::ForwardWelcome welcome;welcome.nodeId="node-1";welcome.instanceId="instance-1";
    welcome.sessionEpoch=7;welcome.maxBatchBytes=1024*1024;welcome.expectedConfigRevisions.insert("project-1","revision-1");
    welcome.negotiatedCapabilities={R::TransportCapability,"recoveryObservationsV1"};QList<QJsonObject> sent;
    PowerCommForwarder::Scada::ManagedObservationSender sender(&q,welcome,"project-1",[&](QByteArrayView bytes){sent.append(QJsonDocument::fromJson(bytes.toByteArray()).object());return true;});
    QTRY_COMPARE(sent.size(),4);QTest::qWait(25);QCOMPARE(sent.size(),4);QCOMPARE(sender.stats()["peakFrames"].toInt(),4);QCOMPARE(sender.stats()["inFlightFrames"].toInt(),4);
    qsizetype bytes=0;for(const auto &b:sent){QVERIFY(R::batch(b));QVERIFY(b["records"].toArray().size()<=1024);bytes+=R::encode(b).size();}QVERIFY(bytes<=R::MaximumInFlightBytes);
    const auto end=[](const QJsonObject &b){return b["records"].toArray().last().toObject()["sequence"].toString().toULongLong()+1;};
    const auto ack=R::receipt(sent[1],"checkpoint-two",end(sent[1]));
    auto invalid=ack;invalid["nextSequence"]=QString::number(end(sent[1])-1);QVERIFY(!sender.acknowledge(invalid));
    invalid=ack;invalid["sessionEpoch"]="8";QVERIFY(!sender.acknowledge(invalid));
    QVERIFY(sender.acknowledge(ack));QTRY_COMPARE(sent.size(),6);QVERIFY(sender.acknowledge(ack));
    QCOMPARE(sent[4]["records"].toArray().first().toObject()["sequence"].toString().toULongLong(),end(sent[3]));
    QVERIFY(!sender.acknowledge(R::receipt(sent[0],"stale",end(sent[0]))));
    sender.suspend();
}
void DurableObservationTests::senderSnapshotAdmissionChecksCurrentTailAndCapture(){
    QTemporaryDir dir;DurableObservationQueue q;QVERIFY(open(q,dir.filePath("snapshot-tail.db")));
    const auto stream=begin(q);QVERIFY(!stream.isEmpty());QSignalSpy stored(&q,&DurableObservationQueue::stored);
    QVERIFY(q.observe(point(),10,100));QTRY_COMPARE(stored.size(),1);
    PowerCommForwarder::Scada::ForwardWelcome welcome;welcome.nodeId="node-1";welcome.instanceId="instance-1";
    welcome.sessionEpoch=7;welcome.maxBatchBytes=1024*1024;welcome.expectedConfigRevisions.insert("project-1","revision-1");
    welcome.negotiatedCapabilities={R::TransportCapability,"recoveryObservationsV1"};QList<QJsonObject> sent;
    PowerCommForwarder::Scada::ManagedObservationSender sender(&q,welcome,"project-1",[&](QByteArrayView bytes){sent.append(QJsonDocument::fromJson(bytes.toByteArray()).object());return true;});
    QTRY_COMPARE(sent.size(),1);sender.pauseTransport(true);
    QVERIFY(!sender.snapshotTailWithinBudget(q.status(),u"capture-1",10));
    const auto ack=R::receipt(sent[0],"checkpoint-tail",3);auto wrong=ack;wrong["sessionEpoch"]="8";
    QVERIFY(!sender.acknowledge(wrong));QVERIFY(!sender.snapshotTailWithinBudget(q.status(),u"capture-1",10));
    QVERIFY(sender.acknowledge(ack));const auto status=q.status();
    QVERIFY(sender.snapshotTailWithinBudget(status,u"capture-1",10));
    QVERIFY(sender.snapshotTailWithinBudget(status,u"capture-1",1034));
    QVERIFY(!sender.snapshotTailWithinBudget(status,u"capture-1",1035));
    // Clock fences may acknowledge a global Store position ahead of the last
    // raw input. Non-input derived updates create no raw input debt.
    QVERIFY(sender.snapshotTailWithinBudget(status,u"capture-1",0));
    auto changed=status;changed["nextSequence"]="1027";changed["pendingWrites"]=1024;
    QVERIFY(sender.snapshotTailWithinBudget(changed,u"capture-1",1034));
    changed["nextSequence"]="1028";QVERIFY(!sender.snapshotTailWithinBudget(changed,u"capture-1",10));
    for(const auto &next:{QString("2"),QString("0"),QString("03"),QString("+3"),QString("-3"),QString("18446744073709551616")}){
        changed=status;changed["nextSequence"]=next;QVERIFY(!sender.snapshotTailWithinBudget(changed,u"capture-1",10));}
    changed=status;changed["nextSequence"]=3;QVERIFY(!sender.snapshotTailWithinBudget(changed,u"capture-1",10));
    for(const auto &pending:{QJsonValue(-1),QJsonValue(1025),QJsonValue(0.5),QJsonValue("0"),QJsonValue(QJsonValue::Null)}){
        changed=status;changed["pendingWrites"]=pending;QVERIFY(!sender.snapshotTailWithinBudget(changed,u"capture-1",10));}
    changed=status;changed["ready"]=false;QVERIFY(!sender.snapshotTailWithinBudget(changed,u"capture-1",10));
    changed=status;changed["captureActive"]=false;QVERIFY(!sender.snapshotTailWithinBudget(changed,u"capture-1",10));
    changed=status;changed["recordSchemaVersion"]=2;QVERIFY(!sender.snapshotTailWithinBudget(changed,u"capture-1",10));
    changed=status;changed["streamId"]="wrong-stream";QVERIFY(!sender.snapshotTailWithinBudget(changed,u"capture-1",10));
    QVERIFY(!sender.snapshotTailWithinBudget(status,u"capture-2",10));
    QVERIFY(!sender.snapshotTailWithinBudget(status,{},10));
    // An input after a large gap of non-input Store events waits for its own
    // receipt, even though the SQLite tail contains only one extra record.
    QVERIFY(q.observe(point(),5000,200));QTRY_COMPARE(stored.size(),2);
    QVERIFY(!sender.snapshotTailWithinBudget(q.status(),u"capture-1",5000));
    sender.pauseTransport(false);QTRY_COMPARE(sent.size(),2);sender.pauseTransport(true);
    QVERIFY(sender.acknowledge(R::receipt(sent[1],"checkpoint-new-input",4)));
    QVERIFY(sender.snapshotTailWithinBudget(q.status(),u"capture-1",5000));
    q.invalidate("captureStopped");QTRY_VERIFY(!q.status()["captureActive"].toBool());
    auto nextContext=context();nextContext["captureId"]="capture-2";nextContext["monotonicEpoch"]="epoch-2";
    QSignalSpy started(&q,&DurableObservationQueue::captureStarted);QVERIFY(q.beginCapture(nextContext,1));QTRY_COMPARE(started.size(),1);
    QVERIFY(!sender.snapshotTailWithinBudget(q.status(),u"capture-2",0));
    QVERIFY(!sender.snapshotTailWithinBudget(q.status(),u"capture-1",0));
    sender.suspend();QVERIFY(!sender.snapshotTailWithinBudget(status,u"capture-1",10));
    welcome.sessionEpoch=8;PowerCommForwarder::Scada::ManagedObservationSender replacement(&q,welcome,"project-1",[](QByteArrayView){return true;});
    replacement.pauseTransport(true);QVERIFY(!replacement.snapshotTailWithinBudget(status,u"capture-1",10));
    QVERIFY(!replacement.acknowledge(ack));replacement.suspend();
}
void DurableObservationTests::senderSnapshotAdmissionAcceptsClockFenceBeyondLastRawInput(){
    QTemporaryDir dir;DurableObservationQueue q;QVERIFY(open(q,dir.filePath("snapshot-fence.db")));
    QVERIFY(!begin(q,2).isEmpty());QSignalSpy stored(&q,&DurableObservationQueue::stored);
    QVERIFY(q.observe(point(),9,100000000));QVERIFY(q.fence(proof(),4096,200000000));QTRY_COMPARE(stored.size(),2);
    PowerCommForwarder::Scada::ForwardWelcome welcome;welcome.nodeId="node-1";welcome.instanceId="instance-1";
    welcome.sessionEpoch=7;welcome.maxBatchBytes=1024*1024;welcome.expectedConfigRevisions.insert("project-1","revision-1");
    welcome.negotiatedCapabilities={R::TransportCapability,"recoveryObservationsV1","recoveryObservationsV2"};QList<QJsonObject> sent;
    PowerCommForwarder::Scada::ManagedObservationSender sender(&q,welcome,"project-1",[&](QByteArrayView bytes){sent.append(QJsonDocument::fromJson(bytes.toByteArray()).object());return true;});
    QTRY_COMPARE(sent.size(),1);QVERIFY(R::batch(sent[0]));
    const auto tail=sent[0]["records"].toArray().last().toObject();
    QCOMPARE(tail["kind"],QJsonValue("clockFence"));QCOMPARE(tail["storeSequence"],QJsonValue("4096"));
    QVERIFY(!sender.snapshotTailWithinBudget(q.status(),u"capture-1",9));
    QVERIFY(sender.acknowledge(R::receipt(sent[0],"checkpoint-fence",4)));
    QVERIFY(sender.snapshotTailWithinBudget(q.status(),u"capture-1",9));sender.suspend();
}
void DurableObservationTests::senderSnapshotAdmissionWithContinuousInputAndDelayedReceipts(){
    QTemporaryDir dir;DurableObservationQueue q;QVERIFY(open(q,dir.filePath("moving-tail.db")));
    QVERIFY(!begin(q).isEmpty());QSignalSpy stored(&q,&DurableObservationQueue::stored);
    quint64 inputStore=0;for(int part=0;part<2;++part){QVector<DurableObservationQueue::Observation> batch;
        for(int i=0;i<1024;++i){++inputStore;batch.append({point(),inputStore,inputStore*100});}
        QVERIFY(q.observeBatch(batch));QTRY_COMPARE(stored.size(),(part+1)*1024);}
    PowerCommForwarder::Scada::ForwardWelcome welcome;welcome.nodeId="node-1";welcome.instanceId="instance-1";
    welcome.sessionEpoch=7;welcome.maxBatchBytes=1024*1024;welcome.expectedConfigRevisions.insert("project-1","revision-1");
    welcome.negotiatedCapabilities={R::TransportCapability,"recoveryObservationsV1"};QList<QJsonObject> sent;
    PowerCommForwarder::Scada::ManagedObservationSender sender(&q,welcome,"project-1",[&](QByteArrayView bytes){sent.append(QJsonDocument::fromJson(bytes.toByteArray()).object());return true;});
    QTRY_COMPARE(sent.size(),3);
    const auto end=[](const QJsonObject &b){return b["records"].toArray().last().toObject()["sequence"].toString().toULongLong()+1;};
    QVERIFY(!sender.snapshotTailWithinBudget(q.status(),u"capture-1",inputStore));
    int productionTicks=0,receiptTicks=0;bool writesOk=true,receiptsOk=true,admittedWithDebt=false;
    auto produce=[&]{QVector<DurableObservationQueue::Observation> batch;
        for(int i=0;i<16;++i){++inputStore;batch.append({point(),inputStore,inputStore*100});}
        writesOk=q.observeBatch(batch)&&writesOk;++productionTicks;};
    QTimer producer;producer.setInterval(10);connect(&producer,&QTimer::timeout,this,produce);producer.start();
    QVERIFY(sender.acknowledge(R::receipt(sent[0],"checkpoint-behind",end(sent[0]))));
    QVERIFY(!sender.snapshotTailWithinBudget(q.status(),u"capture-1",inputStore));
    qsizetype acknowledgedFrames=1;quint64 acknowledgedInput=0;
    QTimer receiptTimer;receiptTimer.setInterval(80);connect(&receiptTimer,&QTimer::timeout,this,[&]{
        if(sent.size()==acknowledgedFrames)return;
        const auto batch=sent.last();acknowledgedFrames=sent.size();
        acknowledgedInput=batch["records"].toArray().last().toObject()["storeSequence"].toString().toULongLong();
        // Input remains live at receipt time, including data not yet persisted
        // by SQLite. Exact zero debt is deliberately never required here.
        produce();receiptsOk=sender.acknowledge(R::receipt(batch,QStringLiteral("checkpoint-live-%1").arg(++receiptTicks),end(batch)))&&receiptsOk;
        admittedWithDebt=admittedWithDebt||(producer.isActive()&&inputStore>acknowledgedInput
            &&sender.snapshotTailWithinBudget(q.status(),u"capture-1",inputStore));
    });receiptTimer.start();
    QTRY_VERIFY(productionTicks>=6&&receiptTicks>=2&&admittedWithDebt);
    QVERIFY(producer.isActive());QVERIFY(writesOk);QVERIFY(receiptsOk);
    // Keeping the old receipt cannot authorize an ever-growing source tail.
    receiptTimer.stop();sender.pauseTransport(true);
    QTRY_VERIFY(inputStore-acknowledgedInput>quint64(R::MaximumBatchRecords));
    QVERIFY(producer.isActive());QVERIFY(!sender.snapshotTailWithinBudget(q.status(),u"capture-1",inputStore));
    QVERIFY(writesOk);QVERIFY(q.status()["captureActive"].toBool());producer.stop();sender.suspend();
}
void DurableObservationTests::senderSnapshotPriorityRereadsAnOutstandingPage(){
    QTemporaryDir dir;DurableObservationQueue q;QVERIFY(open(q,dir.filePath("snapshot-priority.db")));
    const auto stream=begin(q);QVERIFY(!stream.isEmpty());QSignalSpy stored(&q,&DurableObservationQueue::stored);
    QVector<DurableObservationQueue::Observation> batch;for(quint64 i=1;i<=64;++i)batch.append({point(),i,i*100});
    QVERIFY(q.observeBatch(batch));QTRY_COMPARE(stored.size(),64);const auto original=page(q,stream);QCOMPARE(original.size(),65);
    PowerCommForwarder::Scada::ForwardWelcome welcome;welcome.nodeId="node-1";welcome.instanceId="instance-1";
    welcome.sessionEpoch=7;welcome.maxBatchBytes=1024*1024;welcome.expectedConfigRevisions.insert("project-1","revision-1");
    welcome.negotiatedCapabilities={R::TransportCapability,"recoveryObservationsV1"};QList<QJsonObject> sent;
    PowerCommForwarder::Scada::ManagedObservationSender *active=nullptr;bool intercepted=false;
    // This receiver precedes the sender's receiver: the already issued read
    // completes just after snapshot ownership of the shared socket begins.
    const auto interception=connect(&q,&DurableObservationQueue::pageReady,this,[&](const QString &,const QJsonObject &p){
        if(active&&!intercepted&&!p["records"].toArray().isEmpty()){intercepted=true;active->pauseTransport(true);}});
    PowerCommForwarder::Scada::ManagedObservationSender sender(&q,welcome,"project-1",[&](QByteArrayView bytes){sent.append(QJsonDocument::fromJson(bytes.toByteArray()).object());return true;});active=&sender;
    QTRY_VERIFY(intercepted);disconnect(interception);QTest::qWait(25);QCOMPARE(sent.size(),0);
    QCOMPARE(page(q,stream),original);QCOMPARE(sender.stats()["inFlightFrames"].toInt(),0);
    sender.pauseTransport(false);QTRY_COMPARE(sent.size(),1);QCOMPARE(sent[0]["records"].toArray(),original);
    sender.pauseTransport(true);QVERIFY(sender.acknowledge(R::receipt(sent[0],"checkpoint-paused",66)));
    QTRY_VERIFY(page(q,stream).isEmpty());
    QVERIFY(q.observe(point(),65,6500));QTRY_COMPARE(stored.size(),65);QTest::qWait(25);QCOMPARE(sent.size(),1);
    sender.pauseTransport(false);QTRY_COMPARE(sent.size(),2);
    QCOMPARE(sent[1]["records"].toArray().first().toObject()["sequence"],QJsonValue("66"));
    sender.pauseTransport(true);sender.suspend();sender.pauseTransport(false);
    QVERIFY(q.observe(point(),66,6600));QTRY_COMPARE(stored.size(),66);QTest::qWait(25);QCOMPARE(sent.size(),2);
    QCOMPARE(page(q,stream).size(),2);
}
void DurableObservationTests::senderDeferralPreservesBytesAndOtherCaptures(){
    QTemporaryDir dir;DurableObservationQueue q;QVERIFY(open(q,dir.filePath("deferred.db")));const auto first=begin(q);QSignalSpy stored(&q,&DurableObservationQueue::stored),pruned(&q,&DurableObservationQueue::acknowledged);
    QVERIFY(q.observe(point(),1,100));QTRY_COMPARE(stored.size(),1);q.invalidate();QTRY_VERIFY(!q.status()["captureActive"].toBool());
    const auto original=page(q,first);QVERIFY(!original.isEmpty());
    auto c=context();c["captureId"]="second-capture";c["monotonicEpoch"]="second-epoch";QSignalSpy started(&q,&DurableObservationQueue::captureStarted);
    QVERIFY(q.beginCapture(c,1));QTRY_COMPARE(started.size(),1);const auto second=started[0][0].toString();QVERIFY(q.observe(point(),2,200));QTRY_VERIFY(page(q,second).size()==2);
    PowerCommForwarder::Scada::ForwardWelcome welcome;welcome.nodeId="node-1";welcome.instanceId="instance-1";welcome.sessionEpoch=7;welcome.maxBatchBytes=1024*1024;welcome.expectedConfigRevisions.insert("project-1","revision-1");welcome.negotiatedCapabilities={R::TransportCapability,"recoveryObservationsV1"};
    QList<QJsonObject> sent;PowerCommForwarder::Scada::ManagedObservationSender sender(&q,welcome,"project-1",[&](QByteArrayView bytes){sent.append(QJsonDocument::fromJson(bytes.toByteArray()).object());return true;});
    QTRY_COMPARE(sent.size(),1);QCOMPARE(sent[0]["streamId"],QJsonValue(first));const auto notice=R::deferred(sent[0]);QVERIFY(R::validDeferred(notice));QVERIFY(!R::ack(notice));auto wrong=notice;wrong["sessionEpoch"]="8";QVERIFY(!sender.defer(wrong));
    QVERIFY(sender.defer(notice));QTRY_COMPARE(sent.size(),2);QCOMPARE(sent[1]["streamId"],QJsonValue(second));QVERIFY(sender.defer(notice));QCOMPARE(page(q,first),original);QCOMPARE(pruned.size(),0);
    QVERIFY(sender.acknowledge(R::receipt(sent[1],"published-checkpoint",3)));QTRY_VERIFY(page(q,second).isEmpty());QCOMPARE(page(q,first),original);QCOMPARE(sender.stats()["deferredStreams"].toInt(),1);sender.suspend();
    QList<QJsonObject> retried;welcome.sessionEpoch=8;PowerCommForwarder::Scada::ManagedObservationSender retry(&q,welcome,"project-1",[&](QByteArrayView bytes){retried.append(QJsonDocument::fromJson(bytes.toByteArray()).object());return true;});
    QTRY_COMPARE(retried.size(),1);QCOMPARE(retried[0]["streamId"],QJsonValue(first));QCOMPARE(retried[0]["records"].toArray(),original);retry.suspend();
}
void DurableObservationTests::senderDeferralBudgetIsBounded(){
    QTemporaryDir dir;DurableObservationQueue q;QVERIFY(open(q,dir.filePath("deferred-budget.db")));QSignalSpy started(&q,&DurableObservationQueue::captureStarted),pruned(&q,&DurableObservationQueue::acknowledged);QString first;
    for(int i=0;i<64;++i){auto c=context();c["captureId"]=QStringLiteral("capture-%1").arg(i);c["monotonicEpoch"]=QStringLiteral("epoch-%1").arg(i);QVERIFY(q.beginCapture(c,1));QTRY_COMPARE(started.size(),i+1);if(!i)first=started[0][0].toString();q.invalidate("captureStopped");QTRY_VERIFY(!q.status()["captureActive"].toBool());}
    PowerCommForwarder::Scada::ForwardWelcome welcome;welcome.nodeId="node-1";welcome.instanceId="instance-1";welcome.sessionEpoch=7;welcome.maxBatchBytes=1024*1024;welcome.expectedConfigRevisions.insert("project-1","revision-1");welcome.negotiatedCapabilities={R::TransportCapability,"recoveryObservationsV1"};
    QList<QJsonObject> sent;PowerCommForwarder::Scada::ManagedObservationSender sender(&q,welcome,"project-1",[&](QByteArrayView bytes){sent.append(QJsonDocument::fromJson(bytes.toByteArray()).object());return true;});
    for(int i=0;i<64;++i){QTRY_COMPARE(sent.size(),i+1);QVERIFY(sender.defer(R::deferred(sent[i])));}
    QCOMPARE(pruned.size(),0);QCOMPARE(page(q,first).size(),2);
    // The durable queue itself already caps resident captures at 64. Model a
    // delayed independently verified receipt freeing one head; transport must
    // still enforce its own 64-entry memory budget for the next capture.
    q.acknowledge(first,3,"late-persisted-first-stream");QTRY_COMPARE(pruned.size(),1);
    auto c=context();c["captureId"]="capture-65";c["monotonicEpoch"]="epoch-65";QVERIFY(q.beginCapture(c,1));QTRY_COMPARE(started.size(),65);q.invalidate("captureStopped");QTRY_VERIFY(!q.status()["captureActive"].toBool());
    QTRY_VERIFY(sent.size()>=65);QVERIFY(!sender.defer(R::deferred(sent[64])));QCOMPARE(sender.stats()["deferredStreams"].toInt(),64);QCOMPARE(pruned.size(),1);QCOMPARE(page(q,started[1][0].toString()).size(),2);sender.suspend();
}
void DurableObservationTests::suspendedSenderDrainsOnlyItsOldWindow_data(){QTest::addColumn<bool>("deferred");QTest::newRow("late-durable-ack")<<false;QTest::newRow("late-nondurable-deferral")<<true;}
void DurableObservationTests::suspendedSenderDrainsOnlyItsOldWindow(){
    QFETCH(bool,deferred);QTemporaryDir dir;DurableObservationQueue q;QVERIFY(open(q,dir.filePath("draining.db")));const auto stream=begin(q);
    PowerCommForwarder::Scada::ForwardWelcome welcome;welcome.nodeId="node-1";welcome.instanceId="instance-1";welcome.sessionEpoch=7;welcome.maxBatchBytes=1024*1024;welcome.expectedConfigRevisions.insert("project-1","revision-1");welcome.negotiatedCapabilities={R::TransportCapability,"recoveryObservationsV1"};
    QList<QJsonObject> sent;PowerCommForwarder::Scada::ManagedObservationSender sender(&q,welcome,"project-1",[&](QByteArrayView bytes){sent.append(QJsonDocument::fromJson(bytes.toByteArray()).object());return true;});
    QTRY_COMPARE(sent.size(),1);sender.suspend();
    if(deferred){QVERIFY(sender.defer(R::deferred(sent[0])));QCOMPARE(page(q,stream).size(),1);}
    else{QVERIFY(sender.acknowledge(R::receipt(sent[0],"old-durable-checkpoint",2)));QTRY_VERIFY(page(q,stream).isEmpty());}
    QSignalSpy stored(&q,&DurableObservationQueue::stored);QVERIFY(q.observe(point(),1,100));QTRY_COMPARE(stored.size(),1);QTest::qWait(20);QCOMPARE(sent.size(),1);
    QVERIFY(!sender.acknowledge(R::receipt(sent[0],"cannot-ack-unsent-new-record",3)));QCOMPARE(page(q,stream).size(),deferred?2:1);
}
void DurableObservationTests::senderSendFailureRetainsOriginals(){
    QTemporaryDir dir;DurableObservationQueue q;QVERIFY(open(q,dir.filePath("send-failed.db")));const auto stream=begin(q);
    PowerCommForwarder::Scada::ForwardWelcome welcome;welcome.nodeId="node-1";welcome.instanceId="instance-1";
    welcome.sessionEpoch=7;welcome.maxBatchBytes=1024*1024;welcome.expectedConfigRevisions.insert("project-1","revision-1");welcome.negotiatedCapabilities={R::TransportCapability,"recoveryObservationsV1"};
    QJsonObject attempted;int sends=0;
    PowerCommForwarder::Scada::ManagedObservationSender sender(&q,welcome,"project-1",[&](QByteArrayView bytes){attempted=QJsonDocument::fromJson(bytes.toByteArray()).object();++sends;return false;});
    QSignalSpy failed(&sender,&PowerCommForwarder::Scada::ManagedObservationSender::failed);QTRY_COMPARE(failed.size(),1);
    QVERIFY(!sender.acknowledge(R::receipt(attempted,"unsent",2)));QCOMPARE(page(q,stream).size(),1);QCOMPARE(sends,1);
}
void DurableObservationTests::senderRejectsLegacyTransport(){
    QTemporaryDir dir;DurableObservationQueue q;QVERIFY(open(q,dir.filePath("legacy.db")));const auto stream=begin(q);
    PowerCommForwarder::Scada::ForwardWelcome welcome;welcome.nodeId="node-1";welcome.instanceId="instance-1";
    welcome.sessionEpoch=7;welcome.maxBatchBytes=1024*1024;welcome.expectedConfigRevisions.insert("project-1","revision-1");
    welcome.negotiatedCapabilities={"recoveryObservationsV1"};int sent=0;
    PowerCommForwarder::Scada::ManagedObservationSender sender(&q,welcome,"project-1",[&](QByteArrayView){++sent;return true;});
    QSignalSpy failed(&sender,&PowerCommForwarder::Scada::ManagedObservationSender::failed);QTRY_COMPARE(failed.size(),1);QCOMPARE(sent,0);QCOMPARE(page(q,stream).size(),1);
}
void DurableObservationTests::invalidBatchHasNoPartialDurableObservations(){
    QTemporaryDir dir;DurableObservationQueue q;QVERIFY(open(q,dir.filePath("atomic-batch.db")));
    const auto stream=begin(q);QVERIFY(!stream.isEmpty());
    QVERIFY(q.observeBatch({{point(),1,100},{point(),1,200}}));
    QTRY_VERIFY(!q.status()["captureActive"].toBool());
    const auto rows=page(q,stream);QCOMPARE(rows.size(),2);
    QCOMPARE(rows[1].toObject()["kind"],QJsonValue("gap"));
    QCOMPARE(q.status()["retainedCount"].toInt(),0);
}
void DurableObservationTests::storageFailureRollsBackWholeBatchBeforeGap(){
    QTemporaryDir dir;const auto path=dir.filePath("rollback-batch.db");DurableObservationQueue q;
    QVERIFY(open(q,path));const auto stream=begin(q);QVERIFY(!stream.isEmpty());
    const auto name=QUuid::createUuid().toString();
    {
        auto db=QSqlDatabase::addDatabase("QSQLITE",name);db.setDatabaseName(path);QVERIFY(db.open());
        QSqlQuery fault(db);
        QVERIFY(fault.exec("CREATE TRIGGER reject_second_observation BEFORE INSERT ON recovery_observations "
            "WHEN json_extract(NEW.record_bytes,'$.kind')='observation' "
            "AND json_extract(NEW.record_bytes,'$.storeSequence')='2' "
            "BEGIN SELECT RAISE(ABORT,'test batch failure'); END"));
        fault.finish();db.close();
    }
    QSqlDatabase::removeDatabase(name);
    QSignalSpy stored(&q,&DurableObservationQueue::stored);
    QVERIFY(q.observeBatch({{point(),1,100},{point(),2,200},{point(),3,300}}));
    QTRY_VERIFY(!q.status()["captureActive"].toBool());
    const auto rows=page(q,stream);QCOMPARE(rows.size(),2);
    QCOMPARE(rows[1].toObject()["kind"],QJsonValue("gap"));
    QCOMPARE(rows[1].toObject()["reason"],QJsonValue("storageFailure"));
    QCOMPARE(rows[1].toObject()["sequence"],QJsonValue("2"));
    QCOMPARE(rows[1].toObject()["storeSequence"],QJsonValue("0"));
    QCOMPARE(stored.size(),1);QCOMPARE(q.status()["retainedCount"].toInt(),0);
}
void DurableObservationTests::receiptAndAppendShareAtomicCommit_data(){
    QTest::addColumn<bool>("failInsert");
    QTest::newRow("commit-prune-and-append-together")<<false;
    QTest::newRow("later-insert-rolls-back-earlier-prune")<<true;
}
void DurableObservationTests::receiptAndAppendShareAtomicCommit(){
    QFETCH(bool,failInsert);
    QTemporaryDir dir;const auto path=dir.filePath("receipt-append.db");DurableObservationQueue q;
    QVERIFY(open(q,path));const auto stream=begin(q);QVERIFY(!stream.isEmpty());
    QSignalSpy stored(&q,&DurableObservationQueue::stored),pruned(&q,&DurableObservationQueue::acknowledged);
    QVERIFY(q.observe(point(),1,100));QTRY_COMPARE(stored.size(),1);
    const auto original=page(q,stream);QCOMPARE(original.size(),2);stored.clear();
    if(failInsert){
        const auto name=QUuid::createUuid().toString();
        {auto db=QSqlDatabase::addDatabase("QSQLITE",name);db.setDatabaseName(path);QVERIFY(db.open());
            QSqlQuery fault(db);QVERIFY(fault.exec("CREATE TRIGGER reject_later_member BEFORE INSERT ON recovery_observations "
                "WHEN json_extract(NEW.record_bytes,'$.kind')='observation' AND json_extract(NEW.record_bytes,'$.storeSequence')='3' "
                "BEGIN SELECT RAISE(ABORT,'test receipt append rollback'); END"));fault.finish();db.close();}
        QSqlDatabase::removeDatabase(name);
    }
    q.acknowledge(stream,3,"committed-upstream");
    QVERIFY(q.observeBatch({{point(),2,200},{point(),3,300}}));
    if(failInsert){
        QTRY_VERIFY(!q.status()["captureActive"].toBool());const auto rows=page(q,stream);
        QCOMPARE(rows.size(),3);QCOMPARE(rows[0],original[0]);QCOMPARE(rows[1],original[1]);
        QCOMPARE(rows[2].toObject()["reason"],QJsonValue("storageFailure"));
        QCOMPARE(rows[2].toObject()["sequence"],QJsonValue("3"));
        QCOMPARE(q.status()["retainedCount"].toInt(),1);QCOMPARE(pruned.size(),0);
        QCOMPARE(q.status()["receiptCommits"].toString(),QStringLiteral("0"));
        QCOMPARE(q.status()["combinedReceiptCommits"].toString(),QStringLiteral("0"));
    }else{
        QTRY_COMPARE(stored.size(),2);QCOMPARE(pruned.size(),1);const auto rows=page(q,stream);
        QCOMPARE(rows.size(),2);QCOMPARE(rows[0].toObject()["sequence"],QJsonValue("3"));
        QCOMPARE(rows[1].toObject()["sequence"],QJsonValue("4"));
        QCOMPARE(q.status()["retainedCount"].toInt(),2);
        QCOMPARE(q.status()["receiptCommits"].toString(),QStringLiteral("1"));
        QCOMPARE(q.status()["combinedReceiptCommits"].toString(),QStringLiteral("1"));
    }
}
void DurableObservationTests::capacityAccountingSurvivesReceiptsAndRestart(){
    QTemporaryDir dir;QString stream;const auto path=dir.filePath("accounting.db");
    {
        DurableObservationQueue q({2,1024*1024,256});QVERIFY(open(q,path));stream=begin(q);QVERIFY(!stream.isEmpty());
        QSignalSpy stored(&q,&DurableObservationQueue::stored),ack(&q,&DurableObservationQueue::acknowledged);
        QVERIFY(q.observe(point(),1,100));QVERIFY(q.observe(point(),2,200));QTRY_COMPARE(stored.size(),2);
        QCOMPARE(q.status()["retainedCount"].toInt(),2);QVERIFY(q.status()["retainedBytes"].toString().toLongLong()>0);
        q.acknowledge(stream,3,"prefix-1");QTRY_COMPARE(ack.size(),1);
        QCOMPARE(q.status()["retainedCount"].toInt(),1);
        QVERIFY(q.observe(point(),3,300));QTRY_COMPARE(stored.size(),3);
        QCOMPARE(q.status()["retainedCount"].toInt(),2);
    }
    DurableObservationQueue q({2,1024*1024,256});QVERIFY(open(q,path));
    QCOMPARE(q.status()["retainedCount"].toInt(),2);
    QSignalSpy ack(&q,&DurableObservationQueue::acknowledged);
    q.acknowledge(stream,5,"prefix-2");QTRY_COMPARE(ack.size(),1);
    QCOMPARE(q.status()["retainedCount"].toInt(),0);QCOMPARE(q.status()["retainedBytes"].toString(),QString("0"));
    QVERIFY(!begin(q).isEmpty());
}
void DurableObservationTests::capacityAndInvalidInputCloseCaptureWithGap(){
    QTemporaryDir dir;DurableObservationQueue q({1,1024*1024,256});QVERIFY(open(q,dir.filePath("limited.db")));const auto stream=begin(q);QVERIFY(!stream.isEmpty());
    QSignalSpy stored(&q,&DurableObservationQueue::stored);QVERIFY(q.observe(point(),1,100));QTRY_COMPARE(stored.size(),1);QVERIFY(q.observe(point(),2,101));QTRY_COMPARE(stored.size(),2);
    auto rows=page(q,stream);QCOMPARE(rows.size(),3);QCOMPARE(rows.last().toObject()["reason"].toString(),QString("capacityExceeded"));QVERIFY(!q.status()["captureActive"].toBool());
    const auto next=begin(q);QVERIFY(!next.isEmpty());QVERIFY(q.observe(point(),2,200));QTRY_VERIFY(!q.status()["captureActive"].toBool());
}
void DurableObservationTests::explicitRetentionBudgetKeepsMemoryBoundsAndAccountsPhysicalPages(){
    QTemporaryDir dir;const auto path=dir.filePath("large-retention.db");
    const auto connection=QUuid::createUuid().toString();
    {auto db=QSqlDatabase::addDatabase("QSQLITE",connection);db.setDatabaseName(path);QVERIFY(db.open());
        QSqlQuery query(db);QVERIFY(query.exec("PRAGMA page_size=1024"));
        QVERIFY(query.exec("CREATE TABLE page_size_fixture(value INTEGER)"));query.finish();db.close();}
    QSqlDatabase::removeDatabase(connection);
    DurableObservationQueue::Limits limits;limits.maximumObservations=2097152;limits.maximumBytes=2147483648LL;
    QVERIFY(DurableObservationQueue::validLimits(limits));
    auto invalid=limits;++invalid.maximumObservations;QVERIFY(!DurableObservationQueue::validLimits(invalid));
    invalid=limits;++invalid.maximumBytes;QVERIFY(!DurableObservationQueue::validLimits(invalid));
    invalid=limits;invalid.maximumBytes=65535;QVERIFY(!DurableObservationQueue::validLimits(invalid));
    DurableObservationQueue q(limits);QVERIFY(open(q,path));const auto status=q.status();
    QCOMPARE(status["maximumRetainedObservations"].toInt(),2097152);
    QCOMPARE(status["maximumRetainedBytes"].toString(),QString("2147483648"));
    QCOMPARE(status["maximumPendingWrites"].toInt(),DurableObservationQueue::MaximumPendingObservations);
    QCOMPARE(status["maximumPendingBytes"].toString(),QString::number(DurableObservationQueue::MaximumPendingBytes));
    QCOMPARE(status["maximumDatabaseBytes"].toString().toLongLong(),limits.maximumBytes*2+32LL*1024*1024);
    QVERIFY(!status["retentionOverBudget"].toBool());
    QVERIFY(QFileInfo(path).size()<1024*1024); // a cap does not preallocate the disk budget
}
void DurableObservationTests::capacityGapSurvivesRestartWithoutLosingPrefix(){
    QTemporaryDir dir;const auto path=dir.filePath("capacity-gap-restart.db");QString stream;QJsonArray original;
    {DurableObservationQueue q({1,65536,256});QVERIFY(open(q,path));stream=begin(q);QVERIFY(!stream.isEmpty());
        QSignalSpy stored(&q,&DurableObservationQueue::stored),failed(&q,&DurableObservationQueue::failed);
        QVERIFY(q.observe(point(),1,100));QTRY_COMPARE(stored.size(),1);
        QVERIFY(q.observe(point(),2,200));QTRY_COMPARE(failed.size(),1);
        QCOMPARE(failed[0][0].toString(),QString("OBSERVATION_CAPACITY_EXCEEDED"));
        original=page(q,stream);QCOMPARE(original.size(),3);
        QCOMPARE(original.last().toObject()["reason"],QJsonValue("capacityExceeded"));}
    DurableObservationQueue q({1,65536,256});QVERIFY(open(q,path));QCOMPARE(page(q,stream),original);
    QCOMPARE(q.status()["retainedCount"].toInt(),1);QVERIFY(!q.status()["captureActive"].toBool());
    QSignalSpy ack(&q,&DurableObservationQueue::acknowledged);q.acknowledge(stream,4,"capacity-prefix");
    QTRY_COMPARE(ack.size(),1);QVERIFY(page(q,stream).isEmpty());
}
void DurableObservationTests::smallerRetentionBudgetPreservesBacklog_data(){
    QTest::addColumn<bool>("bytesBind");
    QTest::newRow("record-budget-shrink")<<false;
    QTest::newRow("encoded-byte-budget-shrink")<<true;
}
void DurableObservationTests::smallerRetentionBudgetKeepsExistingDatabasePageHeadroom(){
    QTemporaryDir dir;const auto path=dir.filePath("large-existing-pages.db");
    const auto connection=QUuid::createUuid().toString();
    {auto db=QSqlDatabase::addDatabase("QSQLITE",connection);db.setDatabaseName(path);QVERIFY(db.open());
        QSqlQuery query(db);QVERIFY(query.exec("CREATE TABLE page_budget_fixture(value BLOB)"));
        QVERIFY(query.exec("INSERT INTO page_budget_fixture VALUES(zeroblob(35651584))"));query.finish();db.close();}
    QSqlDatabase::removeDatabase(connection);const auto originalBytes=QFileInfo(path).size();
    QVERIFY(originalBytes>32LL*1024*1024+2*65536);
    {DurableObservationQueue q({4,65536,256});QVERIFY(open(q,path));
        QVERIFY(q.status()["maximumDatabaseBytes"].toString().toLongLong()>=originalBytes+32LL*1024*1024);
        QCOMPARE(q.status()["maximumRetainedBytes"].toString(),QString("65536"));
        QVERIFY(!begin(q).isEmpty());}
    {auto db=QSqlDatabase::addDatabase("QSQLITE",connection);db.setDatabaseName(path);QVERIFY(db.open());
        QSqlQuery query(db);QVERIFY(query.exec("SELECT LENGTH(value) FROM page_budget_fixture"));
        QVERIFY(query.next());QCOMPARE(query.value(0).toLongLong(),35651584LL);query.finish();db.close();}
    QSqlDatabase::removeDatabase(connection);
}
void DurableObservationTests::smallerRetentionBudgetPreservesBacklog(){
    QFETCH(bool,bytesBind);QTemporaryDir dir;const auto path=dir.filePath("retention-shrink.db");QString stream;
    auto large=point();large["value"]=QJsonObject{{"kind","text"},{"value",QString(4096,'x')}};
    QJsonArray original;{
        DurableObservationQueue q({64,1024*1024,256});QVERIFY(open(q,path));stream=begin(q);QVERIFY(!stream.isEmpty());
        QVector<DurableObservationQueue::Observation> input;
        for(quint64 i=1;i<=20;++i)input.append({large,i,i*100});
        QSignalSpy stored(&q,&DurableObservationQueue::stored);QVERIFY(q.observeBatch(input));QTRY_COMPARE(stored.size(),20);
        original=page(q,stream);QCOMPARE(original.size(),21);QVERIFY(q.status()["retainedBytes"].toString().toLongLong()>65536);
    }
    DurableObservationQueue q({bytesBind?64:4,bytesBind?65536:1024*1024,256});QVERIFY(open(q,path));
    QCOMPARE(q.status()["retainedCount"].toInt(),20);QVERIFY(q.status()["retentionOverBudget"].toBool());
    const auto restored=page(q,stream);QCOMPARE(restored.size(),22);
    for(int i=0;i<original.size();++i)QCOMPARE(restored[i],original[i]);
    QCOMPARE(restored.last().toObject()["reason"],QJsonValue("captureStopped"));
    const auto newStream=begin(q);QVERIFY(!newStream.isEmpty());QSignalSpy failed(&q,&DurableObservationQueue::failed);
    QVERIFY(q.observe(point(),1,100));QTRY_COMPARE(failed.size(),1);
    QCOMPARE(failed[0][0].toString(),QString("OBSERVATION_CAPACITY_EXCEEDED"));
    const auto rejected=page(q,newStream);QCOMPARE(rejected.size(),2);
    QCOMPARE(rejected.last().toObject()["reason"],QJsonValue("capacityExceeded"));
    QVERIFY(!q.status()["captureActive"].toBool());QCOMPARE(page(q,stream),restored);
    QSignalSpy ack(&q,&DurableObservationQueue::acknowledged);
    q.acknowledge(stream,restored.last().toObject()["sequence"].toString().toULongLong()+1,"retained-prefix");
    QTRY_COMPARE(ack.size(),1);QCOMPARE(q.status()["retainedCount"].toInt(),0);
    QVERIFY(!q.status()["retentionOverBudget"].toBool());QVERIFY(page(q,stream).isEmpty());
    const auto fresh=begin(q);QVERIFY(!fresh.isEmpty());QSignalSpy stored(&q,&DurableObservationQueue::stored);
    QVERIFY(q.observe(point(),1,100));QTRY_COMPARE(stored.size(),1);
    QCOMPARE(page(q,fresh).size(),2);
}
void DurableObservationTests::processKillCreatesInterruptionGap(){
    QTemporaryDir dir;const auto path=dir.filePath("crash.db");QProcess child;child.setProgram(QCoreApplication::applicationFilePath());child.setArguments({"--crash-writer",path});child.start();QVERIFY(child.waitForStarted(3000));
    QByteArray output;for(int i=0;i<30&&!output.contains('\n');++i){child.waitForReadyRead(100);output+=child.readAllStandardOutput();}const auto stream=QString::fromUtf8(output.trimmed());QVERIFY2(!stream.isEmpty(),child.readAllStandardError());
    child.kill();QVERIFY(child.waitForFinished(3000));DurableObservationQueue q;QVERIFY(open(q,path));const auto rows=page(q,stream);QCOMPARE(rows.size(),3);
    QCOMPARE(rows[1].toObject()["point"].toObject(),point());QCOMPARE(rows[2].toObject()["reason"].toString(),QString("processInterrupted"));QCOMPARE(rows[2].toObject()["sequence"].toString(),QString("3"));QVERIFY(!q.status()["captureActive"].toBool());
}
void DurableObservationTests::stoppedBackupRestorePreservesCompleteEvidence(){
    QTemporaryDir original,restored;QString stream;
    {
        DurableObservationQueue q;QVERIFY(open(q,original.filePath("observations.db")));stream=begin(q);QVERIFY(!stream.isEmpty());
        QSignalSpy stored(&q,&DurableObservationQueue::stored);QVERIFY(q.observe(point(),9,123456789));QTRY_COMPARE(stored.size(),1);
    }
    // Deployment backup stops the service and copies every data file. Restore
    // to a different directory to ensure no original SQLite sidecar is used.
    const auto files=QDir(original.path()).entryList(QDir::Files|QDir::Hidden|QDir::NoDotAndDotDot);QVERIFY(files.contains("observations.db"));
    for(const auto &file:files){QVERIFY(QFile::copy(original.filePath(file),restored.filePath(file)));QFile source(original.filePath(file)),copy(restored.filePath(file));QVERIFY(source.open(QIODevice::ReadOnly));QVERIFY(copy.open(QIODevice::ReadOnly));QCOMPARE(copy.readAll(),source.readAll());}
    {
        DurableObservationQueue q;QVERIFY(open(q,restored.filePath("observations.db")));const auto rows=page(q,stream);QCOMPARE(rows.size(),3);
        QCOMPARE(rows[0].toObject()["reason"].toString(),QString("captureStarted"));QCOMPARE(rows[1].toObject()["point"].toObject(),point());
        QCOMPARE(rows[1].toObject()["storeSequence"].toString(),QString("9"));QCOMPARE(rows[1].toObject()["monotonicNanos"].toString(),QString("123456789"));
        QCOMPARE(rows[2].toObject()["reason"].toString(),QString("captureStopped"));QCOMPARE(rows[2].toObject()["sequence"].toString(),QString("3"));QVERIFY(!q.status()["captureActive"].toBool());
        QSignalSpy ack(&q,&DurableObservationQueue::acknowledged);q.acknowledge(stream,4,"restored-checkpoint");QTRY_COMPARE(ack.size(),1);QVERIFY(page(q,stream).isEmpty());
    }
    DurableObservationQueue q;QVERIFY(open(q,restored.filePath("observations.db")));QVERIFY(page(q,stream).isEmpty());const auto next=begin(q);QVERIFY(!next.isEmpty());QVERIFY(next!=stream);
}
void DurableObservationTests::validationRejectsLossyValuesAndClockForms(){
    auto p=point();QVERIFY(R::point(p));auto v=p["value"].toObject();v["value"]=18446744073709551615.;p["value"]=v;QVERIFY(!R::point(p));
    p=point();v=p["sourceTime"].toObject();v["nanos"]=123;p["sourceTime"]=v;QVERIFY(!R::point(p));
    p=point();p["sourceGeneration"]="01";QVERIFY(!R::point(p));
}
void DurableObservationTests::cursorFencesExactlyTheAcceptedPrefix(){
    QTemporaryDir dir;DurableObservationQueue q;QVERIFY(open(q,dir.filePath("fence.db")));const auto stream=begin(q);QVERIFY(!stream.isEmpty());
    QSignalSpy cursors(&q,&DurableObservationQueue::cursorReady);QVERIFY(q.observe(point(),9,100));QVERIFY(q.requestCursor("fence-1",9,100));QVERIFY(q.observe(point(),10,200));QTRY_COMPARE(cursors.size(),1);
    const auto frozen=cursors[0][1].toJsonObject();QCOMPARE(frozen["streamId"].toString(),stream);QCOMPARE(frozen["nextSequence"].toString(),QString("3"));QCOMPARE(frozen["lastStoreSequence"].toString(),QString("9"));QCOMPARE(frozen["monotonicNanos"].toString(),QString("100"));
    QCOMPARE(page(q,stream).size(),3);q.invalidate();QVERIFY(q.requestCursor("invalid-fence",10,200));QTRY_COMPARE(cursors.size(),2);QVERIFY(cursors[1][1].toJsonObject().contains("errorCode"));
}
void DurableObservationTests::senderDeletesOnlyOnExactDurableReceipt(){
    QTemporaryDir dir;DurableObservationQueue q;QVERIFY(open(q,dir.filePath("sender.db")));const auto stream=begin(q);QVERIFY(!stream.isEmpty());QSignalSpy stored(&q,&DurableObservationQueue::stored);QVERIFY(q.observe(point(),9,100));QTRY_COMPARE(stored.size(),1);
    PowerCommForwarder::Scada::ForwardWelcome welcome;welcome.nodeId="node-1";welcome.instanceId="instance-1";welcome.sessionEpoch=7;welcome.maxBatchBytes=1024*1024;welcome.expectedConfigRevisions.insert("project-1","revision-1");welcome.negotiatedCapabilities.insert("recoveryObservationsV1");welcome.negotiatedCapabilities.insert(R::TransportCapability);
    QList<QJsonObject> sent;PowerCommForwarder::Scada::ManagedObservationSender sender(&q,welcome,"project-1",[&](QByteArrayView bytes){sent.append(QJsonDocument::fromJson(bytes.toByteArray()).object());return true;});
    QTRY_COMPARE(sent.size(),1);QVERIFY(R::batch(sent[0]));auto ack=R::receipt(sent[0],"checkpoint-1",3);auto invalid=ack;invalid["level"]="received";QVERIFY(!sender.acknowledge(invalid));invalid=ack;invalid["sessionEpoch"]="8";QVERIFY(!sender.acknowledge(invalid));QCOMPARE(page(q,stream).size(),2);
    QVERIFY(sender.acknowledge(ack));QTRY_VERIFY(page(q,stream).isEmpty());QVERIFY(sender.acknowledge(ack));
}
void DurableObservationTests::senderUsesLargestPrefixWithinByteBudget(){
    QTemporaryDir dir;DurableObservationQueue q;QVERIFY(open(q,dir.filePath("prefix.db")));
    const auto stream=begin(q);QVERIFY(!stream.isEmpty());QVector<DurableObservationQueue::Observation> batch;
    for(quint64 i=1;i<=64;++i)batch.append({point(),i,i*100});
    QSignalSpy stored(&q,&DurableObservationQueue::stored);QVERIFY(q.observeBatch(batch));QTRY_COMPARE(stored.size(),64);
    const auto rows=page(q,stream);QCOMPARE(rows.size(),65);
    PowerCommForwarder::Scada::ForwardWelcome welcome;welcome.nodeId="node-1";welcome.instanceId="instance-1";
    welcome.sessionEpoch=7;welcome.maxBatchBytes=8192;welcome.expectedConfigRevisions.insert("project-1","revision-1");
    welcome.negotiatedCapabilities.insert("recoveryObservationsV1");welcome.negotiatedCapabilities.insert(R::TransportCapability);QList<QJsonObject> sent;
    PowerCommForwarder::Scada::ManagedObservationSender sender(&q,welcome,"project-1",[&](QByteArrayView bytes){
        sent.append(QJsonDocument::fromJson(bytes.toByteArray()).object());return true;});
    QTRY_VERIFY(!sent.isEmpty());auto wire=sent[0];QVERIFY(R::batch(wire));QVERIFY(R::encode(wire).size()<=8192);
    auto prefix=wire["records"].toArray();QVERIFY(prefix.size()>1&&prefix.size()<rows.size());
    prefix.append(rows[prefix.size()]);wire["records"]=prefix;QVERIFY(R::encode(wire).size()>8192);
}
void DurableObservationTests::v2ClockFenceLinksCursorAndAckedOrigins(){QTemporaryDir dir;DurableObservationQueue q;QVERIFY(open(q,dir.filePath("v2.db")));const auto stream=begin(q,2);QVERIFY(!stream.isEmpty());QSignalSpy stored(&q,&DurableObservationQueue::stored);QVERIFY(q.observe(point(),9,100000000));QVERIFY(q.fence(proof(),9,200000000));QTRY_COMPARE(stored.size(),2);auto rows=page(q,stream);QCOMPARE(rows.size(),3);auto f=rows[2].toObject();QVERIFY(R::record(f));QCOMPARE(f["schemaVersion"],QJsonValue(2));QCOMPARE(f["fence"].toObject()["sources"].toArray()[0].toObject()["lastRawSequence"],QJsonValue("2"));
 QSignalSpy cursors(&q,&DurableObservationQueue::cursorReady);QVERIFY(q.requestCursor("v2-frozen",9,250000000,proof()));QTRY_COMPARE(cursors.size(),1);const auto cursor=cursors[0][1].toJsonObject();QCOMPARE(cursor["nextSequence"],QJsonValue("5"));QCOMPARE(cursor["monotonicNanos"],QJsonValue("250000000"));rows=page(q,stream);QCOMPARE(rows[3].toObject()["fence"].toObject()["previousSequence"],QJsonValue("3"));
 QSignalSpy acknowledged(&q,&DurableObservationQueue::acknowledged);q.acknowledge(stream,5,"checkpoint-2");QTRY_COMPARE(acknowledged.size(),1);QVERIFY(page(q,stream).isEmpty());QVERIFY(q.fence(proof(),9,300000000));QTRY_COMPARE(stored.size(),4);rows=page(q,stream);QCOMPARE(rows.size(),1);QCOMPARE(rows[0].toObject()["fence"].toObject()["previousSequence"],QJsonValue("4"));QCOMPARE(rows[0].toObject()["fence"].toObject()["sources"].toArray()[0].toObject()["lastRawSequence"],QJsonValue("2"));
}
void DurableObservationTests::v2ClockStallExplicitGapAndSenderVersion(){QTemporaryDir dir;DurableObservationQueue q;QVERIFY(open(q,dir.filePath("v2-gap.db")));const auto stream=begin(q,2);QSignalSpy stored(&q,&DurableObservationQueue::stored);QVERIFY(q.observe(point(),9,100000000));QVERIFY(q.fence(proof(),9,200000000));QTRY_COMPARE(stored.size(),2);
 PowerCommForwarder::Scada::ForwardWelcome welcome;welcome.nodeId="node-1";welcome.instanceId="instance-1";welcome.sessionEpoch=7;welcome.maxBatchBytes=1024*1024;welcome.expectedConfigRevisions.insert("project-1","revision-1");welcome.negotiatedCapabilities={R::TransportCapability,"recoveryObservationsV1","recoveryObservationsV2"};QList<QJsonObject> sent;PowerCommForwarder::Scada::ManagedObservationSender sender(&q,welcome,"project-1",[&](QByteArrayView b){sent.append(QJsonDocument::fromJson(b.toByteArray()).object());return true;});QTRY_COMPARE(sent.size(),1);QCOMPARE(sent[0]["schemaVersion"],QJsonValue(2));auto wrong=R::receipt(sent[0],"checkpoint-2",4);wrong["schemaVersion"]=1;QVERIFY(!sender.acknowledge(wrong));sender.suspend();
 QVERIFY(q.observe(point(),10,1200000001));QTRY_VERIFY(!q.status()["captureActive"].toBool());const auto rows=page(q,stream);QCOMPARE(rows.size(),4);QCOMPARE(rows.last().toObject()["kind"],QJsonValue("gap"));QCOMPARE(rows.last().toObject()["reason"],QJsonValue("sourceDiscontinuity"));QCOMPARE(rows.last().toObject()["schemaVersion"],QJsonValue(2));
}
void DurableObservationTests::newTransportArchivesV2BacklogWithoutEnablingLiveMono(){
    QTemporaryDir dir;DurableObservationQueue q;QVERIFY(open(q,dir.filePath("unsupported-peer.db")));
    const auto stream=begin(q,2);QVERIFY(!stream.isEmpty());QSignalSpy stored(&q,&DurableObservationQueue::stored),deleted(&q,&DurableObservationQueue::acknowledged);
    QVERIFY(q.observe(point(),9,100000000));QVERIFY(q.fence(proof(),9,200000000));QTRY_COMPARE(stored.size(),2);
    q.invalidate();QTRY_COMPARE(stored.size(),3);QVERIFY(!q.status()["captureActive"].toBool());
    const auto original=page(q,stream);QCOMPARE(original.size(),4);
    const auto originalBytes=QJsonDocument(original).toJson(QJsonDocument::Compact);
    PowerCommForwarder::Scada::ForwardWelcome welcome;welcome.nodeId="node-1";welcome.instanceId="instance-1";welcome.sessionEpoch=7;
    welcome.maxBatchBytes=1024*1024;welcome.expectedConfigRevisions.insert("project-1","revision-1");welcome.negotiatedCapabilities={R::TransportCapability,"recoveryObservationsV1"};
    QList<QJsonObject> sent;
    PowerCommForwarder::Scada::ManagedObservationSender v1(&q,welcome,"project-1",[&](QByteArrayView b){sent.append(QJsonDocument::fromJson(b.toByteArray()).object());return true;});
    QSignalSpy failed(&v1,&PowerCommForwarder::Scada::ManagedObservationSender::failed);
    QTRY_COMPARE(sent.size(),1);QVERIFY(R::batch(sent[0]));QCOMPARE(sent[0]["schemaVersion"],QJsonValue(2));
    QCOMPARE(QJsonDocument(sent[0]["records"].toArray()).toJson(QJsonDocument::Compact),originalBytes);
    const auto receipt=R::receipt(sent[0],"checkpoint-v2",5);auto wrong=receipt;wrong["sessionEpoch"]="8";
    QVERIFY(!v1.acknowledge(wrong));QCOMPARE(deleted.size(),0);
    QCOMPARE(QJsonDocument(page(q,stream)).toJson(QJsonDocument::Compact),originalBytes);
    QVERIFY(v1.acknowledge(receipt));QTRY_COMPARE(deleted.size(),1);QVERIFY(page(q,stream).isEmpty());QCOMPARE(failed.size(),0);

}
void DurableObservationTests::schema1DatabaseMigratesWithoutRelabeling(){QTemporaryDir dir;const auto path=dir.filePath("old.db");const auto name=QUuid::createUuid().toString();{auto db=QSqlDatabase::addDatabase("QSQLITE",name);db.setDatabaseName(path);QVERIFY(db.open());QSqlQuery q(db);QVERIFY(q.exec("CREATE TABLE recovery_observation_streams(stream_id TEXT PRIMARY KEY,context_bytes BLOB NOT NULL,next_sequence INTEGER NOT NULL,ack_next_sequence INTEGER NOT NULL DEFAULT 1,checkpoint_id TEXT,last_store_sequence TEXT NOT NULL,last_monotonic_nanos TEXT NOT NULL,unclean INTEGER NOT NULL)"));QVERIFY(q.exec("CREATE TABLE recovery_observations(stream_id TEXT NOT NULL REFERENCES recovery_observation_streams(stream_id),sequence INTEGER NOT NULL,record_bytes BLOB NOT NULL,record_sha256 TEXT NOT NULL,payload_bytes INTEGER NOT NULL,PRIMARY KEY(stream_id,sequence))"));QVERIFY(q.exec("PRAGMA user_version=1"));QJsonObject record{{"schemaVersion",1},{"streamId","old-stream"},{"sequence","1"},{"context",context()},{"kind","gap"},{"storeSequence","0"},{"monotonicNanos","0"},{"point",QJsonValue::Null},{"reason","captureStarted"}};const auto bytes=R::encode(record);q.prepare("INSERT INTO recovery_observation_streams VALUES('old-stream',?,2,1,NULL,'0','0',1)");q.addBindValue(R::encode(context()));QVERIFY(q.exec());q.prepare("INSERT INTO recovery_observations VALUES('old-stream',1,?,?,?)");q.addBindValue(bytes);q.addBindValue(R::digest(record));q.addBindValue(bytes.size());QVERIFY(q.exec());q.finish();db.close();}QSqlDatabase::removeDatabase(name);DurableObservationQueue q;QVERIFY(open(q,path));const auto rows=page(q,"old-stream");QCOMPARE(rows.size(),2);QCOMPARE(rows[0].toObject()["schemaVersion"],QJsonValue(1));QCOMPARE(rows[1].toObject()["schemaVersion"],QJsonValue(1));QCOMPARE(rows[1].toObject()["reason"],QJsonValue("processInterrupted"));QVERIFY(!rows[1].toObject().contains("fence"));QVERIFY(!begin(q,2).isEmpty());}
int main(int argc,char **argv){QCoreApplication app(argc,argv);if(app.arguments().size()==3&&app.arguments()[1]=="--crash-writer"){
    DurableObservationQueue q;QObject::connect(&q,&DurableObservationQueue::ready,&app,[&](bool ok){if(!ok){app.exit(2);return;}q.beginCapture(context());});
    QObject::connect(&q,&DurableObservationQueue::captureStarted,&app,[&](const QString &){q.observe(point(),9,123456789);});
    QObject::connect(&q,&DurableObservationQueue::stored,&app,[&](const QString &id,quint64 n){if(n==2){std::printf("%s\n",id.toUtf8().constData());std::fflush(stdout);}});
    q.open(app.arguments()[2]);QTimer::singleShot(15000,&app,[&]{app.exit(3);});return app.exec();}
    DurableObservationTests tests;return QTest::qExec(&tests,argc,argv);}
#include "durable_observation_queue_tests.moc"
