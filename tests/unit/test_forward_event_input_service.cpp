#include "powercommscada/app/ForwardEventInputService.h"
#include "powercommscada/app/EventInputComposition.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>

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

QJsonObject sampleBatch(QJsonArray events = QJsonArray{sampleEvent()})
{
    return {
        {QStringLiteral("protocolVersion"), QStringLiteral("1")},
        {QStringLiteral("schemaVersion"), 1},
        {QStringLiteral("messageType"), QStringLiteral("EventBatch")},
        {QStringLiteral("projectId"), QStringLiteral("project-1")},
        {QStringLiteral("nodeId"), QStringLiteral("node-1")},
        {QStringLiteral("instanceId"), QStringLiteral("instance-1")},
        {QStringLiteral("configRevision"), QStringLiteral("revision-current")},
        {QStringLiteral("streamId"), QStringLiteral("event-stream-1")},
        {QStringLiteral("events"), events},
    };
}

QByteArray bytes(const QJsonObject &object)
{
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

class Inbox final : public event::IEventInboxRepository
{
public:
    int writes = 0;
    bool failCommit = false;
    event::EventInputBatch saved;
    persistence::DbResult<event::EventReceipt> persist(
        const event::EventInputBatch &batch) override
    {
        ++writes;
        saved = batch;
        if (failCommit)
            return persistence::DbResult<event::EventReceipt>::failure({
                persistence::DbErrorCode::CommitResultUnknown, {}, {}, false});
        return persistence::DbResult<event::EventReceipt>::success(
            {QStringLiteral("checkpoint-1"), 19});
    }
    persistence::DbResult<QJsonArray> read(QStringView, QStringView, QStringView,
        quint64, int) override
    {
        return persistence::DbResult<QJsonArray>::success({});
    }
};

app::ForwardEventInputService::PublishedBindings trustedBindings()
{
    return {{QStringLiteral("point-1"), {QStringLiteral("binding-1"),
        QStringLiteral("channel-1"), 1, 31, true}}};
}

} // namespace

class TestForwardEventInputService final : public QObject
{
    Q_OBJECT
private slots:
    void selectedLoaderReceivesOnlyDistinctOriginalRevisionPoints() {
        Inbox inbox;int loads=0;
        app::ForwardEventInputService service(inbox,[&](QStringView,QStringView revision,QStringView,const QStringList &ids){
            ++loads; if(revision!=u"revision-old"||ids!=QStringList{"point-1"})return std::optional<app::ForwardEventInputService::PublishedBindings>{};
            return std::optional{trustedBindings()};
        });
        auto second=sampleEvent();second["eventId"]="event-2";second["sequence"]="19";
        QVERIFY(service.persist(bytes(sampleBatch({sampleEvent(),second}))));QCOMPARE(loads,1);QCOMPARE(inbox.writes,1);
    }
    void usesOriginalPublishedRevisionAndPreservesRawEvent();
    void rejectsEntireBatchBeforeWritingWhenAnyBindingIsInvalid();
    void rejectsUnknownRevisionAndWrongType();
    void doesNotConfirmUnknownCommitOrUnconfiguredComposition();
};

void TestForwardEventInputService::usesOriginalPublishedRevisionAndPreservesRawEvent()
{
    Inbox inbox;
    QString projectId, revisionId, nodeId;
    int loads = 0;
    app::ForwardEventInputService service(inbox,
        [&](QStringView project, QStringView revision, QStringView node) {
            ++loads;
            projectId = project.toString();
            revisionId = revision.toString();
            nodeId = node.toString();
            return std::optional{trustedBindings()};
        });
    auto second = sampleEvent();
    second.insert(QStringLiteral("eventId"), QStringLiteral("event-2"));
    second.insert(QStringLiteral("sequence"), QStringLiteral("19"));
    const QJsonArray events{sampleEvent(), second};
    const auto receipt = service.persist(bytes(sampleBatch(events)));
    QVERIFY(receipt);
    QCOMPARE(receipt->checkpointId, QStringLiteral("checkpoint-1"));
    QCOMPARE(projectId, QStringLiteral("project-1"));
    QCOMPARE(revisionId, QStringLiteral("revision-old"));
    QCOMPARE(nodeId, QStringLiteral("node-1"));
    QCOMPARE(loads, 1);
    QCOMPARE(inbox.writes, 1);
    QCOMPARE(inbox.saved.projectId, projectId);
    QCOMPARE(inbox.saved.nodeId, nodeId);
    QCOMPARE(inbox.saved.events, events);
}

void TestForwardEventInputService::rejectsEntireBatchBeforeWritingWhenAnyBindingIsInvalid()
{
    Inbox inbox;
    app::ForwardEventInputService service(inbox,
        [](QStringView, QStringView, QStringView) { return std::optional{trustedBindings()}; });
    for (const QString field : {QStringLiteral("pointId"), QStringLiteral("bindingId"),
                                QStringLiteral("channelId")}) {
        auto second = sampleEvent();
        second.insert(QStringLiteral("eventId"), QStringLiteral("event-2"));
        second.insert(QStringLiteral("sequence"), QStringLiteral("19"));
        second.insert(field, QStringLiteral("untrusted"));
        QVERIFY(!service.persist(bytes(sampleBatch({sampleEvent(), second}))));
        QCOMPARE(inbox.writes, 0);
    }
}

void TestForwardEventInputService::rejectsUnknownRevisionAndWrongType()
{
    Inbox inbox;
    app::ForwardEventInputService unavailable(inbox,
        [](QStringView, QStringView, QStringView)
            -> std::optional<app::ForwardEventInputService::PublishedBindings> {
            return std::nullopt;
        });
    QVERIFY(!unavailable.persist(bytes(sampleBatch())));
    app::ForwardEventInputService wrongType(inbox,
        [](QStringView, QStringView, QStringView) {
            auto bindings = trustedBindings();
            bindings[QStringLiteral("point-1")].typeId = 30;
            return std::optional{bindings};
        });
    QVERIFY(!wrongType.persist(bytes(sampleBatch())));
    QCOMPARE(inbox.writes, 0);
}

void TestForwardEventInputService::doesNotConfirmUnknownCommitOrUnconfiguredComposition()
{
    Inbox inbox;
    inbox.failCommit = true;
    app::ForwardEventInputService service(inbox,
        [](QStringView, QStringView, QStringView) { return std::optional{trustedBindings()}; });
    QVERIFY(!service.persist(bytes(sampleBatch())));
    QCOMPARE(inbox.writes, 1);
    QVERIFY(!service.persist(QByteArrayLiteral("{bad payload}")));
    QCOMPARE(inbox.writes, 1);
    const auto unconfigured = app::createMySqlEventInputPersister({}, {});
    QVERIFY(!unconfigured(bytes(sampleBatch())));
}

QTEST_GUILESS_MAIN(TestForwardEventInputService)
#include "test_forward_event_input_service.moc"
