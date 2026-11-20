#include "powercommscada/statistics/RuntimeStatistics.h"
#include "powercommscada/equipment/EquipmentDirectory.h"
#include "powercommscada/statistics/StatisticsPlan.h"
#include <QDateTime>
#include <QJsonDocument>
#include <QTest>
using namespace powercommscada;
using namespace statistics;
namespace {
constexpr qint64 S = 1000000000;
equipment::RuntimeStatisticsSignal mapping() { return {"run", "singlePoint", {true}, {false}}; }
Input input(InputKind kind, quint64 seq, qint64 second, bool value = false) {
    Input i; i.kind = kind; i.epoch = "epoch-1"; i.sequence = seq;
    i.monotonicNanos = quint64(second) * S; i.utcNanos = second * S; i.sourceGeneration = 1;
    i.value = {{"kind", "singlePoint"}, {"value", value}};
    i.quality.validity = realtime::Validity::Good; i.quality.freshness = realtime::Freshness::Fresh;
    return i;
}
struct Trace {
    SignalMachine machine{mapping(), 0}; QVector<Interval> spans; QVector<Edge> edges;
    bool apply(Input i) { Step s; if(!machine.advance(i, &s)) return false; spans += s.intervals; edges += s.edges; return true; }
    Totals total(qint64 from, qint64 through) { Totals t; if(!aggregate(spans, edges, from, through, &t)) qFatal("invalid trace"); return t; }
};
}
class EquipmentStatisticsTest final : public QObject {
    Q_OBJECT
private slots:
    void exactMappingAndDirectoryRoundTrip();
    void firstValueAndRepeatedStateDoNotCount();
    void unknownInterruptsEdgesAndAccountsForWholeWindow();
    void sourceAndEpochChangesRequireBaseline();
    void duplicateConflictAndCheckpointRoundTrip();
    void timestampsAndSameInstantEdges();
    void dailyBoundaryClippingAndZeroCoverage();
    void qualityFaultAndUnmappedAreIndependent();
    void replayProducesIdenticalResult();
    void directoryCapacityAndLosslessTotals();
    void planFreezesExplicitSourcesAndRejectsAmbiguity();
};
void EquipmentStatisticsTest::exactMappingAndDirectoryRoundTrip() {
    equipment::RuntimeStatisticsConfig config{true, mapping(), mapping()};
    auto json = equipment::runtimeStatisticsToJson(config); equipment::RuntimeStatisticsConfig decoded;
    QVERIFY(equipment::decodeRuntimeStatistics(json, &decoded));
    QCOMPARE(equipment::runtimeStatisticsToJson(decoded), json);
    auto overlap = json; auto run = overlap["running"].toObject(); run["inactiveValues"] = QJsonArray{true}; overlap["running"] = run;
    QVERIFY(!equipment::decodeRuntimeStatistics(overlap, &decoded));
    auto integer = mapping(); integer.valueKind = "uint64"; integer.activeValues = {"18446744073709551615"}; integer.inactiveValues = {"0"};
    QCOMPARE(equipment::runtimeStatisticsState(integer, {{"kind", "uint64"}, {"value", "18446744073709551615"}}), std::optional<bool>(true));
    QVERIFY(!equipment::runtimeStatisticsState(integer, {{"kind", "uint64"}, {"value", 1}}));
    equipment::EquipmentDirectory d; d.projectId = "p"; d.stations.append({"s", "站", "", ""});
    equipment::Equipment e; e.equipmentId = "pump"; e.name = "泵"; e.category = "general"; e.stationId = "s";
    e.pointSlots.append({"run", "运行", {equipment::PointSemantic::SinglePoint}, "", false});
    e.pointBindings.append({"b", "run", "p1"}); e.runtimeStatistics = config; d.equipment.append(e);
    equipment::EquipmentDirectory restored;
    QVERIFY(equipment::decodeEquipmentDirectory(equipment::encodeEquipmentDirectory(d), &restored));
    QCOMPARE(equipment::runtimeStatisticsToJson(*restored.equipment[0].runtimeStatistics), json);
    d.equipment[0].pointBindings.clear(); QVERIFY(!equipment::validateEquipmentDirectory(d));
    d.equipment[0].runtimeStatistics->enabled = false; QVERIFY(equipment::validateEquipmentDirectory(d));
    d.equipment[0].pointSlots.clear(); QVERIFY(!equipment::validateEquipmentDirectory(d));
}
void EquipmentStatisticsTest::firstValueAndRepeatedStateDoNotCount() {
    Trace t; QVERIFY(t.apply(input(InputKind::Baseline, 1, 0, true)));
    QVERIFY(t.apply(input(InputKind::Observation, 2, 10, true)));
    QVERIFY(t.apply(input(InputKind::Observation, 3, 20, false)));
    QVERIFY(t.apply(input(InputKind::Observation, 4, 30, true)));
    QVERIFY(t.apply(input(InputKind::Fence, 5, 40)));
    auto r = t.total(0, 40*S); QCOMPARE(r.activeNanos, 30ULL*S); QCOMPARE(r.inactiveNanos, 10ULL*S);
    QCOMPARE(r.activations, 1ULL); QCOMPARE(r.deactivations, 1ULL); QCOMPARE(r.unknownNanos, 0ULL);
    QCOMPARE(r.toJson()["activeRate"].toDouble(), 0.75);
}
void EquipmentStatisticsTest::unknownInterruptsEdgesAndAccountsForWholeWindow() {
    Trace t; QVERIFY(t.apply(input(InputKind::Baseline, 1, 5, false)));
    QVERIFY(t.apply(input(InputKind::Observation, 2, 10, true)));
    auto loss = input(InputKind::Unavailable, 3, 15); loss.reason = "channelDisconnected"; QVERIFY(t.apply(loss));
    QVERIFY(t.apply(input(InputKind::Observation, 4, 25, false)));
    QVERIFY(t.apply(input(InputKind::Observation, 5, 30, true))); QVERIFY(t.apply(input(InputKind::Fence, 6, 40)));
    auto r=t.total(0,40*S); QCOMPARE(r.activeNanos,15ULL*S); QCOMPARE(r.inactiveNanos,10ULL*S); QCOMPARE(r.unknownNanos,15ULL*S);
    QCOMPARE(r.activations,2ULL); QCOMPARE(r.deactivations,0ULL);
    QCOMPARE(r.unknownReasons["channelDisconnected"],10ULL*S);
    QCOMPARE(r.toJson()["coverageRate"].toDouble(),0.625);
}
void EquipmentStatisticsTest::sourceAndEpochChangesRequireBaseline() {
    Trace t; QVERIFY(t.apply(input(InputKind::Baseline,1,0,true))); auto next=input(InputKind::Observation,2,10,false); next.sourceGeneration=2;
    QVERIFY(t.apply(next)); QVERIFY(!t.apply(input(InputKind::Fence,3,20)));
    auto fence=input(InputKind::Fence,3,20);fence.sourceGeneration=2;QVERIFY(t.apply(fence));
    auto restarted=input(InputKind::Observation,1,30,true); restarted.epoch="epoch-2";
    QVERIFY(!t.apply(restarted)); restarted.kind=InputKind::Baseline; QVERIFY(t.apply(restarted));
    QCOMPARE(t.edges.size(),0); QCOMPARE(t.total(0,30*S).unknownNanos,20ULL*S);
}
void EquipmentStatisticsTest::duplicateConflictAndCheckpointRoundTrip() {
    Trace t; auto start=input(InputKind::Baseline,1,0,false); QVERIFY(t.apply(start));
    auto event=input(InputKind::Observation,2,10,true); QVERIFY(t.apply(event));
    const auto before=checkpointJson(t.machine.checkpoint()); Step replay; QVERIFY(t.machine.advance(event,&replay)); QVERIFY(replay.replayed);
    auto changed=event; changed.value["value"]=false; QVERIFY(!t.machine.advance(changed,&replay)); QCOMPARE(checkpointJson(t.machine.checkpoint()),before);
    Checkpoint restored; QVERIFY(decodeCheckpoint(before,&restored)); SignalMachine resumed(mapping(),restored);
    Step a,b; auto stop=input(InputKind::Observation,3,20,false); QVERIFY(t.machine.advance(stop,&a)); QVERIFY(resumed.advance(stop,&b));
    QCOMPARE(checkpointJson(t.machine.checkpoint()),checkpointJson(resumed.checkpoint())); QCOMPARE(intervalJson(a.intervals[0]),intervalJson(b.intervals[0]));
    auto corrupt=before; corrupt["lastInputSha256"]="X"; QVERIFY(!decodeCheckpoint(corrupt,&restored));
}
void EquipmentStatisticsTest::timestampsAndSameInstantEdges() {
    Trace t; QVERIFY(t.apply(input(InputKind::Baseline,1,0,false))); QVERIFY(t.apply(input(InputKind::Observation,2,10,true)));
    QVERIFY(t.apply(input(InputKind::Observation,3,10,false))); QVERIFY(t.apply(input(InputKind::Observation,4,10,true)));
    QVERIFY(t.apply(input(InputKind::Fence,5,20))); auto r=t.total(0,20*S); QCOMPARE(r.activations,2ULL); QCOMPARE(r.deactivations,1ULL);
    auto back=input(InputKind::Fence,6,19); QVERIFY(!t.apply(back)); auto jump=input(InputKind::Fence,6,40); jump.monotonicNanos=30*S; QVERIFY(t.apply(jump));
    QCOMPARE(t.total(0,40*S).unknownNanos,20ULL*S);
}
void EquipmentStatisticsTest::dailyBoundaryClippingAndZeroCoverage() {
    const auto midnight=QDateTime::fromString("2026-11-30T16:00:00Z",Qt::ISODate).toSecsSinceEpoch()*S;
    QVector<Interval> spans{{midnight-10*S,midnight+20*S,30ULL*S,State::Active,"",1,2}};
    QVector<Edge> edges{{midnight,true,2}}; QString error;
    auto days=aggregateDays(spans,edges,midnight-10*S,midnight+20*S,&error); QVERIFY2(error.isEmpty(),qPrintable(error)); QCOMPARE(days.size(),2);
    QCOMPARE(days[QDate(2026,11,30)].activeNanos,10ULL*S); QCOMPARE(days[QDate(2026,12,1)].activeNanos,20ULL*S);
    QCOMPARE(days[QDate(2026,11,30)].activations,0ULL); QCOMPARE(days[QDate(2026,12,1)].activations,1ULL);
    Totals empty; QVERIFY(empty.toJson()["activeRate"].isNull()); QVERIFY(empty.toJson()["coverageRate"].isNull());
    Totals clipped; QVERIFY(aggregate({{0,7,10,State::Active,"",1,2}},{},2,5,&clipped)); QCOMPARE(clipped.activeNanos,5ULL);
    QVERIFY(!aggregate({{0,10,10,State::Active,"",1,2},{9,20,11,State::Inactive,"",2,3}},{},0,20,&clipped));
}
void EquipmentStatisticsTest::qualityFaultAndUnmappedAreIndependent() {
    Trace running,fault; QVERIFY(running.apply(input(InputKind::Baseline,1,0,true))); QVERIFY(fault.apply(input(InputKind::Baseline,1,0,false)));
    auto bad=input(InputKind::Observation,2,10,true); bad.quality.test=true; QVERIFY(running.apply(bad));
    QVERIFY(fault.apply(input(InputKind::Observation,2,10,true))); QVERIFY(running.apply(input(InputKind::Fence,3,20))); QVERIFY(fault.apply(input(InputKind::Fence,3,20)));
    QCOMPARE(running.total(0,20*S).unknownNanos,10ULL*S); QCOMPARE(fault.total(0,20*S).activeNanos,10ULL*S);
    auto wrong=input(InputKind::Observation,4,30); wrong.value={{"kind","enumeration"},{"code","on"}}; QVERIFY(fault.apply(wrong)); QCOMPARE(fault.machine.checkpoint().state,State::Unknown);
}
void EquipmentStatisticsTest::replayProducesIdenticalResult() {
    Trace live,replay; QVector<Input> records{input(InputKind::Baseline,1,0,false)};
    for(int i=1;i<=1000;++i)records.append(input(InputKind::Observation,i+1,i,i%2));
    records.append(input(InputKind::Fence,1002,1001));
    for(const auto &r:records)QVERIFY(live.apply(r));
    for(const auto &r:records){QVERIFY(replay.apply(r));Step duplicate;QVERIFY(replay.machine.advance(r,&duplicate));QVERIFY(duplicate.replayed);}
    QCOMPARE(live.total(0,1001*S).toJson(),replay.total(0,1001*S).toJson());
}
void EquipmentStatisticsTest::directoryCapacityAndLosslessTotals() {
    equipment::EquipmentDirectory d;d.projectId="p";d.stations.append({"s","站","",""});d.areas.append({"a","s","",equipment::AreaType::Room,"房间","","",0});
    for(int i=0;i<1998;++i){equipment::Equipment e;e.equipmentId="e"+QString::number(i);e.name=e.equipmentId;e.category="general";e.stationId="s";e.areaId="a";
        e.pointSlots={{"run","运行",{equipment::PointSemantic::SinglePoint},"",false},{"fault","故障",{equipment::PointSemantic::SinglePoint},"",false}};
        e.pointBindings={{"br"+QString::number(i),"run","pr"+QString::number(i)},{"bf"+QString::number(i),"fault","pf"+QString::number(i)}};
        auto fault=mapping();fault.slotId="fault";e.runtimeStatistics=equipment::RuntimeStatisticsConfig{true,mapping(),fault};d.equipment.append(e);}
    QString error;QVERIFY2(equipment::validateEquipmentDirectory(d,&error),qPrintable(error));
    equipment::EquipmentDirectory restored;QVERIFY(equipment::decodeEquipmentDirectory(equipment::encodeEquipmentDirectory(d),&restored));QCOMPARE(restored.equipment.size(),1998);
    d.equipment.append(d.equipment[0]);QVERIFY(!equipment::validateEquipmentDirectory(d));
    Totals exact;exact.activeNanos=9007199254740993ULL;QCOMPARE(exact.toJson()["activeNanos"].toString(),QStringLiteral("9007199254740993"));
}
void EquipmentStatisticsTest::planFreezesExplicitSourcesAndRejectsAmbiguity() {
    SignalMachine blank(mapping(),0);Checkpoint restoredCheckpoint;auto malformed=checkpointJson(blank.checkpoint());
    malformed["lastInputSha256"]="not-hex";QVERIFY(!decodeCheckpoint(malformed,&restoredCheckpoint));
    malformed=checkpointJson(blank.checkpoint());malformed["state"]="active";QVERIFY(!decodeCheckpoint(malformed,&restoredCheckpoint));
    equipment::EquipmentDirectory d;d.projectId="p";d.stations.append({"s","站","",""});
    equipment::Equipment e;e.equipmentId="pump";e.name="水泵";e.category="general";e.stationId="s";
    e.pointSlots={{"run","运行",{equipment::PointSemantic::SinglePoint},"",false}};
    e.pointBindings={{"b","run","p1"}};e.runtimeStatistics=equipment::RuntimeStatisticsConfig{true,mapping(),std::nullopt};d.equipment.append(e);
    QHash<QString,QVector<Source>> sources{{"p1",{{"p1","input1","node1","channel1","singlePoint",true,true,true}}}};
    Plan plan;QString error;QVERIFY(compilePlan(d,"r1",sources,&plan,&error));QCOMPARE(plan.sources.size(),1);
    Plan restored;QVERIFY2(decodePlan(planJson(plan),&restored,&error),qPrintable(error));QCOMPARE(restored.sha256,plan.sha256);
    auto corrupt=planJson(plan);auto definitions=corrupt["devices"].toArray();auto definitionObject=definitions[0].toObject();definitionObject["runningPointId"]="unknown";definitions[0]=definitionObject;corrupt["devices"]=definitions;
    QVERIFY(!decodePlan(corrupt,&restored));QCOMPARE(restored.sha256,plan.sha256);
    const auto original=plan.sha256, definition=plan.devices["pump"].definitionSha256;
    sources["p1"].append(sources["p1"][0]);QVERIFY(!compilePlan(d,"r1",sources,&plan,&error));QCOMPARE(error,QStringLiteral("STATISTICS_SOURCE_NOT_UNIQUE"));QCOMPARE(plan.sha256,original);
    sources["p1"].removeLast();sources["p1"][0].capabilityAvailable=false;QVERIFY(!compilePlan(d,"r1",sources,&plan,&error));QCOMPARE(error,QStringLiteral("STATISTICS_NODE_UNSUPPORTED"));
    sources["p1"][0].capabilityAvailable=true;sources["p1"][0].acquired=false;QVERIFY(!compilePlan(d,"r1",sources,&plan,&error));
    sources["p1"][0].acquired=true;d.equipment[0].name="新名称";QVERIFY(compilePlan(d,"r2",sources,&plan));QCOMPARE(plan.devices["pump"].definitionSha256,definition);QVERIFY(plan.sha256!=original);
    sources["p1"][0].bindingId="input2";QVERIFY(compilePlan(d,"r2",sources,&plan));QVERIFY(plan.devices["pump"].definitionSha256!=definition);
}
QTEST_APPLESS_MAIN(EquipmentStatisticsTest)
#include "test_equipment_statistics.moc"
