#include "powercommscada/app/EventHistoryConsumer.h"
#include "powercommscada/app/HistoryEventComposition.h"
#include <stdexcept>
#include "powercommscada/history/HistoryRecordSelector.h"
#include "powercommscada/project/LogicalPoint.h"
#include "powercommscada/integration/forward/EventHistoryCheckpoint.h"
#include "powercommscada/project/EventConsumerCheckpointPackageCodec.h"
#include <QJsonDocument>
#include <QTest>
#include <QThread>
using namespace powercommscada;
namespace {
QJsonObject sampleEvent()
{
    return {
        {QStringLiteral("eventId"), QStringLiteral("event-1")},
        {QStringLiteral("eventKind"), QStringLiteral("pointTransition")},
        {QStringLiteral("pointId"), QStringLiteral("point-1")},
        {QStringLiteral("bindingId"), QStringLiteral("binding-1")},
        {QStringLiteral("channelId"), QStringLiteral("channel-1")},
        {QStringLiteral("sourceGeneration"), QStringLiteral("3")},
        {QStringLiteral("sequence"), QStringLiteral("18")},
        {QStringLiteral("sourceEventId"), QStringLiteral("设备事件 5")},
        {QStringLiteral("sourceSequence"), QStringLiteral("77")},
        {QStringLiteral("effectiveConfigRevision"), QStringLiteral("revision-old")},
        {QStringLiteral("origin"), QStringLiteral("replay")},
        {QStringLiteral("value"), QJsonObject{
            {QStringLiteral("kind"), QStringLiteral("doublePoint")},
            {QStringLiteral("value"), QStringLiteral("intermediate")}}},
        {QStringLiteral("quality"), QJsonObject{
            {QStringLiteral("validity"), QStringLiteral("suspect")},
            {QStringLiteral("freshness"), QStringLiteral("stale")},
            {QStringLiteral("test"), false},
            {QStringLiteral("substituted"), false},
            {QStringLiteral("raw"), QJsonObject{
                {QStringLiteral("protocol"), QStringLiteral("iec104")},
                {QStringLiteral("bits"), QStringLiteral("128")}}}}},
        {QStringLiteral("sourceTime"), QJsonObject{
            {QStringLiteral("seconds"), QStringLiteral("1700000000")},
            {QStringLiteral("nanos"), 123000000},
            {QStringLiteral("precision"), QStringLiteral("millisecond")},
            {QStringLiteral("trust"), QStringLiteral("untrusted")}}},
        {QStringLiteral("receivedTime"), QJsonObject{
            {QStringLiteral("seconds"), QStringLiteral("1700000000")},
            {QStringLiteral("nanos"), 140000000}}},
    };
}


QJsonObject eventAt(quint64 sequence, QString value = QStringLiteral("intermediate")) {
    auto event = sampleEvent();
    event.insert("sequence", QString::number(sequence));
    event.insert("eventId", QStringLiteral("event-%1").arg(sequence));
    event.insert("value", QJsonObject{{"kind", "doublePoint"}, {"value", value}});
    return event;
}
struct Checkpoints final : event::IEventConsumerRepository {
    event::EventConsumerCheckpoint checkpoint{{"project-1","node-1","stream-1"},
        app::EventHistoryConsumer::consumerId(),1,0,{}};
    QJsonArray inputs;
    bool failCommit = false;
    int commits = 0;
    persistence::DbResult<QVector<event::EventStreamId>> pendingStreams(
        QStringView, std::optional<event::EventStreamId>, int) override {
        return persistence::DbResult<QVector<event::EventStreamId>>::success({checkpoint.stream});
    }
    persistence::DbResult<event::EventConsumerPage> loadPage(QStringView,
        const event::EventStreamId &, int limit) override {
        QJsonArray pending;
        for (const auto &input : inputs)
            if (input.toObject().value("sequence").toString().toULongLong() >= checkpoint.nextSequence
                && pending.size() < limit) pending.append(input);
        return persistence::DbResult<event::EventConsumerPage>::success({checkpoint,pending});
    }
    persistence::DbResult<event::EventConsumerCheckpoint> commit(
        const event::EventConsumerCheckpoint &, quint64 next, const QByteArray &state) override {
        ++commits;
        if (failCommit) return persistence::DbResult<event::EventConsumerCheckpoint>::failure({
            persistence::DbErrorCode::CommitResultUnknown,{},{},true});
        checkpoint.nextSequence=next; checkpoint.stateBytes=state; ++checkpoint.rowVersion;
        return persistence::DbResult<event::EventConsumerCheckpoint>::success(checkpoint);
    }
};
struct Samples final : history::IEventHistorySampleRepository {
    QMap<QString, QJsonObject> saved;
    int attempts = 0;
    bool fail = false;
    persistence::DbResult<void> appendBatch(const QVector<history::EventHistorySample> &samples) override {
        ++attempts;
        if (fail) return persistence::DbResult<void>::failure({persistence::DbErrorCode::Unavailable,{},{},true});
        for (const auto &sample : samples) {
            const auto id=sample.event.value("eventId").toString();
            if (saved.contains(id) && saved[id]!=sample.event)
                return persistence::DbResult<void>::failure({persistence::DbErrorCode::Conflict,{},{},false});
            saved.insert(id,sample.event);
        }
        return persistence::DbResult<void>::success();
    }
    persistence::DbResult<QVector<history::EventHistorySample>> query(QStringView,QStringView,
        realtime::UtcInstant,realtime::UtcInstant,int,std::optional<history::EventHistoryCursor>) override {
        return persistence::DbResult<QVector<history::EventHistorySample>>::success({});
    }
};
app::EventHistoryConsumer::PolicyLoader policies(bool events=true) {
    return [events](QStringView, QStringView revision, QStringView)
        ->std::optional<QHash<QString,history::HistoryRecordPolicy>> {
        if (revision != QStringLiteral("revision-old")) return std::nullopt;
        history::HistoryRecordPolicy policy;
        policy.inputSource = events ? history::HistoryInputSource::Events : history::HistoryInputSource::Realtime;
        return QHash<QString,history::HistoryRecordPolicy>{{"point-1",policy}};
    };
}
}
class TestEventHistoryConsumer : public QObject {
    Q_OBJECT
private slots:
    void sameValueNewSourceGenerationIsRecordedAfterConsumerRestart();
    void loadsOnlyDistinctPagePointsInOriginalRevision();
    void retryAfterTargetCommitDoesNotDuplicateAndRestoresSelectionBaseline();
    void retainsInputOnTargetFailureAndUnknownRevision();
    void realtimeAndEventPoliciesAreMutuallyExclusive();
    void fiftyThousandEventsKeepConstantCheckpointAndPreserveDuplicates();
    void legacyCheckpointAdvancesAndCanBeBackedUp();
    void pollExceptionsDoNotDisableRecoveryOrStopping();
    void workerFactoryOwnsResourcesAcrossPollsAndReleasesThemOnStop();
};
void TestEventHistoryConsumer::sameValueNewSourceGenerationIsRecordedAfterConsumerRestart() {
    Checkpoints cp;Samples samples;cp.inputs={eventAt(1)};
    app::EventHistoryConsumer first(cp,samples,policies());QVERIFY(first.process(cp.checkpoint.stream));
    auto newGeneration=eventAt(3);newGeneration["sourceGeneration"]="4";
    auto repeated=eventAt(4);repeated["sourceGeneration"]="4";
    cp.inputs.append(eventAt(2));cp.inputs.append(newGeneration);cp.inputs.append(repeated);
    app::EventHistoryConsumer restarted(cp,samples,policies());
    const auto result=restarted.process(cp.checkpoint.stream);QVERIFY(result);
    QCOMPARE(result.value().processed,qsizetype(3));QCOMPARE(result.value().recorded,qsizetype(3));
    QCOMPARE(samples.saved.size(),4);QCOMPARE(samples.saved.value("event-3"),newGeneration);
    QVERIFY(samples.saved.contains("event-2"));QVERIFY(samples.saved.contains("event-4"));
    QVERIFY(restarted.process(cp.checkpoint.stream));QCOMPARE(samples.saved.size(),4);
}
void TestEventHistoryConsumer::loadsOnlyDistinctPagePointsInOriginalRevision() {
    Checkpoints cp;Samples samples;cp.inputs={eventAt(1),eventAt(2)};
    auto other=eventAt(3);other["effectiveConfigRevision"]="revision-other";other["pointId"]="point-2";cp.inputs.append(other);
    QHash<QString,QStringList> selections;
    app::EventHistoryConsumer consumer(cp,samples,app::EventHistoryConsumer::SelectedPolicyLoader{
        [&](QStringView p,QStringView r,QStringView n,const QStringList &ids)->std::optional<QHash<QString,history::HistoryRecordPolicy>>{
            selections.insert(r.toString(),ids);return QHash<QString,history::HistoryRecordPolicy>{};
        }});
    const auto result=consumer.process(cp.checkpoint.stream);QVERIFY(result);QCOMPARE(result.value().processed,qsizetype(3));
    QCOMPARE(selections.size(),2);QCOMPARE(selections.value("revision-old"),QStringList{"point-1"});
    QCOMPARE(selections.value("revision-other"),QStringList{"point-2"});QCOMPARE(samples.saved.size(),0);
}
void TestEventHistoryConsumer::retryAfterTargetCommitDoesNotDuplicateAndRestoresSelectionBaseline() {
    Checkpoints cp; Samples samples;
    cp.inputs={eventAt(1),eventAt(2)}; cp.failCommit=true;
    app::EventHistoryConsumer consumer(cp,samples,policies());
    QVERIFY(!consumer.process(cp.checkpoint.stream));
    QCOMPARE(samples.saved.size(),2); QCOMPARE(cp.checkpoint.nextSequence,quint64(1));
    cp.failCommit=false;
    app::EventHistoryConsumer restarted(cp,samples,policies());
    QVERIFY(restarted.process(cp.checkpoint.stream));
    QCOMPARE(samples.saved.size(),2); QCOMPARE(cp.checkpoint.nextSequence,quint64(3));
    cp.inputs.append(eventAt(3)); cp.inputs.append(eventAt(4,QStringLiteral("on")));
    app::EventHistoryConsumer restartedAgain(cp,samples,policies());
    const auto result=restartedAgain.process(cp.checkpoint.stream);
    QVERIFY(result); QCOMPARE(result.value().processed,qsizetype(2));
    QCOMPARE(result.value().recorded,qsizetype(2)); QCOMPARE(samples.saved.size(),4);
    QCOMPARE(samples.saved.value("event-1"), eventAt(1));
    QCOMPARE(samples.saved.value("event-4"), eventAt(4,QStringLiteral("on")));
    QVERIFY(samples.saved.contains("event-3"));
}
void TestEventHistoryConsumer::fiftyThousandEventsKeepConstantCheckpointAndPreserveDuplicates() {
    Checkpoints cp;Samples samples;
    app::EventHistoryConsumer consumer(cp,samples,app::EventHistoryConsumer::SelectedPolicyLoader{
        [](QStringView,QStringView,QStringView,const QStringList &ids)->std::optional<QHash<QString,history::HistoryRecordPolicy>>{
            QHash<QString,history::HistoryRecordPolicy> result;history::HistoryRecordPolicy policy;policy.inputSource=history::HistoryInputSource::Events;for(const auto &id:ids)result.insert(id,policy);return result;}});
    for(int first=1;first<=50000;first+=100){
        cp.inputs={};
        for(int i=first;i<first+100;++i){
            auto event=eventAt(i);event["pointId"]=QStringLiteral("point-%1").arg(i);cp.inputs.append(event);
        }
        const auto result=consumer.process(cp.checkpoint.stream);
        QVERIFY(result);QCOMPARE(result.value().recorded,qsizetype(100));
    }
    QCOMPARE(samples.saved.size(),50000);QCOMPARE(cp.checkpoint.nextSequence,quint64(50001));
    QCOMPARE(cp.checkpoint.stateBytes,integration::forward_::eventHistoryCheckpoint());
    cp.inputs={eventAt(50001)};const auto duplicate=consumer.process(cp.checkpoint.stream);QVERIFY(duplicate);QCOMPARE(duplicate.value().recorded,qsizetype(1));
    QCOMPARE(samples.saved.size(),50001);
}
void TestEventHistoryConsumer::legacyCheckpointAdvancesAndCanBeBackedUp() {
    Checkpoints cp;Samples samples;cp.checkpoint.nextSequence=2;cp.checkpoint.rowVersion=1;
    cp.checkpoint.stateBytes=QJsonDocument(QJsonObject{{"schemaVersion",1},{"points",QJsonArray{eventAt(1)}}}).toJson(QJsonDocument::Compact);
    cp.inputs={eventAt(2)};app::EventHistoryConsumer consumer(cp,samples,policies());QVERIFY(consumer.process(cp.checkpoint.stream));
    QCOMPARE(samples.saved.size(),1);QCOMPARE(cp.checkpoint.stateBytes,integration::forward_::eventHistoryCheckpoint());
    cp.checkpoint.retainedFrom=2;const auto encoded=project::EventConsumerCheckpointPackageCodec::encode(cp.checkpoint);QVERIFY(!encoded.isEmpty());
    std::optional<event::EventConsumerCheckpoint> restored;QVERIFY(project::EventConsumerCheckpointPackageCodec::decode(encoded,project::ProjectPackageImportMode::BackupRestore,&restored));QVERIFY(restored);QCOMPARE(restored->stateBytes,cp.checkpoint.stateBytes);
}
void TestEventHistoryConsumer::retainsInputOnTargetFailureAndUnknownRevision() {
    Checkpoints cp; Samples samples; cp.inputs={eventAt(1)}; samples.fail=true;
    app::EventHistoryConsumer consumer(cp,samples,policies());
    QVERIFY(!consumer.process(cp.checkpoint.stream));
    QCOMPARE(cp.commits,0); QCOMPARE(cp.checkpoint.nextSequence,quint64(1));
    samples.fail=false;
    auto invalid=eventAt(1); invalid.insert("effectiveConfigRevision","missing"); cp.inputs={invalid};
    QVERIFY(!consumer.process(cp.checkpoint.stream)); QCOMPARE(samples.saved.size(),0);
    cp.inputs={eventAt(1)}; cp.checkpoint.stateBytes="corrupt";
    QVERIFY(!consumer.process(cp.checkpoint.stream)); QCOMPARE(cp.commits,0);
}
void TestEventHistoryConsumer::realtimeAndEventPoliciesAreMutuallyExclusive() {
    Checkpoints cp; Samples samples; cp.inputs={eventAt(1)};
    app::EventHistoryConsumer consumer(cp,samples,policies(false));
    const auto skipped=consumer.process(cp.checkpoint.stream);
    QVERIFY(skipped); QCOMPARE(skipped.value().recorded,qsizetype(0));
    QCOMPARE(cp.checkpoint.nextSequence,quint64(2)); QCOMPARE(samples.saved.size(),0);
    history::HistoryRecordPolicy policy;
    auto encoded=QJsonDocument::fromJson(project::encodeHistoryRecordPolicy(policy)).object();
    encoded.remove("inputSource"); history::HistoryRecordPolicy parsed;
    QVERIFY(project::decodeHistoryRecordPolicy(QJsonDocument(encoded).toJson(),&parsed));
    QCOMPARE(parsed.inputSource,history::HistoryInputSource::Realtime);
    policy.inputSource=history::HistoryInputSource::Events;
    QVERIFY(project::decodeHistoryRecordPolicy(project::encodeHistoryRecordPolicy(policy),&parsed));
    QCOMPARE(parsed.inputSource,history::HistoryInputSource::Events);
    realtime::PointPartitionBatch batch;
    batch.identity={"project-1","node-1","instance-1","revision-old","point-stream-1"};
    batch.sessionEpoch=1;
    realtime::PointState point; point.pointId="point-1"; point.bindingId="binding-1";
    point.channelId="channel-1"; point.receivedTime={1700000000,0}; point.value=true;
    batch.updates.push_back({1,point});
    history::HistoryRecordSelector selector, candidate;
    const auto selected=selector.prepareBatch(batch,{{"point-1",policy}},&candidate);
    QCOMPARE(selected.decision,history::HistoryRecordDecision::Skip);
    QCOMPARE(candidate.trackedPoints(),qsizetype(0));
}
void TestEventHistoryConsumer::pollExceptionsDoNotDisableRecoveryOrStopping() {
    std::atomic_int calls{0};
    app::EventHistoryRecoveryService recovery([&](std::optional<event::EventStreamId>) {
        if (++calls == 1) throw std::runtime_error("injected adapter failure");
        return app::EventHistoryRecoveryPoll{1,1,0,std::nullopt};
    });
    recovery.start();
    QTRY_VERIFY(recovery.failureCount() == 1);
    QTRY_VERIFY(recovery.recordedSamples() > 0);
    QVERIFY(recovery.healthy());
    recovery.stop();
    const int stopped = calls.load();
    QTest::qWait(300);
    QCOMPARE(calls.load(),stopped);
}
void TestEventHistoryConsumer::workerFactoryOwnsResourcesAcrossPollsAndReleasesThemOnStop() {
    struct Resource {
        Resource(std::atomic_int &released, std::atomic_int &wrongThread)
            : released(released), wrongThread(wrongThread) {}
        QThread *owner = QThread::currentThread();
        std::atomic_int &released, &wrongThread;
        ~Resource() { if (owner != QThread::currentThread()) ++wrongThread; ++released; }
    };
    std::atomic_int factories{0}, polls{0}, released{0}, wrongThread{0};
    app::EventHistoryRecoveryService recovery(app::EventHistoryRecoveryService::PollFactory{[&] {
        ++factories;
        auto resource = std::make_shared<Resource>(released, wrongThread);
        return [&, resource](std::optional<event::EventStreamId>) {
            if (resource->owner != QThread::currentThread()) ++wrongThread;
            const auto call = ++polls;
            return app::EventHistoryRecoveryPoll{1, 1, call == 1 ? quint64(1) : quint64(0), std::nullopt};
        };
    }});
    recovery.start();
    QTRY_VERIFY(polls.load() >= 3);
    QCOMPARE(factories.load(), 2);
    recovery.stop();
    QCOMPARE(released.load(), 2);
    QCOMPARE(wrongThread.load(), 0);
}
QTEST_GUILESS_MAIN(TestEventHistoryConsumer)
#include "test_event_history_consumer.moc"
