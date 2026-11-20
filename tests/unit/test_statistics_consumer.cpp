#include "powercommscada/statistics/StatisticsConsumer.h"
#include "powercommscada/statistics/StatisticsLedger.h"
#include <QJsonDocument>
#include <QTest>
using namespace powercommscada;
using namespace statistics;
namespace {
constexpr qint64 S=1000000000;
Plan plan(int count=2){
    equipment::EquipmentDirectory d;d.projectId="p";d.stations.append({"s","站","",""});
    QHash<QString,QVector<Source>> sources;
    for(int i=0;i<count;++i){equipment::Equipment e;e.equipmentId="e"+QString::number(i);e.name=e.equipmentId;e.category="general";e.stationId="s";
        e.pointSlots={{"run","运行",{equipment::PointSemantic::SinglePoint},"",false},{"fault","故障",{equipment::PointSemantic::SinglePoint},"",false}};
        for(const auto role:{QStringLiteral("run"),QStringLiteral("fault")}){const auto point=e.equipmentId+"-"+role;e.pointBindings.append({"b-"+point,role,point});sources[point]={{point,"input-"+point,"node",i%2?"channel-b":"channel-a","singlePoint",true,true,true}};}
        e.runtimeStatistics=equipment::RuntimeStatisticsConfig{true,{"run","singlePoint",{true},{false}},equipment::RuntimeStatisticsSignal{"fault","singlePoint",{true},{false}}};d.equipment.append(e);}
    Plan result;QString error;if(!compilePlan(d,"r",sources,&result,&error))qFatal("%s",qPrintable(error));return result;
}
EvidenceRecord record(const Plan &p,InputKind kind,quint64 sequence,qint64 second,QString point={},bool value=false){
    EvidenceRecord r;r.input.kind=kind;r.input.epoch="epoch";r.input.sequence=sequence;r.input.monotonicNanos=quint64(second)*S;r.input.utcNanos=second*S;
    r.input.quality.validity=realtime::Validity::Good;r.input.quality.freshness=realtime::Freshness::Fresh;
    if(!point.isEmpty()){const auto s=p.sources[point];r.pointId=point;r.channelId=s.channelId;r.bindingId=s.bindingId;r.input.sourceGeneration=1;r.input.value={{"kind","singlePoint"},{"value",value}};}
    return r;
}
EvidenceBatch batch(const Plan &p,QVector<EvidenceRecord> records){return {"p","r","node","stream","epoch",p.sha256,std::move(records)};}
EvidenceBatch baseline(const Plan &p){QVector<EvidenceRecord> records;quint64 seq=1;for(const auto &s:p.sources)records.append(record(p,InputKind::Baseline,seq++,0,s.pointId));return batch(p,records);}
}
class StatisticsConsumerTest final:public QObject{
    Q_OBJECT
private slots:
    void contiguousBatchIsAtomicAndIdempotent();
    void channelFailureOnlyChangesItsDependencies();
    void checkpointRequiresExactPlanAndPositions();
    void malformedAndCrossScopeRecordsFailClosed();
    void directoryScaleUsesBoundedBatches();
    void unknownSuffixInstallationIsAtomicAndVersionBound();
    void intervalCompactionPreservesTransitionCounts();
    void interiorGapRepairPreservesHealthySuffixAndSameInstantEdges();
};
void StatisticsConsumerTest::contiguousBatchIsAtomicAndIdempotent(){
    const auto p=plan();StatisticsConsumer c(p,0);ConsumerStep s;auto first=baseline(p);QVERIFY(c.apply(first,&s));QCOMPARE(s.changes.size(),4);
    const auto before=c.checkpoint();QVERIFY(c.apply(first,&s));QVERIFY(s.replayed);QCOMPARE(c.checkpoint(),before);
    auto input=batch(p,{record(p,InputKind::Observation,5,10,"e0-run",true),record(p,InputKind::Observation,7,11,"e1-run",true)});
    QVERIFY(!c.apply(input,&s));QCOMPARE(c.checkpoint(),before);
    input.records[1].input.sequence=6;QVERIFY(c.apply(input,&s));QCOMPARE(s.changes.size(),2);QCOMPARE(s.changes[0].step.edges.size(),1);
    QCOMPARE(s.nextSequence,7ULL);auto conflict=input;conflict.records[0].input.value["value"]=false;QVERIFY(!c.apply(conflict,&s));
}
void StatisticsConsumerTest::channelFailureOnlyChangesItsDependencies(){
    const auto p=plan();StatisticsConsumer c(p,0);ConsumerStep s;QVERIFY(c.apply(baseline(p),&s));
    auto loss=record(p,InputKind::Unavailable,5,10);loss.channelId="channel-a";loss.input.reason="channelDisconnected";
    QVERIFY(c.apply(batch(p,{loss}),&s));QCOMPARE(s.changes.size(),2);for(const auto &x:s.changes){QCOMPARE(x.equipmentId,QStringLiteral("e0"));QCOMPARE(x.after.state,State::Unknown);}
    QVERIFY(c.apply(batch(p,{record(p,InputKind::Fence,6,20)}),&s));QCOMPARE(s.changes.size(),4);
    for(const auto &x:s.changes){Totals t;QVERIFY(aggregate(x.step.intervals,x.step.edges,0,20*S,&t));if(x.equipmentId==u"e0")QCOMPARE(t.unknownNanos,10ULL*S);else QCOMPARE(t.inactiveNanos,20ULL*S);}
}
void StatisticsConsumerTest::checkpointRequiresExactPlanAndPositions(){
    const auto p=plan();StatisticsConsumer c(p,0),restored(p,0);ConsumerStep s;QVERIFY(c.apply(baseline(p),&s));auto checkpoint=c.checkpoint();QVERIFY(restored.restore(checkpoint));QCOMPARE(restored.checkpoint(),checkpoint);
    auto next=batch(p,{record(p,InputKind::Observation,5,10,"e0-run",true),record(p,InputKind::Fence,6,20)});QVERIFY(c.apply(next,&s));QVERIFY(restored.apply(next,&s));QCOMPARE(c.checkpoint(),restored.checkpoint());
    auto bad=checkpoint;auto rows=bad["signals"].toArray();rows[0]=rows[1];bad["signals"]=rows;const auto before=restored.checkpoint();QVERIFY(!restored.restore(bad));QCOMPARE(restored.checkpoint(),before);
    bad=checkpoint;bad["positions"]=QJsonArray{};QVERIFY(!restored.restore(bad));bad=checkpoint;bad["planSha256"]=QString(64,'0');QVERIFY(!restored.restore(bad));
}
void StatisticsConsumerTest::malformedAndCrossScopeRecordsFailClosed(){
    const auto p=plan();StatisticsConsumer c(p,0);ConsumerStep s;QVERIFY(c.apply(baseline(p),&s));const auto before=c.checkpoint();
    auto wrong=batch(p,{record(p,InputKind::Observation,5,10,"e0-run",true)});wrong.records[0].bindingId="wrong";QVERIFY(!c.apply(wrong,&s));QCOMPARE(c.checkpoint(),before);
    wrong=batch(p,{record(p,InputKind::Fence,5,10)});wrong.records[0].pointId="e0-run";QVERIFY(!c.apply(wrong,&s));
    auto json=evidenceBatchJson(baseline(p));json["nodeId"]="another-node";EvidenceBatch decoded;QVERIFY(decodeEvidenceBatch(QJsonDocument(json).toJson(QJsonDocument::Compact),&decoded));QVERIFY(!c.apply(decoded,&s));
    json["unknown"]=true;QVERIFY(!decodeEvidenceBatch(QJsonDocument(json).toJson(QJsonDocument::Compact),&decoded));
    json=evidenceBatchJson(baseline(p));auto rows=json["records"].toArray();auto r=rows[0].toObject();r["sequence"]=1;rows[0]=r;json["records"]=rows;QVERIFY(!decodeEvidenceBatch(QJsonDocument(json).toJson(QJsonDocument::Compact),&decoded));
}
void StatisticsConsumerTest::directoryScaleUsesBoundedBatches(){
    const auto p=plan(1998);QCOMPARE(p.sources.size(),3996);StatisticsConsumer c(p,0);ConsumerStep s;
    const auto all=baseline(p).records;for(qsizetype offset=0;offset<all.size();offset+=1024){auto b=batch(p,all.mid(offset,1024));QVERIFY(QJsonDocument(evidenceBatchJson(b)).toJson(QJsonDocument::Compact).size()<1024*1024);QVERIFY(c.apply(b,&s));}
    auto b=batch(p,{record(p,InputKind::Fence,3997,10)});QVERIFY(c.apply(b,&s));QCOMPARE(s.changes.size(),3996);
    for(const auto &x:s.changes){Totals t;QVERIFY(aggregate(x.step.intervals,x.step.edges,0,10*S,&t));QCOMPARE(t.inactiveNanos,10ULL*S);QCOMPARE(t.unknownNanos,0ULL);QCOMPARE(t.activations,0ULL);}
    StatisticsConsumer restored(p,0);QVERIFY(restored.restore(c.checkpoint()));QCOMPARE(restored.checkpoint(),c.checkpoint());
}
void StatisticsConsumerTest::unknownSuffixInstallationIsAtomicAndVersionBound(){
    StatisticsLedger ledger;SignalChange change;change.equipmentId="pump";change.role="running";
    change.step.intervals={{0,10*S,10ULL*S,State::Inactive,"",1,2},{10*S,30*S,20ULL*S,State::Unknown,"transportGap",2,3}};
    QVERIFY(ledger.append(change));const auto before=ledger.sha256();
    QVector<Interval> recovered{{10*S,20*S,10ULL*S,State::Inactive,"",2,3},{20*S,30*S,10ULL*S,State::Active,"",3,4}};
    QVector<Edge> edges{{20*S,true,3}};QString error;
    QVERIFY(!ledger.replaceUnknownSuffix(10*S,recovered,edges,QByteArray(32,'x'),QByteArray(32,'i'),&error));QCOMPARE(ledger.sha256(),before);
    auto corrupt=recovered;corrupt[0].throughNanos=19*S;QVERIFY(!ledger.replaceUnknownSuffix(10*S,corrupt,edges,before,QByteArray(32,'i')));QCOMPARE(ledger.sha256(),before);
    QVERIFY(ledger.replaceUnknownSuffix(10*S,recovered,edges,before,QByteArray(32,'i')));const auto installed=ledger.sha256();
    QVERIFY(ledger.replaceUnknownSuffix(10*S,recovered,edges,before,QByteArray(32,'i')));QCOMPARE(ledger.sha256(),installed);
    recovered[0].state=State::Active;QVERIFY(!ledger.replaceUnknownSuffix(10*S,recovered,edges,before,QByteArray(32,'i')));QCOMPARE(ledger.sha256(),installed);
    QVERIFY(!ledger.replaceUnknownSuffix(10*S,recovered,edges,installed,QByteArray(32,'j')));QCOMPARE(ledger.sha256(),installed);
    Totals t;QVERIFY(ledger.query(0,30*S,&t));QCOMPARE(t.inactiveNanos,20ULL*S);QCOMPARE(t.activeNanos,10ULL*S);QCOMPARE(t.unknownNanos,0ULL);QCOMPARE(t.activations,1ULL);
}
void StatisticsConsumerTest::intervalCompactionPreservesTransitionCounts(){
    StatisticsLedger ledger;SignalChange change;change.equipmentId="pump";change.role="running";
    for(int i=0;i<1000;++i){change.step.intervals={{qint64(i)*S,qint64(i+1)*S,quint64(S),State::Active,"",quint64(i+1),quint64(i+2)}};QVERIFY(ledger.append(change));}
    QCOMPARE(ledger.data().intervals.size(),1);Totals t;QVERIFY(ledger.query(0,1000*S,&t));QCOMPARE(t.activeNanos,1000ULL*S);QCOMPARE(t.activations,0ULL);
    const auto before=ledger.sha256();change.step.intervals={{999*S,1001*S,2ULL*S,State::Active,"",1000,1002}};QVERIFY(!ledger.append(change));QCOMPARE(ledger.sha256(),before);
}
void StatisticsConsumerTest::interiorGapRepairPreservesHealthySuffixAndSameInstantEdges(){
    StatisticsLedger ledger;SignalChange c;c.equipmentId="pump";c.role="running";
    c.step.edges={{0,true,2},{0,false,3}};QVERIFY(ledger.append(c));
    c.step.edges.clear();c.step.intervals={{0,10*S,10ULL*S,State::Inactive,"",3,4},{10*S,30*S,20ULL*S,State::Unknown,"gap",4,5},{30*S,40*S,10ULL*S,State::Active,"",5,6}};QVERIFY(ledger.append(c));
    const auto before=ledger.sha256();const auto healthy=intervalJson(ledger.data().intervals.last());
    QVERIFY(ledger.replaceUnknownRange(15*S,25*S,{{15*S,20*S,5ULL*S,State::Inactive,"",6,7},{20*S,25*S,5ULL*S,State::Active,"",7,8}},{{20*S,true,7}},before,QByteArray(32,'k')));
    QCOMPARE(intervalJson(ledger.data().intervals.last()),healthy);
    Totals t;QVERIFY(ledger.query(0,40*S,&t));QCOMPARE(t.unknownNanos,10ULL*S);QCOMPARE(t.activeNanos,15ULL*S);QCOMPARE(t.inactiveNanos,15ULL*S);QCOMPARE(t.activations,2ULL);QCOMPARE(t.deactivations,1ULL);
    const auto installed=ledger.sha256();QVERIFY(!ledger.replaceUnknownRange(30*S,40*S,{{30*S,40*S,10ULL*S,State::Inactive,"",9,10}},{},installed,QByteArray(32,'j')));QCOMPARE(ledger.sha256(),installed);
}
QTEST_APPLESS_MAIN(StatisticsConsumerTest)
#include "test_statistics_consumer.moc"
