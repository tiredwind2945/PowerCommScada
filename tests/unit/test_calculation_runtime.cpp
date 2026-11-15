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
    void pollingStateIsReleasedOnItsWorkerBeforeRestart() {
        using Result=persistence::DbResult<QVector<rules::CalculationConfiguration>>;
        std::atomic_int loads{0},created{0},released{0};std::atomic_bool wrongThread{false};
        QThread *owner=nullptr;bool connected=false;
        app::CalculationRuntime::Loader loader{
            [&]{if(!connected){connected=true;owner=QThread::currentThread();++created;}
                if(owner!=QThread::currentThread())wrongThread=true;++loads;return Result::success({});},
            [&]{if(connected){if(owner!=QThread::currentThread())wrongThread=true;connected=false;++released;}}
        };
        app::CalculationRuntime runtime([](QStringView,QStringView){return realtime::PointPartitionView{};},
            [](QStringView,QStringView){return true;},std::move(loader));
        runtime.start();QTRY_VERIFY(runtime.healthy());QTRY_VERIFY(loads.load()>=2);
        QCOMPARE(created.load(),1);runtime.stop();QCOMPARE(released.load(),1);QVERIFY(!wrongThread.load());
        runtime.start();QTRY_VERIFY(runtime.healthy());QCOMPARE(created.load(),2);
        runtime.stop();QCOMPARE(released.load(),2);QVERIFY(!wrongThread.load());
    }
    void unrelatedInputsDoNotConsumeBudgetOrDropRelatedIntermediateValues() {
        auto a=snapshot("node-a","a",21),b=snapshot("node-b","b",25);
        auto configuration=config();for(auto &d:configuration.definitions){d.maxSkewMillis=10000;for(auto &input:d.inputs)input.maxAgeMillis=10000;}
        auto derived=configuration.definitions.first();derived.pointId="twice";
        derived.inputs={{"maximum","",rules::CalculationValueType::Float64,"C",10000}};
        derived.expression=QJsonDocument::fromJson(R"({"op":"add","args":[{"op":"ref","pointId":"maximum"},{"op":"ref","pointId":"maximum"}]})").object();
        configuration.definitions.append(derived);int reads=0;
        app::CalculationRuntime runtime([&](QStringView node,QStringView){++reads;return node==u"node-a"?a:b;},
            [](QStringView,QStringView){return true;},[configuration]{return persistence::DbResult<QVector<rules::CalculationConfiguration>>::success({configuration});});
        QVector<double> values,derivedValues;QVector<quint64> sequences;
        connect(&runtime,&app::CalculationRuntime::changed,&runtime,[&](const QString &project,const QString &id){
            const auto view=runtime.point(project,id);if(!view||view->boundary||!view->result.succeeded())return;
            if(id==u"maximum"){values.append(std::get<double>(*view->result.value));sequences.append(view->result.evidence["a"].sequence);}
            if(id==u"twice")derivedValues.append(std::get<double>(*view->result.value));
        });
        runtime.start();QTRY_VERIFY(runtime.point(u"project",u"twice").has_value());reads=0;
        auto unrelated=a->points["a"];unrelated.pointId="not-a-dependency";
        a->points["a"].value=33.0;a->nextSequence=32769;
        for(int batch=0;batch<32;++batch){realtime::PointPartitionBatch input{a->identity,1,{}};
            for(int i=0;i<1024;++i){auto point=unrelated;
                if(i==500&&(batch==0||batch==15||batch==31)){point=a->points["a"];point.value=batch==0?31.0:batch==15?32.0:33.0;}
                input.updates.append({quint64(batch*1024+i+1),point});}
            runtime.observe(input);
        }
        QVERIFY(runtime.healthy());QCOMPARE(runtime.rejectedCount(),quint64(0));
        QTRY_COMPARE(values.size(),3);QTRY_COMPARE(derivedValues.size(),3);
        QCOMPARE(values,QVector<double>({31,32,33}));QCOMPARE(derivedValues,QVector<double>({62,64,66}));
        QCOMPARE(sequences,QVector<quint64>({501,15861,32245}));
        QVERIFY(reads<128); // unrelated updates never enter per-sample baseline/reader work
        runtime.stop();
    }
    void nodeQualifiedDependenciesKeepEveryQualityObservation() {
        auto a=snapshot("node-a","a",31),b=snapshot("node-b","b",25);
        auto configuration=config();for(auto &d:configuration.definitions)for(auto &input:d.inputs)input.maxAgeMillis=10000;
        app::CalculationRuntime runtime([&](QStringView node,QStringView){return node==u"node-a"?a:b;},
            [](QStringView,QStringView){return true;},[configuration]{return persistence::DbResult<QVector<rules::CalculationConfiguration>>::success({configuration});});
        QVector<bool> current;QVector<quint64> sequences;
        connect(&runtime,&app::CalculationRuntime::changed,&runtime,[&](const QString &project,const QString &id){
            const auto view=runtime.point(project,id);if(!view||view->boundary)return;
            current.append(view->result.succeeded());sequences.append(view->result.evidence["a"].sequence);
        });
        runtime.start();QTRY_VERIFY(runtime.point(u"project",u"maximum").has_value());
        auto wrong=a->points["a"];wrong.value=QString(9*1024*1024,QLatin1Char('x'));
        runtime.observe({b->identity,1,{{1,wrong}}}); // same logical ID from the wrong node is irrelevant
        QVERIFY(runtime.healthy());QCOMPARE(runtime.rejectedCount(),quint64(0));
        auto good=a->points["a"],bad=good;bad.quality.validity=realtime::Validity::Bad;
        a->nextSequence=4;
        runtime.observe({a->identity,1,{{1,good},{2,bad},{3,good}}});
        QTRY_COMPARE(current.size(),3);QCOMPARE(current,QVector<bool>({true,false,true}));
        QCOMPARE(sequences,QVector<quint64>({1,2,3}));
        QCOMPARE(std::get<double>(*runtime.point(u"project",u"maximum")->result.value),31.0);
        runtime.stop();
    }
    void replacementConfigurationRetiresItsOldPhysicalDependencies() {
        auto a=snapshot("node-a","a",21),b=snapshot("node-b","b",25);
        auto original=config();for(auto &d:original.definitions){d.maxSkewMillis=10000;for(auto &input:d.inputs)input.maxAgeMillis=10000;}
        auto replacement=original;replacement.revisionId="revision-2";
        replacement.definitions[0].inputs[0].pointId="c";
        replacement.definitions[0].expression=QJsonDocument::fromJson(R"({"op":"max","args":[{"op":"ref","pointId":"c"},{"op":"ref","pointId":"b"}]})").object();
        std::atomic_bool replace{false};
        app::CalculationRuntime runtime([&](QStringView node,QStringView){return node==u"node-a"?a:b;},
            [](QStringView,QStringView){return true;},[&]{return persistence::DbResult<QVector<rules::CalculationConfiguration>>::success({replace.load()?replacement:original});});
        runtime.start();QTRY_VERIFY(runtime.point(u"project",u"maximum").has_value());
        const auto previous=*runtime.point(u"project",u"maximum");
        const auto proof=runtime.executionGuard(u"project",u"revision",previous.executionId);
        auto c=a->points["a"];c.pointId="c";c.bindingId="binding-c";c.value=40.0;
        a->points.insert("c",c);a->sourceGenerations.insert(c.bindingId,1);
        a->identity.configRevision="revision-2";b->identity.configRevision="revision-2";replace=true;
        QTRY_VERIFY_WITH_TIMEOUT(runtime.point(u"project",u"maximum")&&runtime.point(u"project",u"maximum")->revisionId==u"revision-2",2500);
        QVERIFY(!proof());QCOMPARE(std::get<double>(*runtime.point(u"project",u"maximum")->result.value),40.0);
        auto removed=a->points["a"];removed.value=QString(9*1024*1024,QLatin1Char('x'));
        for(int i=0;i<129;++i)runtime.observe({a->identity,1,{{quint64(i+1),removed}}});
        QVERIFY(runtime.healthy());QCOMPARE(runtime.rejectedCount(),quint64(0));
        c.value=41.0;a->points["c"]=c;a->nextSequence=2;runtime.observe({a->identity,1,{{1,c}}});
        QTRY_COMPARE(std::get<double>(*runtime.point(u"project",u"maximum")->result.value),41.0);
        runtime.stop();runtime.start();QTRY_VERIFY(runtime.healthy());
        runtime.observe({a->identity,1,{{2,removed}}});QVERIFY(runtime.healthy());
        QCOMPARE(runtime.rejectedCount(),quint64(0));runtime.stop();
    }
    void baselineExpiryDoesNotRefreshFromUnchangedSnapshot() {
        auto a=snapshot("node-a","a",21),b=snapshot("node-b","b",25);bool admitted=true;
        app::CalculationRuntime runtime([&](QStringView node,QStringView){return node==u"node-a"?a:b;},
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
        app::CalculationRuntime runtime([&](QStringView node,QStringView){return node==u"node-a"?a:b;},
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
        app::CalculationRuntime runtime([&](QStringView node,QStringView){return node==u"node-a"?a:b;},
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
        app::CalculationRuntime runtime([&](QStringView node,QStringView){return node==u"node-a"?a:b;},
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
        app::CalculationRuntime runtime([&](QStringView node,QStringView){return node==u"node-a"?a:b;},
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
        app::CalculationRuntime runtime([&](QStringView node,QStringView){return node==u"node-a"?a:b;},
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
