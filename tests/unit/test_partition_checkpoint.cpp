#include "powercommscada/realtime/PartitionCheckpointQueue.h"
#include "powercommscada/project/PartitionCheckpointPackageCodec.h"
#include <QSemaphore>
#include <QTest>
#include <atomic>
using namespace powercommscada;
using namespace realtime;
namespace {
class FakePartitionRepository final : public IPartitionCheckpointRepository {
public:
    QHash<QString, PartitionCheckpointRecord> records;
    QSet<QString> unavailable;
    persistence::DbResult<std::optional<PartitionCheckpointRecord>> loadPartition(
        QStringView, QStringView, QStringView, QStringView partition) override {
        using Result = persistence::DbResult<std::optional<PartitionCheckpointRecord>>;
        if (unavailable.contains(partition.toString()))
            return Result::failure({persistence::DbErrorCode::Unavailable, {}, {}, true});
        const auto it = records.constFind(partition.toString());
        return it == records.cend() ? Result::success(std::nullopt) : Result::success(*it);
    }
    persistence::DbResult<void> replacePartition(const PartitionCheckpointRecord &, quint64) override {
        return persistence::DbResult<void>::failure({});
    }
};
PartitionCheckpoint checkpoint(QString partition,quint64 sequence=1) {
    PointPartitionSnapshot s;
    s.identity={"project","node","instance","revision","stream"};s.snapshotId="snapshot";
    s.sessionEpoch=1;s.nextSequence=sequence;
    PointState p;p.pointId="point";p.bindingId="binding";p.channelId="channel";p.sourceGeneration=1;
    p.value=double(sequence);p.quality={Validity::Good,Freshness::Fresh};s.points.insert(p.pointId,p);
    s.sourceGenerations.insert(p.bindingId,1);
    PartitionCheckpoint c;c.partitionId=std::move(partition);c.planSha256=QByteArray(64,'a');
    if(!makePointCheckpoint(s,&c.checkpoint))qFatal("fixture invalid");return c;
}
}
class PartitionCheckpointTest:public QObject {
    Q_OBJECT
private slots:
    void unknownCommitUsesTheOriginalRecordAndCas() {
        using Result = PartitionCheckpointCommitResolution;
        FakePartitionRepository repository;
        PartitionCheckpointRecord intended{checkpoint("partition"), 1};
        QCOMPARE(resolvePartitionCheckpointCommit(repository, intended, 0), Result::NotCommitted);
        repository.records.insert("partition", intended);
        QCOMPARE(resolvePartitionCheckpointCommit(repository, intended, 0), Result::Committed);
        auto other = intended; other.value.checkpoint = checkpoint("partition", 2).checkpoint;
        repository.records.insert("partition", other);
        QCOMPARE(resolvePartitionCheckpointCommit(repository, intended, 0), Result::Conflict);
        intended.rowVersion = 2;
        QCOMPARE(resolvePartitionCheckpointCommit(repository, intended, 1), Result::NotCommitted);
        repository.unavailable.insert("partition");
        QCOMPARE(resolvePartitionCheckpointCommit(repository, intended, 1), Result::Unknown);
    }
    void restoreReadsOnlyThePublishedPlanAndIsolatesCorruption() {
        using namespace PowerComm::ForwardWire;
        QVector<RuntimePartitionInput> points;
        for (int i = 0; i < 5; ++i)
            points.append({QString("point-%1").arg(i), QString("binding-%1").arg(i), QString("channel-%1").arg(i)});
        const auto plan = buildRuntimePartitionPlan("project", "revision", "node", 1, points);
        QVERIFY(plan);
        PartitionedPointStore source(*plan);
        QVERIFY(source.openSession("instance", 1));
        FakePartitionRepository repository;
        for (int i = 0; i < plan->partitions.size(); ++i) {
            const auto &partition = plan->partitions[i];
            PointPartitionSnapshot snapshot;
            snapshot.identity = {"project", "node", "instance", "revision", QString("stream-%1").arg(i)};
            snapshot.snapshotId = QString("snapshot-%1").arg(i); snapshot.sessionEpoch = 1; snapshot.nextSequence = 1;
            const auto &input = partition.points[0];
            PointState point; point.pointId=input.pointId; point.bindingId=input.bindingId; point.channelId=input.channelId;
            point.value=true; point.sourceGeneration=1; point.quality={Validity::Good,Freshness::Fresh};
            point.receivedTime={100,0};
            snapshot.points.insert(point.pointId,point); snapshot.sourceGenerations.insert(point.bindingId,1);
            const auto cursor = *source.cursor(partition.partitionId);
            QVERIFY(source.installSnapshot(cursor,snapshot));
            QVERIFY(source.completeSynchronization(cursor,{snapshot.identity.streamId,snapshot.snapshotId,snapshot.nextSequence}));
            if (i < 3) repository.records.insert(partition.partitionId,{*source.checkpoint(partition.partitionId),1});
        }
        const auto &p = plan->partitions;
        repository.records[p[1].partitionId].value.checkpoint.encodedSnapshot[0] = '!';
        repository.records[p[2].partitionId].value.planSha256 = QByteArray(64,'a');
        repository.unavailable.insert(p[4].partitionId);
        PartitionedPointStore restored(*plan);
        const auto result = restorePartitionCheckpoints(repository, *plan, restored);
        QVERIFY(result); QCOMPARE(result->expected,5); QCOMPARE(result->restored,1);
        QCOMPARE(result->rejected,2); QCOMPARE(result->missing,1); QCOMPARE(result->unavailable,1);
        QCOMPARE(restored.status().stale,1); QCOMPARE(restored.status().current,0);
        QVERIFY(restored.openSession("instance",2));
        QVERIFY(!restorePartitionCheckpoints(repository,*plan,restored));
    }
    void canonicalBackupAndClone() {
        PartitionCheckpointRecord r{checkpoint("partition"),7},decoded;
        auto bytes=encodePartitionCheckpointRecord(r);QVERIFY(!bytes.isEmpty());
        QVERIFY(decodePartitionCheckpointRecord(bytes,&decoded));QCOMPARE(decoded.rowVersion,7);
        QCOMPARE(decoded.value.partitionId,r.value.partitionId);
        QVERIFY(!decodePartitionCheckpointRecord(bytes+" ",&decoded));
        auto bad=bytes;bad.replace("aaaaaaaa", "AAAAAAAA");QVERIFY(!decodePartitionCheckpointRecord(bad,&decoded));
        std::optional<PartitionCheckpointRecord> restored;
        QVERIFY(project::PartitionCheckpointPackageCodec::decode(bytes,project::ProjectPackageImportMode::BackupRestore,&restored));QVERIFY(restored);
        QVERIFY(project::PartitionCheckpointPackageCodec::decode(bytes,project::ProjectPackageImportMode::Clone,&restored));QVERIFY(!restored);
    }
    void failedPartitionDoesNotBlock127Others() {
        QSemaphore entered,release;
        PartitionCheckpointQueue q([&](const PartitionCheckpoint &c){
            if(c.partitionId=="p0") {entered.release();release.acquire();return persistence::DbResult<void>::failure({persistence::DbErrorCode::Unavailable,"test","test",true});}
            return persistence::DbResult<void>::success();
        });
        QVERIFY(q.valid());QVERIFY(q.submit(checkpoint("p0")));QVERIFY(entered.tryAcquire(1,3000));
        for(int n=1;n<128;++n)QVERIFY(q.submit(checkpoint(QString("p%1").arg(n))));
        QCOMPARE(q.status().partitions,128);QVERIFY(q.status().bytes>0);
        QVERIFY(!q.submit(checkpoint("overflow")));
        release.release(10);
        QTRY_COMPARE_WITH_TIMEOUT(q.status().saved,127,3000);
        QCOMPARE(q.status().failed,1);QCOMPARE(q.status().partitions,1);
        q.stop();QCOMPARE(q.status().bytes,0);QCOMPARE(q.status().dropped,1);
    }
    void coalescesAndPacesSamePartition() {
        std::atomic<quint64> last{0};
        PartitionCheckpointQueue q([&](const PartitionCheckpoint &c){last=c.checkpoint.nextSequence;return persistence::DbResult<void>::success();});
        QVERIFY(q.submit(checkpoint("p",1)));QTRY_COMPARE(q.status().saved,1);
        for(int n=2;n<=20;++n)QVERIFY(q.submit(checkpoint("p",n)));
        QCOMPARE(q.status().coalesced,18);QTest::qWait(100);QCOMPARE(q.status().saved,1);
        QTRY_COMPARE_WITH_TIMEOUT(q.status().saved,2,6000);QCOMPARE(last.load(),20);
    }
};
QTEST_GUILESS_MAIN(PartitionCheckpointTest)
#include "test_partition_checkpoint.moc"
