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
    void replayPacingOnlyForDeepCurrentBacklogs() {
        PowerCommForwarder::Scada::ObservationReplayPacer pace;
        constexpr auto group = R::MaximumGroupRecords;
        pace.observe(0, 500, 32 * group - 1, 32 * group, true);
        QVERIFY(!pace.active());
        pace.observe(0, 199, 100 * group, 100 * group, true);
        QVERIFY(!pace.active());
        pace.observe(0, 200, 100 * group, 100 * group, false);
        QVERIFY(!pace.active());
        pace.observe(0, 200, 100 * group, 100 * group, true);
        QVERIFY(pace.active());
        pace.sent(10, R::MaximumBatchRecords);
        pace.sent(15, R::MaximumBatchRecords - 1);
        QCOMPARE(pace.waitMilliseconds(20), 0);
        pace.sent(25, 1);
        QCOMPARE(pace.waitMilliseconds(30), 220);
        QCOMPARE(pace.waitMilliseconds(250), 0);
        pace.sent(1000, R::MaximumBatchRecords);
        pace.sent(1010, R::MaximumBatchRecords);
        QCOMPARE(pace.waitMilliseconds(1010), 240);
        pace.observe(1020, 100, 20 * group, 20 * group, true);
        QVERIFY(pace.active());
        pace.observe(1040, 100, 4 * group, 4 * group, true);
        QCOMPARE(pace.waitMilliseconds(1040), 0);
        QVERIFY(!pace.active());
    }
    void replayPacingReleasesWindowWhenDrainSlowsOrBudgetTightens() {
        PowerCommForwarder::Scada::ObservationReplayPacer pace;
        constexpr auto group = R::MaximumGroupRecords;
        pace.observe(0, 210, 100 * group, 100 * group, true);
        pace.observe(4000, 240, 95 * group, 95 * group, true);
        QVERIFY(pace.active());
        // The sent cursor advanced one group, but most of it is in flight.
        pace.observe(8000, 110, 94 * group, 95 * group - R::MaximumBatchRecords, true);
        QVERIFY(!pace.active());
        pace.observe(22999, 1200, 98 * group, 98 * group, true);
        QVERIFY(!pace.active());
        pace.observe(23000, 210, 99 * group, 99 * group, true);
        QVERIFY(pace.active());
        pace.observe(23100, 300, 99 * group, 99 * group, false);
        QVERIFY(!pace.active());
    }
    void replayPacingIncludesReadsAndBoundsAcceleration() {
        PowerCommForwarder::Scada::ObservationReplayPacer pace;
        constexpr auto group = R::MaximumGroupRecords;
        pace.observe(0, 200, 100 * group, 100 * group, true);
        QCOMPARE(pace.intervalMilliseconds(), 250);
        pace.readStarted(100);
        pace.sent(145, R::MaximumBatchRecords);
        pace.readStarted(150);
        pace.sent(185, R::MaximumBatchRecords);
        QCOMPARE(pace.waitMilliseconds(185), 165);
        QCOMPARE(pace.waitMilliseconds(350), 0);
        // Count receipt samples, not distinct sends. Eight valid ACKs per
        // window allow a step up; two high-latency ACKs hold it back.
        const auto sample = [&](int index, int slow) {
            for (int i = 1; i <= 8; ++i) {
                const auto backlog = 100 * group - (8 * index + i) * R::MaximumBatchRecords;
                pace.observe(4000 * index + i * 500, i <= slow ? 250 : 120, backlog, backlog, true);
            }
        };
        sample(0, 0);
        QCOMPARE(pace.intervalMilliseconds(), 235);
        sample(1, 1);
        QCOMPARE(pace.intervalMilliseconds(), 220);
        sample(2, 0);
        QCOMPARE(pace.intervalMilliseconds(), 220);
        pace.readStarted(12000);
        pace.sent(12050, R::MaximumBatchRecords);
        pace.readStarted(12055);
        pace.sent(12080, R::MaximumBatchRecords);
        QCOMPARE(pace.waitMilliseconds(12080), 140);
        sample(3, 2);
        QCOMPARE(pace.intervalMilliseconds(), 250);
        sample(4, 0);
        QCOMPARE(pace.intervalMilliseconds(), 235);
        pace.observe(20700, 600, 90 * group, 90 * group, true);
        QCOMPARE(pace.intervalMilliseconds(), 250);
        // A single stalled commit backs off without releasing an unpaced burst.
        pace.observe(24000, 350, 91 * group, 91 * group, true);
        QVERIFY(pace.active());
        pace.observe(28000, 800, 92 * group, 92 * group, true);
        QVERIFY(!pace.active());
        QVERIFY(!pace.needsSample(42999, 800));
        QVERIFY(pace.needsSample(43000, 800));
    }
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
    void passiveCheckpointDoesNotWaitForReaders();
    void finishPreservesAlreadyAcceptedRowsWithoutReceipt();
    void durableIdentityTypesAndReceipt();
    void batchesCommitBeforeReceiptsAndFenceExactPrefixes();
    void queuedAppendsPreserveBatchPrefixes_data();
    void queuedAppendsPreserveBatchPrefixes();
    void pressureGroupsStayBounded_data();
    void pressureGroupsStayBounded();
    void deepBacklogCoalescesOnlyBeforeCursor();
    void invalidBatchHasNoPartialDurableObservations();
    void storageFailureRollsBackWholeBatchBeforeGap_data();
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
    void pendingOverflowPreservesAcceptedPrefix();
    void sealedPrefixBoundaries_data();
    void sealedPrefixBoundaries();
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
void DurableObservationTests::passiveCheckpointDoesNotWaitForReaders()
{
    QTemporaryDir dir;
    const auto path=dir.filePath("pinned.db");
    DurableObservationQueue queue;
    QVERIFY(open(queue,path));
    const auto stream=begin(queue);
    QVERIFY(!stream.isEmpty());
    QVERIFY(queue.status()["walCheckpointActive"].toBool());
    const auto connection=QUuid::createUuid().toString();
    {
        // Pin the initial page in another connection. The checkpointer
        // must return partial progress and let the writer keep committing.
        auto reader=QSqlDatabase::addDatabase("QSQLITE",connection);
        reader.setDatabaseName(path);
        QVERIFY(reader.open());
        QVERIFY(reader.transaction());
        QSqlQuery query(reader);
        QVERIFY(query.exec("SELECT COUNT(*) FROM recovery_observations"));
        QVERIFY(query.next());
        QCOMPARE(query.value(0).toInt(),1);
        query.finish();
        const auto value=point();
        quint64 sequence=0;
        for(int group=0;group<6;++group){
            QVector<DurableObservationQueue::Observation> batch;
            for(int i=0;i<640;++i){
                ++sequence;
                batch.append({value,sequence,sequence*100});
            }
            QVERIFY(queue.observeBatch(std::move(batch)));
        }
        QTRY_COMPARE_WITH_TIMEOUT(queue.status()["retainedCount"].toInteger(),3840,20000);
        QTRY_VERIFY_WITH_TIMEOUT(queue.status()["walCheckpointIncomplete"].toString().toInt()>0,10000);
        QCOMPARE(queue.status()["walCheckpointFailures"].toString(),QStringLiteral("0"));
        QVERIFY(query.exec("SELECT COUNT(*) FROM recovery_observations"));
        QVERIFY(query.next());
        QCOMPARE(query.value(0).toInt(),1);
        query.finish();
        QVERIFY(reader.rollback());
        reader.close();
    }
    QSqlDatabase::removeDatabase(connection);
    QSignalSpy pruned(&queue,&DurableObservationQueue::acknowledged);
    queue.acknowledge(stream,3802,"checkpoint-1");
    QTRY_COMPARE_WITH_TIMEOUT(pruned.size(),1,10000);
    QCOMPARE(queue.status()["retainedCount"].toInteger(),40);
    const auto retainedBytes=queue.status()["retainedBytes"].toString().toLongLong();
    QVERIFY(retainedBytes>0);
    QVERIFY(queue.closeForMaintenance());
    QVERIFY(!queue.status()["walCheckpointActive"].toBool());
    QVERIFY(!queue.status()["walCheckpointBusy"].toBool());
    QVERIFY(!queue.status()["ready"].toBool());
    DurableObservationQueue restored;
    QVERIFY(open(restored,path));
    QCOMPARE(restored.status()["retainedCount"].toInteger(),40);
    QCOMPARE(restored.status()["retainedBytes"].toString().toLongLong(),retainedBytes);
    const auto rows=page(restored,stream);
    QCOMPARE(rows.size(),41);
    QCOMPARE(rows.first().toObject()["sequence"].toString(),QStringLiteral("3802"));
    QCOMPARE(rows.last().toObject()["reason"].toString(),QStringLiteral("captureStopped"));
}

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
void DurableObservationTests::queuedAppendsPreserveBatchPrefixes_data(){
    QTest::addColumn<QString>("failure");
    QTest::newRow("four-batches-and-cursor")<<QString{};
    QTest::newRow("later-bad-sequence")<<QStringLiteral("sourceDiscontinuity");
    QTest::newRow("later-retention-limit")<<QStringLiteral("capacityExceeded");
    QTest::newRow("later-insert-rolls-back-receipt")<<QStringLiteral("storageFailure");
}
void DurableObservationTests::queuedAppendsPreserveBatchPrefixes(){
    QFETCH(QString,failure);
    QTemporaryDir dir;
    const auto path=dir.filePath("queued-appends.db");
    QSemaphore entered,release;
    std::atomic_int firstGroupNext{0},commits{0},stored{0};
    DurableObservationQueue::Limits limits;
    if(failure=="capacityExceeded")limits.maximumObservations=1024;
    DurableObservationQueue q(limits);
    QVERIFY(open(q,path));const auto stream=begin(q);QVERIFY(!stream.isEmpty());
    if(failure=="storageFailure"){
        const auto name=QUuid::createUuid().toString();
        {auto db=QSqlDatabase::addDatabase("QSQLITE",name);db.setDatabaseName(path);QVERIFY(db.open());
            QSqlQuery sql(db);
            QVERIFY(sql.exec("CREATE TRIGGER reject_second_batch BEFORE INSERT ON recovery_observations "
                "WHEN json_extract(NEW.record_bytes,'$.kind')='observation' AND json_extract(NEW.record_bytes,'$.storeSequence')='1026' "
                "BEGIN SELECT RAISE(ABORT,'reject second batch'); END"));}
        QSqlDatabase::removeDatabase(name);
    }
    QSignalSpy cursors(&q,&DurableObservationQueue::cursorReady),acks(&q,&DurableObservationQueue::acknowledged);
    QObject::connect(&q,&DurableObservationQueue::recordsCommitted,&q,[&]{++commits;},Qt::DirectConnection);
    QObject::connect(&q,&DurableObservationQueue::stored,&q,[&](const QString &,quint64 sequence){
        ++stored;
        if(sequence==2){entered.release();release.acquire();}
        if(sequence==3)firstGroupNext=q.status()["nextSequence"].toString().toInt();
    },Qt::DirectConnection);
    QVector<DurableObservationQueue::Observation> batch;
    for(quint64 i=2;i<=1025;++i)batch.append({point(),i,i*100});
    QVERIFY(q.observe(point(),1,100));
    const bool blocked=entered.tryAcquire(1,3000);
    // Keep the writer inside the first durable notification until every
    // operation is enqueued. Never leave it blocked on an assertion failure.
    q.acknowledge(stream,3,"confirmed-prefix");
    bool queued=q.observeBatch(std::move(batch))&&q.observe(point(),failure=="sourceDiscontinuity"?1025:1026,102600);
    if(failure.isEmpty()){
        for(quint64 i=1027;i<=1029;++i)queued=queued&&q.observe(point(),i,i*100);
        queued=queued&&q.requestCursor("group-cursor",1029,102900)&&q.observe(point(),1030,103000);
    }
    release.release();
    QVERIFY(blocked);QVERIFY(queued);
    QTRY_COMPARE(q.status()["pendingWrites"].toInt(),0);
    QCOMPARE(q.status()["pendingBytes"].toString(),QStringLiteral("0"));
    QCOMPARE(acks.size(),1);
    if(failure.isEmpty()){
        QCOMPARE(firstGroupNext.load(),1030); // 1024 + 3, fifth batch still outside
        QCOMPARE(cursors.size(),1);
        QCOMPARE(cursors[0][1].toJsonObject()["nextSequence"].toString(),QStringLiteral("1031"));
        QCOMPARE(q.status()["nextSequence"].toString(),QStringLiteral("1032"));
        QCOMPARE(q.status()["retainedCount"].toInt(),1029);
        QCOMPARE(q.status()["committedBatches"].toString(),QStringLiteral("7"));
        QCOMPARE(commits.load(),7);QCOMPARE(stored.load(),1030);
    }else{
        QCOMPARE(firstGroupNext.load(),1027);
        QCOMPARE(q.status()["retainedCount"].toInt(),1024);
        QCOMPARE(q.status()["committedBatches"].toString(),QStringLiteral("2"));
        QCOMPARE(commits.load(),3);QCOMPARE(stored.load(),1026); // includes closing gap
        QSignalSpy pageReady(&q,&DurableObservationQueue::pageReady);
        q.requestPage("tail",stream,1026);
        QTRY_COMPARE(pageReady.size(),1);
        const auto tail=pageReady[0][1].toJsonObject()["records"].toArray();
        QCOMPARE(tail.size(),1);QCOMPARE(tail.first().toObject()["reason"].toString(),failure);
    }
}
void DurableObservationTests::deepBacklogCoalescesOnlyBeforeCursor(){
    QTemporaryDir dir;
    QSemaphore entered,release;
    DurableObservationQueue q;
    QVERIFY(open(q,dir.filePath("deep.db")));
    QSignalSpy cursor(&q,&DurableObservationQueue::cursorReady);
    QSignalSpy failure(&q,&DurableObservationQueue::failed);
    QObject::connect(&q,&DurableObservationQueue::stored,&q,[&](const QString &,quint64 seq){
        if(seq==1){entered.release();release.acquire();}
    },Qt::DirectConnection);
    QVERIFY(q.beginCapture(context()));
    const bool held=entered.tryAcquire(1,5000);
    const auto value=point();
    quint64 index=0;
    const auto submit=[&]{
        QVector<DurableObservationQueue::Observation> batch;
        for(int i=0;i<1024;++i){
            ++index;
            batch.append({value,index,100*index});
        }
        return q.observeBatch(std::move(batch));
    };
    bool ok=held;
    // Three normal groups, one full 8192-row group, then a partial
    // backlog group that cannot consume anything after the cursor.
    for(int i=0;i<22;++i)ok=ok&&submit();
    ok=ok&&q.requestCursor("deep-cursor",index,100*index);
    const auto frontier=index+2;
    for(int i=0;i<4;++i)ok=ok&&submit();
    const auto charged=q.status();
    release.release();
    QVERIFY(ok);
    QCOMPARE(charged["pendingWrites"].toInt(),26*1024);
    QVERIFY(charged["pendingBytes"].toString().toLongLong()<=DurableObservationQueue::MaximumPendingBytes);
    QTRY_COMPARE_WITH_TIMEOUT(cursor.size(),1,30000);
    QCOMPARE(cursor[0][1].toJsonObject()["nextSequence"].toString(),QString::number(frontier));
    QTRY_COMPARE_WITH_TIMEOUT(q.status()["pendingWrites"].toInt(),0,30000);
    const auto done=q.status();
    QCOMPARE(done["peakCommitRows"].toInt(),8192);
    QCOMPARE(done["backlogCommits"].toString(),QStringLiteral("1"));
    QCOMPARE(done["committedBatches"].toString(),QStringLiteral("26"));
    QCOMPARE(done["nextSequence"].toString(),QString::number(index+2));
    QCOMPARE(done["retainedCount"].toInt(),26*1024);
    QCOMPARE(done["pendingBytes"].toString(),QStringLiteral("0"));
    QVERIFY(failure.isEmpty());
}

