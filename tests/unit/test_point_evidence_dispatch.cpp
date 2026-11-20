#include "powercommscada/app/PointEvidenceDispatch.h"
#include "powercommscada/history/HistoryBatchQueue.h"
#include "powercommscada/history/HistoryBatchProcessor.h"
#include <QTest>
#include <atomic>
#include <thread>
#include <stdexcept>
using namespace powercommscada;
using namespace realtime;
namespace {
PointState point(QString id,quint64 generation=1){return {id,id,"channel",generation,true,{Validity::Good,Freshness::Fresh},{},{100,0}};}
PointPartitionSnapshot snapshot(){
    PointPartitionSnapshot s;s.identity={"project","node","instance","revision","stream"};s.sessionEpoch=1;s.snapshotId="snapshot";s.nextSequence=1;
    QVector<PowerComm::ForwardWire::PointCoverageBinding> bindings{{"a","a","channel","iec104","boolean",1},{"b","b","channel","iec104","boolean",1}};
    s.coverage=PointCoverageSnapshot{PowerComm::ForwardWire::pointCoverageCatalogDigest(u"project",u"revision",u"node",bindings),{}};
    for(const auto &b:bindings){s.coverage->entries.insert(b.pointId,{b,PointAvailability::Current,1});s.points.insert(b.pointId,point(b.pointId));s.sourceGenerations.insert(b.bindingId,1);}return s;
}
PointEvidenceBatch evidence(const PointPartitionStore &store){auto v=store.readView();auto p=point("a");p.value=false;return {v.identity(),v.sessionEpoch(),v.catalogDigest(),{
    {1,PointEvidenceKind::Observation,"a",PointAvailability::Current,p},
    {2,PointEvidenceKind::PointUnavailable,"b",PointAvailability::SourceUnavailable,{}},
    {3,PointEvidenceKind::Baseline,"b",PointAvailability::Current,point("b")},
    {4,PointEvidenceKind::Observation,"a",PointAvailability::Current,point("a")}}};}
class Repository final:public history::IHistorySampleRepository{
public:
    QVector<history::HistorySample> samples;int calls=0;bool fail=false;
    persistence::DbResult<void> appendBatch(const QVector<history::HistorySample> &batch)override{++calls;if(fail)return persistence::DbResult<void>::failure({persistence::DbErrorCode::Unavailable,{},"INJECTED",true});samples+=batch;return persistence::DbResult<void>::success();}
    persistence::DbResult<QVector<history::HistorySample>> query(QStringView,QStringView,UtcInstant,UtcInstant,qsizetype,std::optional<history::HistorySampleCursor>)override{return persistence::DbResult<QVector<history::HistorySample>>::success(samples);}
};
}
class PointEvidenceDispatchTest final:public QObject{
    Q_OBJECT
private slots:
    void consumersWaitForAtomicCommit_data(){QTest::addColumn<int>("mode");QTest::newRow("commit")<<0;QTest::newRow("last-sink-reject")<<1;QTest::newRow("last-sink-throws")<<2;QTest::newRow("revoke-before-swap")<<3;QTest::newRow("missing-sink")<<4;}
    void consumersWaitForAtomicCommit(){
        QFETCH(int,mode);PointPartitionStore store;QVERIFY(store.installSnapshot(snapshot()));
        std::array<app::PointEvidenceSink,5> sinks;std::vector<std::thread> workers;std::atomic<int> applied{0},oldRootSeen{0},entered{0};
        for(int i=0;i<5;++i)sinks[i]=[&,i](auto plan,auto commit){
            workers.emplace_back([&,commit]{++entered;if(commit->wait()){if(store.readView().nextSequence()!=5)++oldRootSeen;++applied;}});
            if(i==4){if(mode==1)return false;if(mode==2)throw std::runtime_error("injected");if(mode==3)store.markStale();}
            return plan->steps.size()==4&&plan->observations.updates.size()==2;
        };
        if(mode==4)sinks[4]={};
        const auto ok=store.admitEvidence(evidence(store),[&](const auto &batch,const auto &before){return app::dispatchPointEvidence(batch,before,sinks);});
        for(auto &w:workers)w.join();
        QCOMPARE(ok,mode==0);QCOMPARE(applied.load(),mode==0?5:0);QCOMPARE(oldRootSeen.load(),0);
        QCOMPARE(entered.load(),mode==4?4:5);QCOMPARE(store.readView().nextSequence(),quint64(mode==0?5:1));
    }
    void invalidTailNeverReservesConsumers(){
        PointPartitionStore store;QVERIFY(store.installSnapshot(snapshot()));auto b=evidence(store);b.changes.last().sequence=9;int calls=0;
        QVERIFY(!store.admitEvidence(b,[&](const auto&,const auto&){++calls;return true;}));QCOMPARE(calls,0);
    }
    void historySkipsStatusAndBaselinesInOneTransaction(){
        PointPartitionStore store;QVERIFY(store.installSnapshot(snapshot()));const auto plan=planPointEvidence(evidence(store),store.readView());QVERIFY(plan);
        Repository repo;history::HistoryBatchProcessor processor(&repo);QHash<QString,history::HistoryRecordPolicy> policies{{"a",{}},{"b",{}}};
        QVERIFY(!processor.process(plan->observations,policies)); // Legacy gaps remain invalid.
        repo.fail=true;QVERIFY(!processor.processEvidence(*plan,policies,&repo));QCOMPARE(processor.trackedPoints(),0);QVERIFY(repo.samples.isEmpty());
        repo.fail=false;const auto result=processor.processEvidence(*plan,policies,&repo);QVERIFY(result);QCOMPARE(result.value(),2);QCOMPARE(repo.calls,2);
        QCOMPARE(repo.samples[0].sequence,quint64(1));QCOMPARE(repo.samples[1].sequence,quint64(4));QCOMPARE(processor.trackedPoints(),1);
    }
    void abortedHistoryNeverCallsRepository(){
        PointPartitionStore store;QVERIFY(store.installSnapshot(snapshot()));const auto plan=planPointEvidence(evidence(store),store.readView());auto gate=std::make_shared<EvidenceCommit>();std::atomic<int> calls{0};
        history::HistoryBatchQueue queue({},nullptr,std::chrono::milliseconds(1),std::chrono::seconds(1),[&](const auto&,const auto&){++calls;return persistence::DbResult<qsizetype>::success(0);});
        const auto admitted=queue.submitEvidence(plan,{},gate);gate->settle(false);QVERIFY(admitted);QTRY_COMPARE(queue.pendingUpdates(),0);QCOMPARE(calls.load(),0);QCOMPARE(queue.rejectedCount(),quint64(1));
    }
};
QTEST_GUILESS_MAIN(PointEvidenceDispatchTest)
#include "test_point_evidence_dispatch.moc"
