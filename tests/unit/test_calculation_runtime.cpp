#include "powercommscada/app/CalculationRuntime.h"
#include <QJsonDocument>
#include <QTest>
using namespace powercommscada;
namespace {
rules::CalculationConfiguration config() {
    rules::CalculationDefinition d;d.pointId="maximum";d.unit="C";d.maxSkewMillis=1000;
    d.inputs={{"a","node-a",rules::CalculationValueType::Float64,"C",150},
        {"b","node-b",rules::CalculationValueType::Float64,"C",150}};
    d.expression=QJsonDocument::fromJson(R"({"op":"max","args":[{"op":"ref","pointId":"a"},{"op":"ref","pointId":"b"}]})").object();
    return {"project","revision",{d}};
}
std::shared_ptr<realtime::PointPartitionSnapshot> snapshot(QString node,QString point,double value) {
    auto s=std::make_shared<realtime::PointPartitionSnapshot>();
    s->identity={"project",node,"instance","revision","stream"};s->sessionEpoch=1;s->nextSequence=1;s->snapshotId="snapshot";
    realtime::PointState p;p.pointId=point;p.bindingId="binding";p.channelId="channel";p.sourceGeneration=1;p.value=value;
    p.quality.validity=realtime::Validity::Good;p.quality.freshness=realtime::Freshness::Fresh;p.receivedTime={10,0};
    s->points.insert(point,p);s->sourceGenerations.insert(p.bindingId,1);return s;
}
}
class CalculationRuntimeTest:public QObject {
    Q_OBJECT
private slots:
    void baselineExpiryDoesNotRefreshFromUnchangedSnapshot() {
        auto a=snapshot("node-a","a",21),b=snapshot("node-b","b",25);bool admitted=true;
        app::CalculationRuntime runtime({}, {},[&](QStringView node,QStringView){return node==u"node-a"?a:b;},
            [&](QStringView,QStringView){return admitted;},[]{return persistence::DbResult<QVector<rules::CalculationConfiguration>>::success({config()});});
        runtime.start();QTRY_VERIFY(runtime.point(u"project",u"maximum").has_value());
        auto point=*runtime.point(u"project",u"maximum");QVERIFY(point.result.succeeded());
        QCOMPARE(std::get<double>(*point.result.value),25.0);QVERIFY(!point.executionId.isEmpty());QVERIFY(point.sequence>0);
        const auto json=app::calculatedPointJson(point);QVERIFY(!json.contains("nodeId"));QVERIFY(!json.contains("bindingId"));
        QCOMPARE(json["sourceKind"].toString(),QString("calculated"));QVERIFY(json["sourceTime"].isNull());
        QTRY_VERIFY(!runtime.point(u"project",u"maximum")->result.succeeded());
        QCOMPARE(runtime.point(u"project",u"maximum")->result.errorCode,QString("CALCULATION_INPUT_EXPIRED"));
        admitted=false;QVERIFY(!runtime.point(u"project",u"maximum"));runtime.stop();QVERIFY(!runtime.healthy());
    }
    void staleQueuedStreamCannotReviveCurrentInputs() {
        auto a=snapshot("node-a","a",21),b=snapshot("node-b","b",25);
        app::CalculationRuntime runtime({}, {},[&](QStringView node,QStringView){return node==u"node-a"?a:b;},
            [](QStringView,QStringView){return true;},[]{return persistence::DbResult<QVector<rules::CalculationConfiguration>>::success({config()});});
        runtime.start();QTRY_VERIFY(runtime.point(u"project",u"maximum").has_value());
        auto old=a->points["a"];old.value=99.0;
        runtime.observe({a->identity,1,{{1,old}}});
        a->identity.streamId="replacement";a->sessionEpoch=2;a->points["a"].value=22.0;
        QTest::qWait(60);
        auto current=*runtime.point(u"project",u"maximum");QVERIFY(current.result.succeeded());
        QCOMPARE(std::get<double>(*current.result.value),25.0);
        QCOMPARE(current.result.evidence["a"].streamId,QString("replacement"));
        runtime.stop();
    }
    void replacementBaselinePrecedesLiveAndNeverRewindsEvidence() {
        auto a=snapshot("node-a","a",21),b=snapshot("node-b","b",25);
        auto configuration=config();for(auto &d:configuration.definitions)for(auto &input:d.inputs)input.maxAgeMillis=10000;
        app::CalculationRuntime runtime({}, {},[&](QStringView node,QStringView){return node==u"node-a"?a:b;},
            [](QStringView,QStringView){return true;},[configuration]{return persistence::DbResult<QVector<rules::CalculationConfiguration>>::success({configuration});});
        QVector<app::CalculatedPointView> changes;
        connect(&runtime,&app::CalculationRuntime::changed,&runtime,[&](const QString &project,const QString &id){
            if(auto value=runtime.point(project,id))changes.append(*value);
        });
        runtime.start();QTRY_VERIFY(runtime.point(u"project",u"maximum").has_value());
        const auto original=*runtime.point(u"project",u"maximum");
        const auto originalProof=runtime.executionGuard(u"project",u"revision",original.executionId);
        changes.clear();
        a->identity.streamId="replacement";a->sessionEpoch=2;a->snapshotId="replacement-snapshot";
        a->points["a"].value=40.0;a->nextSequence=6;
        // This already belongs to the new snapshot. Queue it before the 50ms
        // timer gets a chance to discover the replacement.
        runtime.observe({a->identity,2,{{5,a->points["a"]}}});
        QTRY_VERIFY(!changes.isEmpty());
        QVERIFY(!originalProof());const auto replacement=*runtime.point(u"project",u"maximum");
        QCOMPARE(std::get<double>(*replacement.result.value),40.0);QVERIFY(replacement.boundary);
        QVERIFY(replacement.executionId!=original.executionId);
        for(const auto &change:changes)if(change.result.succeeded())QVERIFY(change.boundary);
        QCOMPARE(replacement.result.evidence["a"].sequence,quint64(6));
        auto late=a->points["a"];late.value=99.0;
        runtime.observe({a->identity,2,{{5,late}}});QTest::qWait(10);
        QCOMPARE(std::get<double>(*runtime.point(u"project",u"maximum")->result.value),40.0);
        a->points["a"].value=41.0;a->nextSequence=7;
        runtime.observe({a->identity,2,{{6,a->points["a"]}}});
        QTRY_COMPARE(std::get<double>(*runtime.point(u"project",u"maximum")->result.value),41.0);
        QVERIFY(!runtime.point(u"project",u"maximum")->boundary);
        runtime.observe({a->identity,2,{{6,late}}});QTest::qWait(10);
        QCOMPARE(std::get<double>(*runtime.point(u"project",u"maximum")->result.value),41.0);
        const auto proof=runtime.executionGuard(u"project",u"revision",replacement.executionId);
        a->points["a"].sourceGeneration=2;a->sourceGenerations["binding"]=2;a->points["a"].value=42.0;a->nextSequence=8;
        runtime.observe({a->identity,2,{{7,a->points["a"]}}});
        QTRY_VERIFY(runtime.point(u"project",u"maximum")->executionId!=replacement.executionId);
        QVERIFY(!proof());QVERIFY(runtime.point(u"project",u"maximum")->boundary);
        QCOMPARE(runtime.point(u"project",u"maximum")->result.evidence["a"].sourceGeneration,quint64(2));
        const auto unchanged=*runtime.point(u"project",u"maximum");changes.clear();a->snapshotId="resynchronization";
        runtime.observe({a->identity,2,{}});QTRY_VERIFY(!changes.isEmpty());
        QVERIFY(runtime.point(u"project",u"maximum")->executionId!=unchanged.executionId);
        QVERIFY(runtime.point(u"project",u"maximum")->boundary);
        runtime.stop();
    }
    void byteBudgetAndExecutionInvalidationCloseOldProofs() {
        auto a=snapshot("node-a","a",21),b=snapshot("node-b","b",25);
        app::CalculationRuntime runtime({}, {},[&](QStringView node,QStringView){return node==u"node-a"?a:b;},
            [](QStringView,QStringView){return true;},[]{return persistence::DbResult<QVector<rules::CalculationConfiguration>>::success({config()});});
        runtime.start();QTRY_VERIFY(runtime.point(u"project",u"maximum").has_value());
        const auto first=*runtime.point(u"project",u"maximum");
        const auto proof=runtime.executionGuard(u"project",u"revision",first.executionId);QVERIFY(proof());
        runtime.invalidate(u"project");QVERIFY(!proof());QVERIFY(!runtime.point(u"project",u"maximum"));
        QTest::qWait(60);QVERIFY(!runtime.point(u"project",u"maximum"));
        QTRY_VERIFY_WITH_TIMEOUT(runtime.point(u"project",u"maximum").has_value(),2000);
        const auto next=*runtime.point(u"project",u"maximum");QVERIFY(next.executionId!=first.executionId);
        const auto nextProof=runtime.executionGuard(u"project",u"revision",next.executionId);QVERIFY(nextProof());
        auto oversized=a->points["a"];oversized.value=QString(9*1024*1024,QLatin1Char('x'));
        runtime.observe({a->identity,1,{{1,oversized}}});
        QVERIFY(!runtime.healthy());QVERIFY(!nextProof());QCOMPARE(runtime.rejectedCount(),quint64(1));
        runtime.stop();
    }
    void lostQueueProofRemainsInvalidUntilExplicitRestart() {
        auto a=snapshot("node-a","a",21),b=snapshot("node-b","b",25);
        app::CalculationRuntime runtime({}, {},[&](QStringView node,QStringView){return node==u"node-a"?a:b;},
            [](QStringView,QStringView){return true;},[]{return persistence::DbResult<QVector<rules::CalculationConfiguration>>::success({config()});});
        runtime.start();QTRY_VERIFY(runtime.point(u"project",u"maximum").has_value());
        realtime::PointPartitionBatch batch{a->identity,1,{}};batch.updates.fill({1,a->points["a"]},8193);runtime.observe(batch);
        QVERIFY(!runtime.healthy());QVERIFY(runtime.rejectedCount()>0);QVERIFY(!runtime.point(u"project",u"maximum")->result.succeeded());
        QTest::qWait(60);QVERIFY(!runtime.point(u"project",u"maximum")->result.succeeded());
        runtime.stop();runtime.start();QTRY_VERIFY(runtime.healthy());QVERIFY(runtime.point(u"project",u"maximum")->result.succeeded());
    }
    void reconciledScopeCreatesNewExecutionWithoutRevivingOldQueuedInput() {
        auto a=snapshot("node-a","a",21),b=snapshot("node-b","b",25);bool admitted=true;
        auto configuration=config();for(auto &definition:configuration.definitions)for(auto &input:definition.inputs)input.maxAgeMillis=10000;
        app::CalculationRuntime runtime({}, {},[&](QStringView node,QStringView){return node==u"node-a"?a:b;},
            [&](QStringView,QStringView){return admitted;},[configuration]{return persistence::DbResult<QVector<rules::CalculationConfiguration>>::success({configuration});});
        runtime.start();QTRY_VERIFY(runtime.point(u"project",u"maximum").has_value());
        const auto original=*runtime.point(u"project",u"maximum");
        const auto oldProof=runtime.executionGuard(u"project",u"revision",original.executionId);QVERIFY(oldProof());
        auto late=a->points["a"];late.value=99.0;runtime.observe({a->identity,1,{{1,late}}});
        admitted=false;runtime.invalidate(u"project");QVERIFY(!oldProof());
        b->identity.streamId="reconnected";b->sessionEpoch=2;b->snapshotId="new-source-proof";
        QTest::qWait(1100);QVERIFY(!runtime.point(u"project",u"maximum"));
        QVERIFY(!oldProof());
        admitted=true;
        QTRY_VERIFY(runtime.point(u"project",u"maximum").has_value());
        const auto current=*runtime.point(u"project",u"maximum");
        QVERIFY(current.result.succeeded());QCOMPARE(std::get<double>(*current.result.value),25.0);
        QVERIFY(current.executionId!=original.executionId);QVERIFY(!oldProof());
        QVERIFY(runtime.executionGuard(u"project",u"revision",current.executionId)());
        QCOMPARE(current.result.evidence["b"].streamId,QString("reconnected"));
        QCOMPARE(current.result.evidence["b"].sequence,b->nextSequence);
        runtime.stop();
    }
};
QTEST_GUILESS_MAIN(CalculationRuntimeTest)
#include "test_calculation_runtime.moc"