void DurableObservationTests::pressureGroupsStayBounded_data(){
    QTest::addColumn<int>("batchSize");
    QTest::addColumn<int>("textSize");
    QTest::addColumn<int>("firstGroup");
    QTest::newRow("row-budget")<<747<<0<<5;
    QTest::newRow("batch-budget")<<640<<0<<6;
    QTest::newRow("encoded-byte-budget")<<640<<650<<1;
}
void DurableObservationTests::pressureGroupsStayBounded(){
    QFETCH(int,batchSize);QFETCH(int,textSize);QFETCH(int,firstGroup);
    QTemporaryDir dir;
    QSemaphore entered,release;
    std::atomic_int firstNext{0};
    DurableObservationQueue q;QVERIFY(open(q,dir.filePath("pressure.db")));
    QVERIFY(!begin(q).isEmpty());
    auto p=point();
    if(textSize)p["value"]=QJsonObject{{"kind","text"},{"value",QString(textSize,'a')}};
    QObject::connect(&q,&DurableObservationQueue::stored,&q,[&](const QString &,quint64 sequence){
        if(sequence==2){entered.release();release.acquire();}
        if(sequence==1026)firstNext=q.status()["nextSequence"].toString().toInt();
    },Qt::DirectConnection);
    quint64 next=1;
    auto submit=[&](int count,const QJsonObject &value){
        QVector<DurableObservationQueue::Observation> batch;
        for(int i=0;i<count;++i,++next)batch.append({value,next,100*next});
        return q.observeBatch(std::move(batch));
    };
    QVERIFY(submit(1024,point()));
    const bool blocked=entered.tryAcquire(1,3000);
    bool admitted=true;
    for(int n=0;n<7;++n)admitted=admitted&&submit(batchSize,p);
    release.release();
    QVERIFY(blocked&&admitted);
    QTRY_COMPARE(q.status()["pendingWrites"].toInt(),0);
    QCOMPARE(firstNext.load(),1026+firstGroup*batchSize);
    QCOMPARE(q.status()["committedBatches"],QJsonValue("8"));
    QCOMPARE(q.status()["retainedCount"].toInt(),1024+7*batchSize);
    QCOMPARE(q.status()["pendingBytes"],QJsonValue("0"));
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
    QCOMPARE(budget["firstPendingRejection"].toObject()["limit"],QJsonValue("bytes"));
    QTRY_COMPARE(q.status()["pendingWrites"].toInt(),0);QCOMPARE(q.status()["pendingBytes"].toString(),QString("0"));
    QTRY_VERIFY(!q.status()["captureActive"].toBool());
}
void DurableObservationTests::sealedPrefixBoundaries_data(){
    QTest::addColumn<QString>("boundary");
    QTest::newRow("new-capture-before-drain")<<QStringLiteral("capacityExceeded");
    QTest::newRow("receipt-flush-error")<<QStringLiteral("storageFailure");
    QTest::newRow("regressing-fence")<<QStringLiteral("sourceDiscontinuity");
}
void DurableObservationTests::sealedPrefixBoundaries(){
    QFETCH(QString,boundary);
    const bool restart=boundary=="capacityExceeded",badReceipt=boundary=="storageFailure";
    QTemporaryDir dir;
    QSemaphore entered,release;
    DurableObservationQueue q({badReceipt?2:128,1024*1024,4});
    QVERIFY(open(q,dir.filePath("pending-boundaries.db")));
    const auto stream=begin(q,badReceipt||restart?1:2);QVERIFY(!stream.isEmpty());
    QSignalSpy started(&q,&DurableObservationQueue::captureStarted),pruned(&q,&DurableObservationQueue::acknowledged);
    QObject::connect(&q,&DurableObservationQueue::stored,&q,[&,stream](const QString &id,quint64 sequence){
        if(id==stream&&sequence==2){entered.release();release.acquire();}
    },Qt::DirectConnection);
    QVERIFY(q.observe(point(),1,100));
    const bool blocked=entered.tryAcquire(1,3000);
    if(badReceipt)q.acknowledge(stream,100,"invalid-receipt");
    const bool queued=(badReceipt?q.observeBatch({{point(),2,200},{point(),3,300}}):
                       restart?q.observe(point(),2,200):q.fence(proof(),0,200))&&q.observe(point(),4,400);
    const bool overflow=!q.observeBatch({{point(),5,500},{point(),6,600}});
    q.invalidate();
    auto ctx=context();ctx["captureId"]="capture-2";
    const bool resumed=!restart||(q.beginCapture(ctx)&&q.observe(point(),7,700));
    release.release();
    QVERIFY(blocked&&queued&&overflow&&resumed);
    const auto rows=page(q,stream);
    QCOMPARE(rows.size(),restart?5:3);
    QCOMPARE(rows.last().toObject()["reason"].toString(),boundary);
    QCOMPARE(rows.last().toObject()["storeSequence"].toString(),restart?QString("4"):QString("1"));
    QCOMPARE(pruned.size(),0);
    if(restart){
        QTRY_COMPARE(started.size(),1);
        const auto fresh=page(q,started.at(0).first().toString());
        QCOMPARE(fresh.size(),2);
        QCOMPARE(fresh.last().toObject()["storeSequence"],QJsonValue("7"));
        QVERIFY(q.status()["captureActive"].toBool());
    }else QVERIFY(!q.status()["captureActive"].toBool());
}
void DurableObservationTests::pendingOverflowPreservesAcceptedPrefix(){
    QTemporaryDir dir;
    QSemaphore entered,release;
    DurableObservationQueue q({128,1024*1024,3});
    QVERIFY(open(q,dir.filePath("pending-prefix.db")));
    const auto stream=begin(q);QVERIFY(!stream.isEmpty());
    QSignalSpy pruned(&q,&DurableObservationQueue::acknowledged),failed(&q,&DurableObservationQueue::failed);
    QObject::connect(&q,&DurableObservationQueue::stored,&q,[&,stream](const QString &id,quint64 sequence){
        if(id==stream&&sequence==2){entered.release();release.acquire();}
    },Qt::DirectConnection);
    // The service invalidates capture synchronously on an admission failure.
    QObject::connect(&q,&DurableObservationQueue::failed,&q,[&]{q.invalidate();},Qt::DirectConnection);
    QVERIFY(q.observe(point(),1,100));
    const bool blocked=entered.tryAcquire(1,3000);
    const bool admitted=q.observeBatch({{point(),2,200},{point(),3,300}});
    const bool refused=!q.observeBatch({{point(),4,400},{point(),5,500}});
    const bool sealed=!q.observe(point(),6,600);
    const auto atLimit=q.status();
    release.release();
    QVERIFY(blocked&&admitted&&refused&&sealed);
    QCOMPARE(failed.size(),1);
    QCOMPARE(failed.at(0).first().toString(),QStringLiteral("OBSERVATION_PENDING_LIMIT"));
    QVERIFY(!atLimit["captureActive"].toBool());
    const auto first=atLimit["firstPendingRejection"].toObject();
    QCOMPARE(first["limit"],QJsonValue("writes"));
    QCOMPARE(first["writerPhase"],QJsonValue("notify"));
    QCOMPARE(first["pendingWrites"].toInt(),3);
    QCOMPARE(first["maximumPendingWrites"].toInt(),3);
    QCOMPARE(first["pendingBytes"],atLimit["pendingBytes"]);
    QCOMPARE(first["incomingWrites"].toInt(),2);
    QCOMPARE(first["incomingBytes"].toString().toLongLong(),2*(R::encode(point()).size()+1024));
    const auto rows=page(q,stream);QCOMPARE(rows.size(),5);
    for(int i=1;i<=3;++i)QCOMPARE(rows.at(i).toObject()["storeSequence"].toString(),QString::number(i));
    QCOMPARE(rows.last().toObject()["reason"],QJsonValue("capacityExceeded"));
    QCOMPARE(rows.last().toObject()["storeSequence"],QJsonValue("3"));
    QCOMPARE(q.status()["pendingWrites"].toInt(),0);
    QCOMPARE(q.status()["pendingBytes"],QJsonValue("0"));
    QCOMPARE(pruned.size(),0);
    QVERIFY(!begin(q).isEmpty());QVERIFY(q.observe(point(),7,700));
    QTRY_COMPARE(q.status()["retainedCount"].toInt(),4);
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
void DurableObservationTests::storageFailureRollsBackWholeBatchBeforeGap_data(){
    QTest::addColumn<bool>("ignore");
    QTest::newRow("abort-first-statement")<<false;
    QTest::newRow("skip-row-in-second-statement")<<true;
}
void DurableObservationTests::storageFailureRollsBackWholeBatchBeforeGap(){
    QFETCH(bool,ignore);
    QTemporaryDir dir;const auto path=dir.filePath("rollback-batch.db");DurableObservationQueue q;
    QVERIFY(open(q,path));const auto stream=begin(q);QVERIFY(!stream.isEmpty());
    const auto name=QUuid::createUuid().toString();
    {
        auto db=QSqlDatabase::addDatabase("QSQLITE",name);db.setDatabaseName(path);QVERIFY(db.open());
        QSqlQuery fault(db);
        QVERIFY(fault.exec(QStringLiteral("CREATE TRIGGER reject_observation BEFORE INSERT ON recovery_observations "
            "WHEN json_extract(NEW.record_bytes,'$.kind')='observation' "
            "AND json_extract(NEW.record_bytes,'$.storeSequence')='%1' "
            "BEGIN SELECT RAISE(%2); END").arg(ignore?65:2).arg(ignore?"IGNORE":"ABORT,'test batch failure'")));
        fault.finish();db.close();
    }
    QSqlDatabase::removeDatabase(name);
    QSignalSpy stored(&q,&DurableObservationQueue::stored);
    QVector<DurableObservationQueue::Observation> batch;
    for(quint64 i=1;i<=66;++i)batch.append({point(),i,i*100});
    QVERIFY(q.observeBatch(std::move(batch)));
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
    invalid=limits;++invalid.maximumPendingWrites;QVERIFY(!DurableObservationQueue::validLimits(invalid));
    invalid=limits;++invalid.maximumPendingBytes;QVERIFY(!DurableObservationQueue::validLimits(invalid));
    invalid=limits;invalid.maximumPendingBytes=0;QVERIFY(!DurableObservationQueue::validLimits(invalid));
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
    auto text=point();
    text["value"]=QJsonObject{{"kind","text"},{"value",QStringLiteral("温度 \"records\":[]\\\n")}};
    for(quint64 i=1;i<=64;++i)batch.append({text,i,i*100});
    QSignalSpy stored(&q,&DurableObservationQueue::stored);QVERIFY(q.observeBatch(batch));QTRY_COMPARE(stored.size(),64);
    const auto rows=page(q,stream);QCOMPARE(rows.size(),65);
    PowerCommForwarder::Scada::ForwardWelcome welcome;welcome.nodeId="node-1";welcome.instanceId="instance-1";
    welcome.sessionEpoch=7;welcome.maxBatchBytes=8192;welcome.expectedConfigRevisions.insert("project-1","revision-1");
    welcome.negotiatedCapabilities.insert("recoveryObservationsV1");welcome.negotiatedCapabilities.insert(R::TransportCapability);QList<QJsonObject> sent;
    PowerCommForwarder::Scada::ManagedObservationSender sender(&q,welcome,"project-1",[&](QByteArrayView bytes){
        sent.append(QJsonDocument::fromJson(bytes.toByteArray()).object());return true;});
    QTRY_VERIFY(!sent.isEmpty());auto wire=sent[0];QVERIFY(R::batch(wire));QVERIFY(R::encode(wire).size()<=8192);
    QByteArray encoded;
    QVERIFY(R::batch(wire,nullptr,&encoded));
    QCOMPARE(encoded,R::encode(wire));
    auto invalid=wire;
    invalid["records"]=QJsonArray{rows.at(0),rows.at(2)};
    QVERIFY(!R::batch(invalid,nullptr,&encoded));
    QVERIFY(encoded.isEmpty());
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
