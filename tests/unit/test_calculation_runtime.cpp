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
realtime::PointPartitionSnapshot coverageSnapshot() {
    auto s=*snapshot("node-a","a",21);s.points.clear();s.sourceGenerations.clear();
    const QVector<PowerComm::ForwardWire::PointCoverageBinding> bindings{
        {"a","shared","channel-a","iec104","float64",13},
        {"c","shared","channel-a","iec104","float64",13},
        {"b","healthy","channel-b","iec104","float64",13},
        {"missing","missing-binding","channel-a","iec104","float64",13}};
    s.coverage=realtime::PointCoverageSnapshot{PowerComm::ForwardWire::pointCoverageCatalogDigest(u"project",u"revision",u"node-a",bindings),{}};
    for(const auto &binding:bindings){
        const bool missing=binding.pointId=="missing";
        s.coverage->entries.insert(binding.pointId,{binding,missing?realtime::PointAvailability::MissingFirstValue:realtime::PointAvailability::Current,1});
        if(!missing){auto p=snapshot("node-a",binding.pointId,21)->points[binding.pointId];
            p.bindingId=binding.bindingId;p.channelId=binding.channelId;s.points.insert(p.pointId,p);s.sourceGenerations.insert(p.bindingId,1);}
    }
    return s;
}
rules::CalculationConfiguration coverageConfiguration() {
    auto configuration=config();const auto prototype=configuration.definitions[0];configuration.definitions.clear();
    for(const auto &id:QStringList{"a","b","c","missing"}){
        auto d=prototype;d.pointId=id+"-only";d.inputs={{id,"node-a",rules::CalculationValueType::Float64,"C",10000}};
        d.expression={{"op","ref"},{"pointId",id}};configuration.definitions.append(d);
    }
    auto d=prototype;d.pointId="chain";d.inputs={{"a-only","",rules::CalculationValueType::Float64,"C",10000}};
    d.expression={{"op","ref"},{"pointId","a-only"}};configuration.definitions.append(d);return configuration;
}
}
class CalculationRuntimeTest:public QObject {
    Q_OBJECT
private slots:
    void orderedCoverageCannotSkipLossRecoveryOrIntermediateQuality() {
        using namespace realtime;
        PointPartitionStore store;QVERIFY(store.installSnapshot(coverageSnapshot()));
        app::CalculationRuntime runtime([&](QStringView,QStringView){return store.readView();},
            [](QStringView,QStringView){return true;},[]{return persistence::DbResult<QVector<rules::CalculationConfiguration>>::success({coverageConfiguration()});});
        runtime.start();QTRY_VERIFY(runtime.point(u"project",u"chain").has_value());
        const auto healthy=*runtime.point(u"project",u"b-only");
        const auto healthyProof=runtime.executionGuard(u"project",u"revision",healthy.executionId,u"b-only");
        const auto old=*runtime.point(u"project",u"a-only");
        const auto oldProof=runtime.executionGuard(u"project",u"revision",old.executionId,u"a-only");
        const auto chainProof=runtime.executionGuard(u"project",u"revision",runtime.point(u"project",u"chain")->executionId,u"chain");
        QVector<app::CalculatedPointView> changes;QVector<std::function<bool()>> blockedProofs;
        connect(&runtime,&app::CalculationRuntime::changed,&runtime,[&](const QString &project,const QString &id){
            if(id!="a-only")return;const auto value=runtime.point(project,id);if(!value)return;changes.append(*value);
            const auto guard=runtime.executionGuard(project,u"revision",value->executionId,id);
            if(!guard())blockedProofs.append(guard);
        });
        auto a=*store.readView().point(u"a");a.value=30.0;
        auto bad=a;bad.quality.validity=Validity::Bad;
        auto b=*store.readView().point(u"b");b.value=99.0;
        const auto before=store.readView();
        PointEvidenceBatch first{before.identity(),1,before.catalogDigest(),{
            {1,PointEvidenceKind::Observation,"a",PointAvailability::Current,a},
            {2,PointEvidenceKind::PointUnavailable,"a",PointAvailability::SourceUnavailable,{}},
            {3,PointEvidenceKind::Baseline,"a",PointAvailability::Current,a},
            {4,PointEvidenceKind::Observation,"a",PointAvailability::Current,bad}}};
        QVERIFY(runtime.evidence(first,before));QVERIFY(!oldProof());QVERIFY(!chainProof());QVERIFY(healthyProof());
        QVERIFY(store.applyEvidence(first));
        const auto secondBefore=store.readView();a.value=40.0;
        PointEvidenceBatch second{secondBefore.identity(),1,secondBefore.catalogDigest(),{
            {5,PointEvidenceKind::ChannelUnavailable,"channel-a",PointAvailability::ChannelDisconnected,{}},
            {6,PointEvidenceKind::Observation,"b",PointAvailability::Current,b},
            {7,PointEvidenceKind::Baseline,"a",PointAvailability::Current,a},
            {8,PointEvidenceKind::Observation,"a",PointAvailability::Current,a}}};
        QVERIFY(runtime.evidence(second,secondBefore));QVERIFY(store.applyEvidence(second));
        // The latest reader already contains recovery before the FIFO starts.
        QTRY_COMPARE(changes.size(),7);
        QCOMPARE(changes[0].result.evidence["a"].sequence,quint64(1));QVERIFY(!changes[0].boundary);
        QCOMPARE(changes[1].result.errorCode,QString("CALCULATION_INPUT_MISSING"));QVERIFY(changes[1].boundary);
        QVERIFY(changes[2].boundary);QVERIFY(changes[2].result.succeeded());
        QVERIFY(!changes[3].boundary);QVERIFY(!changes[3].result.succeeded());
        QCOMPARE(changes[3].result.evidence["a"].quality.validity,Validity::Bad);
        QVERIFY(changes[4].boundary);QVERIFY(!changes[4].result.succeeded());
        QVERIFY(changes[5].boundary);QVERIFY(changes[5].result.succeeded());
        QVERIFY(!changes[6].boundary);QCOMPARE(changes[6].result.evidence["a"].sequence,quint64(8));
        QVERIFY(!blockedProofs.isEmpty());for(const auto &proof:blockedProofs)QVERIFY(!proof());
        QVERIFY(!oldProof());QVERIFY(!chainProof());QVERIFY(healthyProof());
        QCOMPARE(runtime.point(u"project",u"b-only")->executionId,healthy.executionId);
        QCOMPARE(std::get<double>(*runtime.point(u"project",u"b-only")->result.value),99.0);
        QVERIFY(runtime.point(u"project",u"b-only")->sequence>healthy.sequence);
        const auto final=*runtime.point(u"project",u"a-only");
        QVERIFY(runtime.executionGuard(u"project",u"revision",final.executionId,u"a-only")());
        QVERIFY(!runtime.point(u"project",u"c-only")->result.succeeded());runtime.stop();
    }
    void coverageFirstValueGenerationAndMalformedBatchRespectClosures() {
        using namespace realtime;
        PointPartitionStore store;QVERIFY(store.installSnapshot(coverageSnapshot()));
        app::CalculationRuntime runtime([&](QStringView,QStringView){return store.readView();},
            [](QStringView,QStringView){return true;},[]{return persistence::DbResult<QVector<rules::CalculationConfiguration>>::success({coverageConfiguration()});});
        runtime.start();QTRY_VERIFY(runtime.point(u"project",u"chain").has_value());
        const auto healthy=*runtime.point(u"project",u"b-only"),original=*runtime.point(u"project",u"a-only");
        const auto siblingProof=runtime.executionGuard(u"project",u"revision",runtime.point(u"project",u"c-only")->executionId,u"c-only");
        auto missing=*snapshot("node-a","missing",45);auto p=missing.points["missing"];p.bindingId="missing-binding";p.channelId="channel-a";
        auto a=*store.readView().point(u"a");a.sourceGeneration=2;a.value=55.0;
        auto before=store.readView();PointEvidenceBatch first{before.identity(),1,before.catalogDigest(),{
            {1,PointEvidenceKind::Baseline,"missing",PointAvailability::Current,p},
            {2,PointEvidenceKind::Baseline,"a",PointAvailability::Current,a},
            {3,PointEvidenceKind::Baseline,"a",PointAvailability::Current,a}}};
        QVERIFY(runtime.evidence(first,before));QVERIFY(!siblingProof());QVERIFY(store.applyEvidence(first));
        QTRY_VERIFY(runtime.point(u"project",u"missing-only")->result.succeeded());
        QTRY_VERIFY(runtime.point(u"project",u"a-only")->result.evidence["a"].sequence==4);
        QVERIFY(runtime.point(u"project",u"missing-only")->boundary);QVERIFY(!runtime.point(u"project",u"c-only")->result.succeeded());
        QVERIFY(runtime.point(u"project",u"a-only")->executionId!=original.executionId);
        QCOMPARE(runtime.point(u"project",u"b-only")->sequence,healthy.sequence);
        QCOMPARE(runtime.point(u"project",u"b-only")->executionId,healthy.executionId);
        const auto guard=runtime.executionGuard(u"project",u"revision",healthy.executionId,u"b-only");QVERIFY(guard());
        // A valid prefix followed by a gap is rejected before any calculation.
        before=store.readView();PointEvidenceBatch invalid{before.identity(),1,before.catalogDigest(),{
            {4,PointEvidenceKind::Observation,"a",PointAvailability::Current,a},
            {6,PointEvidenceKind::PointUnavailable,"a",PointAvailability::SourceUnavailable,{}}}};
        QVERIFY(!runtime.evidence(invalid,before));QVERIFY(!guard());QVERIFY(!runtime.point(u"project",u"a-only"));
        QCOMPARE(store.readView().nextSequence(),quint64(4));runtime.stop();
    }
    void coverageQueueLossAndRetiredSessionCannotReopenProofs_data() {
        QTest::addColumn<int>("mode");
        QTest::newRow("frame-budget")<<0;QTest::newRow("record-budget")<<1;
        QTest::newRow("retired-session")<<2;QTest::newRow("revoked")<<3;
    }
    void realBadQualityRetiresOnlyDependentProofBeforeCommit() {
        using namespace realtime;
        PointPartitionStore store;QVERIFY(store.installSnapshot(coverageSnapshot()));
        app::CalculationRuntime runtime([&](QStringView,QStringView){return store.readView();},
            [](QStringView,QStringView){return true;},[]{return persistence::DbResult<QVector<rules::CalculationConfiguration>>::success({coverageConfiguration()});});
        runtime.start();QTRY_VERIFY(runtime.point(u"project",u"chain").has_value());
        const auto old=*runtime.point(u"project",u"a-only"),healthy=*runtime.point(u"project",u"b-only");
        const auto oldProof=runtime.executionGuard(u"project",u"revision",old.executionId,u"a-only");
        const auto healthyProof=runtime.executionGuard(u"project",u"revision",healthy.executionId,u"b-only");
        QVector<bool> succeeded;QVector<bool> boundaries;
        connect(&runtime,&app::CalculationRuntime::changed,&runtime,[&](const QString &project,const QString &point){
            if(point!="a-only")return;const auto view=runtime.point(project,point);if(!view)return;
            succeeded.append(view->result.succeeded());boundaries.append(view->boundary);
        });
        auto good=*store.readView().point(u"a"),bad=good;bad.quality.validity=Validity::Bad;
        const auto view=store.readView();PointEvidenceBatch input{view.identity(),1,view.catalogDigest(),{
            {1,PointEvidenceKind::Observation,"a",PointAvailability::Current,bad},
            {2,PointEvidenceKind::Observation,"a",PointAvailability::Current,good}}};
        bool retiredBeforeCommit=false;
        QVERIFY(store.admitEvidence(input,[&](const auto &batch,const auto &before){
            const auto accepted=runtime.evidence(batch,before);
            retiredBeforeCommit=!oldProof()&&healthyProof()&&store.readView().nextSequence()==1;
            return accepted;
        }));
        QVERIFY(retiredBeforeCommit);QTRY_COMPARE(succeeded.size(),2);
        QCOMPARE(succeeded,QVector<bool>({false,true}));QCOMPARE(boundaries,QVector<bool>({false,false}));
        QVERIFY(!oldProof());QVERIFY(healthyProof());
        QCOMPARE(runtime.point(u"project",u"b-only")->executionId,healthy.executionId);
        QCOMPARE(runtime.point(u"project",u"b-only")->sequence,healthy.sequence);runtime.stop();
    }
    void coverageQueueLossAndRetiredSessionCannotReopenProofs() {
        QFETCH(int,mode);using namespace realtime;
        PointPartitionStore store;QVERIFY(store.installSnapshot(coverageSnapshot()));bool admitted=true;
        app::CalculationRuntime runtime([&](QStringView,QStringView){return store.readView();},
            [&](QStringView,QStringView){return admitted;},[]{return persistence::DbResult<QVector<rules::CalculationConfiguration>>::success({coverageConfiguration()});});
        runtime.start();QTRY_VERIFY(runtime.point(u"project",u"chain").has_value());
        const auto old=*runtime.point(u"project",u"b-only");
        const auto proof=runtime.executionGuard(u"project",u"revision",old.executionId,u"b-only");
        auto a=*store.readView().point(u"a");a.value=99.0;
        const int count=mode==0?129:mode==1?9:1,records=mode==1?1024:1;
        for(int i=0;i<count;++i){
            const auto before=store.readView();PointEvidenceBatch batch{before.identity(),1,before.catalogDigest(),{}};
            for(int j=0;j<records;++j)batch.changes.append({before.nextSequence()+quint64(j),PointEvidenceKind::Observation,"a",PointAvailability::Current,a});
            const bool accepted=runtime.evidence(batch,before);
            QCOMPARE(accepted,mode>=2||i<count-1);if(accepted)QVERIFY(store.applyEvidence(batch));
        }
        if(mode<2){
            QVERIFY(!runtime.healthy());QVERIFY(!proof());QCOMPARE(runtime.rejectedCount(),quint64(1));
            QTest::qWait(100);QVERIFY(!runtime.healthy());QVERIFY(!proof());
            QVERIFY(!runtime.point(u"project",u"a-only")->result.succeeded());
        }else{
            if(mode==2)store.markStale();else admitted=false;
            // point() denies the revoked admission immediately; let the queued
            // worker run before checking that its old atomic fence is retired.
            QTRY_VERIFY(!proof());QVERIFY(!runtime.point(u"project",u"a-only"));
        }
        runtime.stop();
    }
    void bindingGenerationRetiresOnlyItsOldSiblingPoints() {
        auto node=snapshot("node-a","a",21);
        auto sibling=node->points["a"];sibling.pointId="b";sibling.value=22.0;node->points.insert("b",sibling);
        auto separate=sibling;separate.pointId="c";separate.bindingId="separate";separate.value=23.0;
        node->points.insert("c",separate);node->sourceGenerations.insert("separate",1);
        auto configuration=config();const auto prototype=configuration.definitions[0];configuration.definitions.clear();
        for(const auto &id:QStringList{"a","b","c"}){
            auto definition=prototype;definition.pointId=id+"-only";
            definition.inputs={{id,"node-a",rules::CalculationValueType::Float64,"C",10000}};
            definition.expression={{"op","ref"},{"pointId",id}};configuration.definitions.append(definition);
        }
        app::CalculationRuntime runtime([&](QStringView,QStringView){return node;},
            [](QStringView,QStringView){return true;},[configuration]{return persistence::DbResult<QVector<rules::CalculationConfiguration>>::success({configuration});});
        runtime.start();QTRY_VERIFY(runtime.point(u"project",u"c-only").has_value());
        const auto healthy=*runtime.point(u"project",u"c-only");
        const auto oldSibling=*runtime.point(u"project",u"b-only");
        const auto oldProof=runtime.executionGuard(u"project",u"revision",oldSibling.executionId,u"b-only");
        node->points["a"].sourceGeneration=2;node->sourceGenerations["binding"]=2;node->nextSequence=3;
        // The immutable point store retains the last sibling value as stale;
        // it must not be used as current evidence in the binding's new epoch.
        node->points["b"].quality.freshness=realtime::Freshness::Stale;
        sibling.value=99.0;runtime.observe({node->identity,1,{{2,sibling}}});
        QTRY_VERIFY(!runtime.point(u"project",u"b-only")->result.succeeded());
        QVERIFY(!oldProof());QCOMPARE(runtime.point(u"project",u"c-only")->executionId,healthy.executionId);
        QCOMPARE(runtime.point(u"project",u"c-only")->sequence,healthy.sequence);
        sibling.value=24.0;sibling.sourceGeneration=2;node->points["b"]=sibling;node->nextSequence=4;
        runtime.observe({node->identity,1,{{3,sibling}}});
        QTRY_VERIFY(runtime.point(u"project",u"b-only")->result.succeeded());
        QVERIFY(runtime.point(u"project",u"b-only")->boundary);
        QCOMPARE(std::get<double>(*runtime.point(u"project",u"b-only")->result.value),24.0);
        QCOMPARE(runtime.point(u"project",u"c-only")->sequence,healthy.sequence);runtime.stop();
    }
    void firstValueAndGenerationChangesWithinOneNodeKeepOtherOutputsCurrent() {
        auto node=snapshot("node-a","b",25);
        auto configuration=config();
        auto aOnly=configuration.definitions[0];aOnly.pointId="a-only";aOnly.inputs.removeLast();
        aOnly.inputs[0].maxAgeMillis=10000;
        aOnly.expression=QJsonDocument::fromJson(R"({"op":"ref","pointId":"a"})").object();
        auto bOnly=aOnly;bOnly.pointId="b-only";bOnly.inputs[0].pointId="b";
        bOnly.expression=QJsonDocument::fromJson(R"({"op":"ref","pointId":"b"})").object();
        configuration.definitions={aOnly,bOnly};
        bool admitted=true;
        app::CalculationRuntime runtime([&](QStringView,QStringView){return node;},
            [&](QStringView,QStringView){return admitted;},[configuration]{return persistence::DbResult<QVector<rules::CalculationConfiguration>>::success({configuration});});
        runtime.start();QTRY_VERIFY(runtime.point(u"project",u"b-only").has_value());
        QVERIFY(runtime.point(u"project",u"b-only")->result.succeeded());
        QCOMPARE(runtime.point(u"project",u"a-only")->result.errorCode,QString("CALCULATION_INPUT_MISSING"));
        const auto healthy=*runtime.point(u"project",u"b-only");
        const auto healthyGuard=runtime.executionGuard(u"project",u"revision",healthy.executionId,u"b-only");
        QVERIFY(!runtime.executionGuard(u"project",u"revision",healthy.executionId,u"a-only")());
        auto first=snapshot("node-a","a",30)->points["a"];first.bindingId="binding-a";
        node->points.insert("a",first);node->sourceGenerations.insert(first.bindingId,1);node->nextSequence=2;
        runtime.observe({node->identity,1,{{1,first}}});
        QTRY_VERIFY(runtime.point(u"project",u"a-only")->result.succeeded());
        QVERIFY(runtime.point(u"project",u"a-only")->boundary);
        QCOMPARE(runtime.point(u"project",u"b-only")->executionId,healthy.executionId);
        QCOMPARE(runtime.point(u"project",u"b-only")->sequence,healthy.sequence);
        const auto firstView=*runtime.point(u"project",u"a-only");
        const auto firstGuard=runtime.executionGuard(u"project",u"revision",firstView.executionId,u"a-only");
        // Queue an old-generation callback before installing the new source.
        auto old=first;old.value=99.0;runtime.observe({node->identity,1,{{2,old}}});
        first.sourceGeneration=2;first.value=31.0;node->points["a"]=first;
        node->sourceGenerations[first.bindingId]=2;node->nextSequence=3;
        QTRY_VERIFY(runtime.point(u"project",u"a-only")->executionId!=firstView.executionId);
        QVERIFY(!firstGuard());QVERIFY(healthyGuard());
        QCOMPARE(std::get<double>(*runtime.point(u"project",u"a-only")->result.value),31.0);
        QVERIFY(runtime.point(u"project",u"a-only")->boundary);
        QCOMPARE(runtime.point(u"project",u"b-only")->sequence,healthy.sequence);
        QVector<bool> qualityResults;
        connect(&runtime,&app::CalculationRuntime::changed,&runtime,[&](const QString &project,const QString &point){
            if(point!=u"a-only")return;
            const auto view=runtime.point(project,point);if(view&&!view->boundary)qualityResults.append(view->result.succeeded());
        });
        auto bad=first;bad.quality.validity=realtime::Validity::Bad;
        node->nextSequence=5;
        runtime.observe({node->identity,1,{{3,bad},{4,first}}});
        QTRY_COMPARE(qualityResults,QVector<bool>({false,true}));
        QCOMPARE(runtime.point(u"project",u"b-only")->sequence,healthy.sequence);
        QVERIFY(healthyGuard());
        admitted=false;QTRY_VERIFY(!healthyGuard());QVERIFY(!runtime.point(u"project",u"b-only"));
        admitted=true;QTRY_VERIFY(runtime.point(u"project",u"b-only").has_value());
        QVERIFY(runtime.point(u"project",u"b-only")->executionId!=healthy.executionId);
        QVERIFY(runtime.point(u"project",u"b-only")->boundary);
        runtime.stop();
    }
    void missingAndReturningSourceOnlyReplaceDependentExecutions() {
        auto a=snapshot("node-a","a",21),b=snapshot("node-b","b",25);
        auto configuration=config();
        for(auto &definition:configuration.definitions){definition.maxSkewMillis=10000;for(auto &input:definition.inputs)input.maxAgeMillis=10000;}
        auto independent=configuration.definitions.first();independent.pointId="independent";
        independent.inputs.removeFirst();
        independent.expression=QJsonDocument::fromJson(R"({"op":"ref","pointId":"b"})").object();
        configuration.definitions.append(independent);
        auto chained=independent;chained.pointId="chained";
        chained.inputs={{"maximum","",rules::CalculationValueType::Float64,"C",10000}};
        chained.expression=QJsonDocument::fromJson(R"({"op":"ref","pointId":"maximum"})").object();
        configuration.definitions.append(chained);
        app::CalculationRuntime runtime([&](QStringView node,QStringView){return node==u"node-a"?a:b;},
            [](QStringView,QStringView){return true;},[configuration]{return persistence::DbResult<QVector<rules::CalculationConfiguration>>::success({configuration});});
        runtime.start();QTRY_VERIFY(runtime.point(u"project",u"chained").has_value());
        const auto healthy=*runtime.point(u"project",u"independent");
        const auto affected=*runtime.point(u"project",u"maximum");
        const auto transitive=*runtime.point(u"project",u"chained");
        const auto healthyProof=runtime.executionGuard(u"project",u"revision",healthy.executionId,u"independent");
        const auto oldProof=runtime.executionGuard(u"project",u"revision",affected.executionId,u"maximum");
        const auto transitiveProof=runtime.executionGuard(u"project",u"revision",transitive.executionId,u"chained");
        QVERIFY(healthyProof());QVERIFY(oldProof());QVERIFY(transitiveProof());
        a->points.clear(); // A typed reader reports no current evidence for this point.
        QTRY_VERIFY(!runtime.point(u"project",u"maximum")->result.succeeded());
        QVERIFY(!oldProof());QVERIFY(!transitiveProof());QVERIFY(healthyProof());
        const auto stillHealthy=*runtime.point(u"project",u"independent");
        QCOMPARE(stillHealthy.executionId,healthy.executionId);
        QCOMPARE(stillHealthy.sequence,healthy.sequence);
        QCOMPARE(stillHealthy.result.evidence["b"].observedMonotonicMillis,healthy.result.evidence["b"].observedMonotonicMillis);
        const auto unavailable=*runtime.point(u"project",u"maximum");
        auto fresh=snapshot("node-a","a",40);a->points=fresh->points;a->nextSequence=4;
        QTRY_VERIFY(runtime.point(u"project",u"maximum")->result.succeeded());
        QVERIFY(runtime.point(u"project",u"maximum")->executionId!=unavailable.executionId);
        QVERIFY(runtime.point(u"project",u"maximum")->boundary);
        QCOMPARE(std::get<double>(*runtime.point(u"project",u"chained")->result.value),40.0);
        QCOMPARE(runtime.point(u"project",u"independent")->sequence,healthy.sequence);
        QVERIFY(healthyProof());
        // Node-wide loss still invalidates its own dependencies, not other nodes.
        a->availability=realtime::PartitionAvailability::Stale;
        QTRY_VERIFY(!runtime.point(u"project",u"maximum")->result.succeeded());
        QVERIFY(healthyProof());runtime.stop();QVERIFY(!healthyProof());
    }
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
