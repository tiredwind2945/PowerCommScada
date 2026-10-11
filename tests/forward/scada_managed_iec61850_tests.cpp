#include "forwardhandshake.h"
#include "pointstreamjournal.h"
#include "managedeventsender.h"
#include "iec61850_fixture_support.h"
#include <QJsonDocument>
#include <QJsonArray>
#include <QTemporaryDir>
#include <QtTest>
using namespace PowerComm::App;
using namespace PowerCommForwarder::Scada;
class ManagedIec61850Tests final : public QObject {
    Q_OBJECT
private slots:
    void suspendedSessionRetainsCandidateSoeForFreshAdmission() {
        QTemporaryDir directory;
        PowerCommForwarder::DurableEventQueue queue;
        QSignalSpy ready(&queue,&PowerCommForwarder::DurableEventQueue::ready);
        QVERIFY(queue.open(directory.filePath("events.db")));QVERIFY(ready.wait(5000));QVERIFY(ready.first().first().toBool());
        ForwardWelcome welcome;welcome.nodeId="node";welcome.instanceId="instance";welcome.sessionEpoch=1;welcome.maxBatchBytes=4096;
        welcome.expectedConfigRevisions={{"project","old-revision"}};welcome.negotiatedCapabilities={"capabilityNegotiationV1","iec61850DataV1"};
        QVector<QJsonObject> sent;
        ManagedEventSender old(&queue,welcome,"project",[&](QByteArrayView bytes){sent.append(QJsonDocument::fromJson(bytes.toByteArray()).object());return true;});
        old.suspend();
        QJsonObject event{{"eventKind","pointTransition"},{"effectiveConfigRevision","new-revision"},{"pointId","point"},{"bindingId","binding"},{"channelId","channel"},{"sourceGeneration","1"},{"origin","live"},{"sourceEventId",QJsonValue::Null},{"sourceSequence",QJsonValue::Null},{"_sourceProtocol","iec61850"},{"value",QJsonObject{{"kind","singlePoint"},{"value",true}}},{"quality",QJsonObject{{"validity","suspect"},{"freshness","unknown"},{"test",false},{"substituted",false},{"raw",QJsonValue::Null}}},{"sourceTime",QJsonValue::Null},{"receivedTime",QJsonObject{{"seconds","1"},{"nanos",0}}}};
        QVERIFY(queue.enqueue("project","node",event));QTRY_COMPARE(queue.status()["count"].toInt(),1);QCOMPARE(sent.size(),0);QVERIFY(!old.acknowledge({}));
        welcome.expectedConfigRevisions={{"project","new-revision"}};welcome.instanceId="next-instance";welcome.sessionEpoch=2;
        ManagedEventSender next(&queue,welcome,"project",[&](QByteArrayView bytes){sent.append(QJsonDocument::fromJson(bytes.toByteArray()).object());return true;});
        QTRY_COMPARE(sent.size(),1);const auto wire=sent.first()["events"].toArray().first().toObject();
        QVERIFY(!wire.contains("_sourceProtocol"));QVERIFY(wire["quality"].toObject()["raw"].isNull());QCOMPARE(queue.status()["count"].toInt(),1);
    }
    void mmsObservationSurvivesSnapshotAndIncrementalJournal() {
        PointBinding binding{{"binding"},{"point"},{"channel"},BindingMode::DataInput,
            Iec61850Fixture::address(false,Iec61850Access::Observe),true};
        PointStreamJournal journal;
        QString error;
        QVERIFY2(journal.begin({"project","node","instance","revision","stream","snapshot"},{{"point",binding}},0,&error),qPrintable(error));
        PointStoreEvent event;event.sequence=1;event.current.pointId={"point"};event.current.value=true;
        event.current.quality.validity=Validity::Suspect;
        Timestamp time;time.absoluteUtc=QDateTime::fromString("2026-10-03T14:07:12.345Z",Qt::ISODateWithMs);time.precisionBits=24;
        event.current.sourceTimestamp=time;event.current.receiveTimestamp=time;
        event.propagation={{1},0,{"channel"},{"binding"},8};
        QVERIFY2(journal.observe(event,&error),qPrintable(error));
        EncodedPointSnapshot snapshot;
        QVERIFY2(journal.freezeSnapshot(1048576,&snapshot,&error),qPrintable(error));
        QCOMPARE(snapshot.chunks.size(),1);
        const auto point=QJsonDocument::fromJson(snapshot.chunks.first()).object()["points"].toArray().first().toObject();
        QCOMPARE(point["value"].toObject()["kind"].toString(),QString("singlePoint"));
        QVERIFY(point["quality"].toObject()["raw"].isNull());
        QCOMPARE(point["sourceTime"].toObject()["nanos"].toInt(),345000000);
        event.sequence=2;event.current.value=false;
        QVERIFY2(journal.observe(event,&error),qPrintable(error));
        QByteArray bytes;QVERIFY2(journal.previewBatch(1048576,&bytes,&error),qPrintable(error));
        const auto update=QJsonDocument::fromJson(bytes).object()["updates"].toArray().first().toObject();
        QCOMPARE(update["sequence"].toString(),QString("1"));QVERIFY(!update["value"].toObject()["value"].toBool());
        QVERIFY(journal.confirmBatch());QCOMPARE(journal.pendingCount(),0);
        event.sequence=4;QVERIFY(!journal.observe(event));QCOMPARE(journal.state(),PointStreamJournal::State::ResyncRequired);
        auto publisher=binding;std::get<Iec61850Address>(publisher.address).access=Iec61850Access::Publish;
        QVERIFY(!journal.begin({"project","node","instance","revision","next-stream","snapshot"},{{"point",publisher}},0));
    }
    void negotiationRetainsOldWelcomeAndRejectsUnrequestedCapability() {
        ForwardHello hello;hello.nodeId="node";hello.instanceId="instance";hello.machineIdentityId="machine";hello.mode=ForwardMode::Managed;
        hello.capabilities={"configFirstApply","capabilityNegotiationV1","iec61850DataV1","iec61850ResourcesV1"};hello.maxBatchBytes=1048576;
        QJsonObject object{{"protocolVersion","1"},{"schemaVersion",1},{"messageType","ForwardWelcome"},{"nodeId","node"},{"instanceId","instance"},{"sessionEpoch","1"},{"managementAuthority","scada"},{"maxBatchBytes",1048576},{"projects",QJsonArray{QJsonObject{{"projectId","project"},{"expectedConfigRevision",QJsonValue::Null}}}}};
        ForwardWelcome welcome;QVERIFY(ForwardHandshakeCodec::decodeWelcome(QJsonDocument(object).toJson(QJsonDocument::Compact),&welcome));
        QVERIFY(ForwardHandshakeCodec::matchesHello(hello,welcome));QVERIFY(welcome.negotiatedCapabilities.isEmpty());
        object["negotiatedCapabilities"]=QJsonArray{"capabilityNegotiationV1","iec61850DataV1","iec61850ResourcesV1"};
        QVERIFY(ForwardHandshakeCodec::decodeWelcome(QJsonDocument(object).toJson(QJsonDocument::Compact),&welcome));QVERIFY(ForwardHandshakeCodec::matchesHello(hello,welcome));
        object["negotiatedCapabilities"]=QJsonArray{"capabilityNegotiationV1","unknownCapability"};
        QVERIFY(ForwardHandshakeCodec::decodeWelcome(QJsonDocument(object).toJson(QJsonDocument::Compact),&welcome));QVERIFY(!ForwardHandshakeCodec::matchesHello(hello,welcome));
    }
};
QTEST_GUILESS_MAIN(ManagedIec61850Tests)
#include "scada_managed_iec61850_tests.moc"
