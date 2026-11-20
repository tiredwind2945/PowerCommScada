#include "durableeventqueue.h"
#include "managedpointsource.h"
#include "soeeventcollector.h"
#include "managedeventsender.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QSignalSpy>
#include <QSemaphore>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QtTest>

#include <cstdio>

using PowerCommForwarder::DurableEventQueue;
using namespace PowerComm::App;
namespace Scada = PowerCommForwarder::Scada;

namespace {
QJsonObject testEvent()
{
    return {{QStringLiteral("eventKind"), QStringLiteral("pointTransition")},
        {QStringLiteral("effectiveConfigRevision"), QStringLiteral("revision-1")},
        {QStringLiteral("pointId"), QStringLiteral("point-1")},
        {QStringLiteral("bindingId"), QStringLiteral("binding-1")},
        {QStringLiteral("channelId"), QStringLiteral("input")},
        {QStringLiteral("sourceGeneration"), QStringLiteral("1")},
        {QStringLiteral("origin"), QStringLiteral("live")},
        {QStringLiteral("sourceEventId"), QJsonValue::Null},
        {QStringLiteral("sourceSequence"), QJsonValue::Null},
        {QStringLiteral("value"), QJsonObject{{QStringLiteral("kind"), QStringLiteral("singlePoint")},
                                             {QStringLiteral("value"), true}}}};
}
QJsonObject page(DurableEventQueue &queue, quint64 after = 0, int limit = 100)
{
    QSignalSpy result(&queue, &DurableEventQueue::pageReady);
    queue.requestPage(QStringLiteral("test-page"), after, limit);
    if (result.isEmpty() && !result.wait(5000)) return {};
    return result.first().at(1).toJsonObject();
}
bool open(DurableEventQueue &queue, const QString &path)
{
    QSignalSpy result(&queue, &DurableEventQueue::ready);
    if (!queue.open(path) || (result.isEmpty() && !result.wait(5000))) return false;
    return result.first().first().toBool();
}
}

class DurableEventQueueTests final : public QObject
{
    Q_OBJECT
private slots:
    void maintenanceDrainsAcceptedWritesAndRejectsLostWrites();
    void burstCommitsBoundedBatchesAndFencesCursor();
    void failedBatchRollsBackRowsSequencesAndReceipts();
    void restartPreservesIdentityAndOnlyDurableAckDeletes();
    void committedEventSurvivesProcessKill();
    void limitsPreserveOldEventsAndReportFailure();
    void paginationAndProjectStreamsRemainIndependent();
    void invalidPathReportsUnavailable();
    void managedSenderRetainsUntilExactDurableReceipt();
    void collectorCapturesRepeatedSoeInMixedProtocolProject();
    void recoveryCursorFencesPriorWritesAndPreservesEmptyIdentity();
    void recoveryCursorExposesPriorWriteFailure();
    void sharedCollectorCapturesBeforeCurrentFenceExactlyOnce();
};

void DurableEventQueueTests::maintenanceDrainsAcceptedWritesAndRejectsLostWrites()
{
    QTemporaryDir directory;
    const auto path=directory.filePath("events.db");
    {
        DurableEventQueue queue; QVERIFY(open(queue,path));
        for(int i=0;i<20;++i) QVERIFY(queue.enqueue("project-1","node-1",testEvent()));
        QVERIFY(queue.closeForMaintenance());
        QVERIFY(!queue.closeForMaintenance());
    }
    {
        DurableEventQueue queue; QVERIFY(open(queue,path));
        QCOMPARE(page(queue)["items"].toArray().size(),20);
        QVERIFY(!queue.enqueue("project-1","node-1",{}));
        QVERIFY(!queue.closeForMaintenance());
    }
}

void DurableEventQueueTests::burstCommitsBoundedBatchesAndFencesCursor()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("events.db");
    {
        DurableEventQueue queue;
        QSemaphore entered, release;
        QObject::connect(&queue, &DurableEventQueue::ready, &queue, [&](bool) {
            entered.release();
            release.tryAcquire(1, 5000);
        }, Qt::DirectConnection);
        QVERIFY(queue.open(path));
        QVERIFY(entered.tryAcquire(1, 5000));
        QSignalSpy stored(&queue, &DurableEventQueue::eventStored);
        QSignalSpy cursors(&queue, &DurableEventQueue::recoveryCursorReady);
        for (int i = 0; i < 40; ++i) QVERIFY(queue.enqueue("project-a", "node-1", testEvent()));
        QVERIFY(queue.requestRecoveryCursor("middle", "project-a", "node-1"));
        for (int i = 0; i < 40; ++i) QVERIFY(queue.enqueue("project-a", "node-1", testEvent()));
        release.release();
        QTRY_COMPARE(stored.size(), 80);
        QTRY_COMPARE(cursors.size(), 1);
        QCOMPARE(cursors.first().at(1).toJsonObject().value("nextSequence").toString(), QString("41"));
        QCOMPARE(queue.status().value("writeTransactions").toString(), QString("4"));
        QCOMPARE(queue.status().value("largestWriteBatch").toInt(), 32);
        QCOMPARE(queue.status().value("pendingWrites").toInt(), 0);
        for (int i = 0; i < 80; ++i) QCOMPARE(stored.at(i).at(2).toULongLong(), quint64(i + 1));
        // Destruction must commit the last partial batch before closing SQLite.
        for (int i = 0; i < 7; ++i) QVERIFY(queue.enqueue("project-a", "node-1", testEvent()));
    }
    DurableEventQueue reopened;
    QVERIFY(open(reopened, path));
    const auto rows = page(reopened).value("items").toArray();
    QCOMPARE(rows.size(), 87);
    for (int i = 0; i < rows.size(); ++i)
        QCOMPARE(rows[i].toObject().value("event").toObject().value("sequence").toString(), QString::number(i + 1));
}

void DurableEventQueueTests::failedBatchRollsBackRowsSequencesAndReceipts()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("events.db");
    DurableEventQueue queue;
    QSemaphore entered, release;
    QObject::connect(&queue, &DurableEventQueue::ready, &queue, [&](bool) {
        entered.release();
        release.tryAcquire(1, 5000);
    }, Qt::DirectConnection);
    QVERIFY(queue.open(path));
    QVERIFY(entered.tryAcquire(1, 5000));
    const QString connection = "event-batch-failure";
    auto db = QSqlDatabase::addDatabase("QSQLITE", connection);
    db.setDatabaseName(path);
    QVERIFY(db.open());
    {
        QSqlQuery q(db);
        QVERIFY(q.exec("CREATE TRIGGER reject_event BEFORE INSERT ON events WHEN NEW.sequence=17 BEGIN SELECT RAISE(ABORT,'injected'); END"));
    }
    QSignalSpy stored(&queue, &DurableEventQueue::eventStored);
    QSignalSpy failed(&queue, &DurableEventQueue::operationFailed);
    for (int i = 0; i < 32; ++i) QVERIFY(queue.enqueue("project-a", "node-1", testEvent()));
    release.release();
    QTRY_COMPARE(failed.size(), 1);
    QCOMPARE(stored.size(), 0);
    QCOMPARE(page(queue).value("items").toArray().size(), 0);
    QCOMPARE(queue.status().value("pendingWrites").toInt(), 0);
    {
        QSqlQuery q(db);
        QVERIFY(q.exec("SELECT COUNT(*) FROM streams"));
        QVERIFY(q.next());
        QCOMPARE(q.value(0).toInt(), 0);
        q.finish();
        QVERIFY(q.exec("DROP TRIGGER reject_event"));
    }
    QVERIFY(queue.enqueue("project-a", "node-1", testEvent()));
    QTRY_COMPARE(stored.size(), 1);
    QCOMPARE(stored.first().at(2).toULongLong(), quint64(1));
    db.close();
    db = {};
    QSqlDatabase::removeDatabase(connection);
}

void DurableEventQueueTests::recoveryCursorFencesPriorWritesAndPreservesEmptyIdentity()
{
    QTemporaryDir directory;
    const QString path = directory.filePath(QStringLiteral("events.db"));
    QString stream;
    {
        DurableEventQueue queue;
        QVERIFY(open(queue, path));
        QSignalSpy cursors(&queue, &DurableEventQueue::recoveryCursorReady);
        QVERIFY(queue.requestRecoveryCursor("empty", "project-a", "node-1"));
        QTRY_COMPARE(cursors.size(), 1);
        const auto empty = cursors.at(0).at(1).toJsonObject();
        QVERIFY(!empty.contains("errorCode"));
        stream = empty.value("streamId").toString();
        QVERIFY(!stream.isEmpty());
        QCOMPARE(empty.value("replayFrom").toString(), QString("1"));
        QCOMPARE(empty.value("nextSequence").toString(), QString("1"));
        QVERIFY(queue.enqueue("project-a", "node-1", testEvent()));
        QVERIFY(queue.requestRecoveryCursor("frozen", "project-a", "node-1"));
        QVERIFY(queue.enqueue("project-a", "node-1", testEvent()));
        QTRY_COMPARE(cursors.size(), 2);
        const auto frozen = cursors.at(1).at(1).toJsonObject();
        QCOMPARE(frozen.value("streamId").toString(), stream);
        QCOMPARE(frozen.value("nextSequence").toString(), QString("2"));
        QCOMPARE(frozen.value("failureGeneration").toString(), QString("0"));
        QTRY_COMPARE(queue.status().value("count").toInt(), 2);
        queue.acknowledge(stream, 2, "locallyPersisted", "checkpoint-1");
        QVERIFY(queue.requestRecoveryCursor("after-ack", "project-a", "node-1"));
        QTRY_COMPARE(cursors.size(), 3);
        const auto retained = cursors.at(2).at(1).toJsonObject();
        QCOMPARE(retained.value("replayFrom").toString(), QString("2"));
        QCOMPARE(retained.value("nextSequence").toString(), QString("3"));
    }
    DurableEventQueue queue;
    QVERIFY(open(queue, path));
    QSignalSpy cursors(&queue, &DurableEventQueue::recoveryCursorReady);
    QVERIFY(queue.requestRecoveryCursor("restart", "project-a", "node-1"));
    QTRY_COMPARE(cursors.size(), 1);
    const auto restored = cursors.at(0).at(1).toJsonObject();
    QCOMPARE(restored.value("streamId").toString(), stream);
    QCOMPARE(restored.value("replayFrom").toString(), QString("2"));
    QCOMPARE(restored.value("nextSequence").toString(), QString("3"));
    QVERIFY(!queue.requestRecoveryCursor("invalid/id", "project-a", "node-1"));
}

void DurableEventQueueTests::recoveryCursorExposesPriorWriteFailure()
{
    QTemporaryDir directory;
    DurableEventQueue::Limits limits;
    limits.maximumEvents = 1;
    DurableEventQueue queue(limits);
    QVERIFY(open(queue, directory.filePath("events.db")));
    QSignalSpy cursors(&queue, &DurableEventQueue::recoveryCursorReady);
    QVERIFY(queue.enqueue("project-a", "node-1", testEvent()));
    QVERIFY(queue.enqueue("project-a", "node-1", testEvent()));
    QVERIFY(queue.requestRecoveryCursor("failed-prior-write", "project-a", "node-1"));
    QTRY_COMPARE(cursors.size(), 1);
    const auto cursor = cursors.at(0).at(1).toJsonObject();
    QCOMPARE(cursor.value("nextSequence").toString(), QString("2"));
    QCOMPARE(cursor.value("failureGeneration").toString(), QString("1"));
    QCOMPARE(queue.status().value("count").toInt(), 1);
    DurableEventQueue unavailable;
    QSignalSpy refused(&unavailable, &DurableEventQueue::recoveryCursorReady);
    QVERIFY(unavailable.requestRecoveryCursor("not-ready", "project-a", "node-1"));
    QTRY_COMPARE(refused.size(), 1);
    QCOMPARE(refused.at(0).at(1).toJsonObject().value("errorCode").toString(), QString("EVENT_QUEUE_NOT_READY"));
}

void DurableEventQueueTests::sharedCollectorCapturesBeforeCurrentFenceExactlyOnce()
{
    QTemporaryDir directory;
    DurableEventQueue queue;
    QVERIFY(open(queue, directory.filePath("events.db")));
    ProjectModel model;
    ChannelDefinition channel;
    channel.id = {"input"}; channel.name = "Input";
    Iec104ClientConfig config; config.remoteAddress = "127.0.0.1";
    channel.config = config; model.channels.append(channel);
    PointDefinition point; point.id = {"point-1"}; point.name = "Point";
    model.points.append(point);
    PointBinding binding; binding.id = {"binding-1"}; binding.pointId = point.id;
    binding.channelId = channel.id; binding.address = Iec104Address{1, 1};
    model.bindings.append(binding);
    ProjectRuntime runtime;
    QVERIFY(runtime.load(model, {}));
    Scada::ManagedPointSource source;
    QVERIFY(source.attach(&runtime)); QVERIFY(source.canStream());
    Scada::SoeEventCollector collector;
    QVERIFY(collector.attach(&runtime, &queue, "project-a", "node-1", "revision-1", true));
    QObject::connect(&source, &Scada::ManagedPointSource::rawObserved,
        &collector, &Scada::SoeEventCollector::observe, Qt::DirectConnection);
    QSignalSpy cursors(&queue, &DurableEventQueue::recoveryCursorReady);
    bool fencesAccepted = true;
    QObject::connect(&source, &Scada::ManagedPointSource::observed, &source,
        [&](const PointStoreEvent &event) {
            fencesAccepted = fencesAccepted && queue.requestRecoveryCursor(
                QStringLiteral("store-%1").arg(event.sequence), "project-a", "node-1");
        }, Qt::DirectConnection);
    for (int i = 0; i < 4; ++i) {
        PointValue value; value.pointId = point.id; value.value = bool(i % 2);
        value.eventKind = i == 3 ? PointEventKind::CurrentValue : PointEventKind::SequenceOfEvents;
        value.quality.protocolRawCode = QByteArray(1, char(0));
        value.receiveTimestamp.absoluteUtc = QDateTime::currentDateTimeUtc();
        PropagationContext origin; origin.originBindingId = binding.id;
        origin.originChannelId = channel.id; origin.originGeneration = 7;
        QVERIFY(runtime.pointStore()->update(value, origin));
    }
    QTRY_COMPARE(cursors.size(), 4);
    QVERIFY(fencesAccepted);
    for (int i = 0; i < 4; ++i)
        QCOMPARE(cursors.at(i).at(1).toJsonObject().value("nextSequence").toString(),
            QString::number(qMin(i + 2, 4)));
    QCOMPARE(queue.status().value("count").toInt(), 3);
    QCOMPARE(collector.status().value("queuedEvents").toString(), QString("3"));
    QVERIFY(collector.status().value("externallyFed").toBool());
}

void DurableEventQueueTests::managedSenderRetainsUntilExactDurableReceipt()
{
    QTemporaryDir directory;
    DurableEventQueue queue;
    QVERIFY(open(queue, directory.filePath("events.db")));
    bool writerAlive=false;
    queue.probe([&] { writerAlive=true; });
    QTRY_VERIFY(writerAlive);
    QVERIFY(queue.enqueue("project-a", "node-1", testEvent()));
    QTRY_COMPARE(queue.status().value("count").toInt(), 1);
    Scada::ForwardWelcome welcome;
    welcome.nodeId="node-1";welcome.instanceId="instance-1";welcome.sessionEpoch=7;
    welcome.maxBatchBytes=4096;welcome.expectedConfigRevisions.insert("project-a","revision-1");
    QVector<QJsonObject> sent;
    QJsonObject first;
    {
        Scada::ManagedEventSender sender(&queue,welcome,"project-a",[&](QByteArrayView bytes){
            sent.append(QJsonDocument::fromJson(bytes.toByteArray()).object());return true;
        });
        QTRY_COMPARE(sent.size(),1);
        first=sent.first();
        QCOMPARE(queue.status().value("count").toInt(),1);
    }
    welcome.instanceId="instance-2";welcome.sessionEpoch=8;
    Scada::ManagedEventSender sender(&queue,welcome,"project-a",[&](QByteArrayView bytes){
        sent.append(QJsonDocument::fromJson(bytes.toByteArray()).object());return true;
    });
    QTRY_COMPARE(sent.size(),2);
    QCOMPARE(first.value("events"),sent.last().value("events"));
    QCOMPARE(first.value("streamId"),sent.last().value("streamId"));
    QJsonObject ack{{"protocolVersion","1"},{"schemaVersion",1},{"messageType","DataAck"},
        {"projectId","project-a"},{"nodeId","node-1"},{"instanceId","instance-2"},
        {"configRevision","revision-1"},{"streamId",first.value("streamId")},
        {"streamKind","event"},{"sessionEpoch","8"},{"nextSequence","2"},
        {"level","received"},{"checkpointId",QJsonValue::Null},{"committedConsumers",QJsonArray{}}};
    QVERIFY(sender.acknowledge(ack));
    QCOMPARE(queue.status().value("count").toInt(),1);
    ack.insert("level","locallyPersisted");ack.insert("checkpointId","checkpoint-1");
    ack.insert("sessionEpoch","7");QVERIFY(!sender.acknowledge(ack));
    ack.insert("sessionEpoch","8");ack.insert("nextSequence","3");QVERIFY(!sender.acknowledge(ack));
    ack.insert("nextSequence","2");QVERIFY(sender.acknowledge(ack));
    QTRY_COMPARE(queue.status().value("count").toInt(),0);
}

void DurableEventQueueTests::restartPreservesIdentityAndOnlyDurableAckDeletes()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("events.db"));
    QString firstId;
    QString streamId;
    {
        DurableEventQueue queue;
        QVERIFY(open(queue, path));
        QSignalSpy stored(&queue, &DurableEventQueue::eventStored);
        QVERIFY(queue.enqueue(QStringLiteral("project-a"), QStringLiteral("node-1"), testEvent()));
        QVERIFY(queue.enqueue(QStringLiteral("project-a"), QStringLiteral("node-1"), testEvent()));
        QTRY_COMPARE_WITH_TIMEOUT(stored.size(), 2, 5000);
        firstId = stored.first().at(0).toString();
        streamId = stored.first().at(1).toString();
        QCOMPARE(stored.at(1).at(2).toULongLong(), quint64(2));
        // Accepted writes must finish when the service shuts down normally.
        QVERIFY(queue.enqueue(QStringLiteral("project-a"), QStringLiteral("node-1"), testEvent()));
    }
    {
        DurableEventQueue queue;
        QVERIFY(open(queue, path));
        QCOMPARE(queue.status().value(QStringLiteral("count")).toInt(), 3);
        const auto items = page(queue).value(QStringLiteral("items")).toArray();
        QCOMPARE(items.size(), 3);
        QCOMPARE(items.first().toObject().value(QStringLiteral("streamId")).toString(), streamId);
        QCOMPARE(items.first().toObject().value(QStringLiteral("event")).toObject()
                     .value(QStringLiteral("eventId")).toString(), firstId);
        QCOMPARE(items.last().toObject().value(QStringLiteral("event")).toObject()
                     .value(QStringLiteral("sequence")).toString(), QStringLiteral("3"));
        QSignalSpy failed(&queue, &DurableEventQueue::operationFailed);
        queue.acknowledge(streamId, 4, QStringLiteral("received"), {});
        QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, 5000);
        QCOMPARE(failed.last().first().toString(), QStringLiteral("EVENT_DURABLE_ACK_REQUIRED"));
        QCOMPARE(queue.status().value(QStringLiteral("count")).toInt(), 3);
        queue.acknowledge(streamId, 5, QStringLiteral("locallyPersisted"), QStringLiteral("checkpoint-1"));
        QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 2, 5000);
        QCOMPARE(failed.last().first().toString(), QStringLiteral("EVENT_ACK_OUT_OF_RANGE"));
        QSignalSpy acknowledged(&queue, &DurableEventQueue::acknowledged);
        queue.acknowledge(streamId, 2, QStringLiteral("locallyPersisted"), QStringLiteral("checkpoint-2"));
        QTRY_COMPARE_WITH_TIMEOUT(acknowledged.size(), 1, 5000);
        QCOMPARE(queue.status().value(QStringLiteral("count")).toInt(), 2);
        QCOMPARE(page(queue).value(QStringLiteral("items")).toArray().first().toObject()
                     .value(QStringLiteral("event")).toObject().value(QStringLiteral("sequence")).toString(),
                 QStringLiteral("2"));
    }
    DurableEventQueue queue;
    QVERIFY(open(queue, path));
    QSignalSpy stored(&queue, &DurableEventQueue::eventStored);
    QVERIFY(queue.enqueue(QStringLiteral("project-a"), QStringLiteral("node-1"), testEvent()));
    QTRY_COMPARE_WITH_TIMEOUT(stored.size(), 1, 5000);
    QCOMPARE(stored.first().at(1).toString(), streamId);
    QCOMPARE(stored.first().at(2).toULongLong(), quint64(4));
    QSignalSpy acked(&queue, &DurableEventQueue::acknowledged);
    queue.acknowledge(streamId, 5, QStringLiteral("targetCommitted"),
                      QStringLiteral("checkpoint-3"), {QStringLiteral("history")});
    QTRY_COMPARE_WITH_TIMEOUT(acked.size(), 1, 5000);
    QCOMPARE(queue.status().value(QStringLiteral("count")).toInt(), 0);
}

void DurableEventQueueTests::committedEventSurvivesProcessKill()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("events.db"));
    QProcess writer;
    writer.start(QCoreApplication::applicationFilePath(),
                 {QStringLiteral("--crash-writer"), path});
    QVERIFY(writer.waitForStarted(5000));
    QByteArray output;
    QTRY_VERIFY_WITH_TIMEOUT((output += writer.readAllStandardOutput()).contains('\n'), 5000);
    const QJsonObject committed = QJsonDocument::fromJson(output.trimmed()).object();
    QVERIFY(!committed.value(QStringLiteral("eventId")).toString().isEmpty());
    writer.kill();
    QVERIFY(writer.waitForFinished(5000));
    QCOMPARE(writer.exitStatus(), QProcess::CrashExit);

    DurableEventQueue queue;
    QVERIFY(open(queue, path));
    const auto items = page(queue).value(QStringLiteral("items")).toArray();
    QCOMPARE(items.size(), 1);
    const auto stored = items.first().toObject();
    QCOMPARE(stored.value(QStringLiteral("streamId")), committed.value(QStringLiteral("streamId")));
    QCOMPARE(stored.value(QStringLiteral("event")).toObject().value(QStringLiteral("eventId")),
             committed.value(QStringLiteral("eventId")));
    QSignalSpy added(&queue, &DurableEventQueue::eventStored);
    QVERIFY(queue.enqueue(QStringLiteral("project-a"), QStringLiteral("node-1"), testEvent()));
    QTRY_COMPARE_WITH_TIMEOUT(added.size(), 1, 5000);
    QCOMPARE(added.first().at(1).toString(), committed.value(QStringLiteral("streamId")).toString());
    QCOMPARE(added.first().at(2).toULongLong(), quint64(2));
}

void DurableEventQueueTests::limitsPreserveOldEventsAndReportFailure()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    DurableEventQueue::Limits limits;
    limits.maximumEvents = 2;
    DurableEventQueue queue(limits);
    QVERIFY(open(queue, directory.filePath(QStringLiteral("events.db"))));
    QSignalSpy stored(&queue, &DurableEventQueue::eventStored);
    QSignalSpy failed(&queue, &DurableEventQueue::operationFailed);
    for (int i = 0; i < 3; ++i)
        QVERIFY(queue.enqueue(QStringLiteral("project-a"), QStringLiteral("node-1"), testEvent()));
    QTRY_COMPARE_WITH_TIMEOUT(stored.size(), 2, 5000);
    QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, 5000);
    QCOMPARE(failed.first().first().toString(), QStringLiteral("EVENT_QUEUE_FULL"));
    QCOMPARE(queue.status().value(QStringLiteral("count")).toInt(), 2);
    QCOMPARE(page(queue).value(QStringLiteral("items")).toArray().size(), 2);
    QVERIFY(!queue.enqueue(QStringLiteral("../invalid"), QStringLiteral("node-1"), testEvent()));
    QCOMPARE(failed.size(), 2);
    QJsonObject oversized = testEvent();
    oversized.insert(QStringLiteral("extra"), QString(20 * 1024, QLatin1Char('x')));
    QVERIFY(!queue.enqueue(QStringLiteral("project-a"), QStringLiteral("node-1"), oversized));
    QCOMPARE(failed.size(), 3);

    limits.maximumEvents = 10;
    limits.maximumBytes = 1024;
    DurableEventQueue byteLimited(limits);
    QVERIFY(open(byteLimited, directory.filePath(QStringLiteral("bytes.db"))));
    QSignalSpy byteFailure(&byteLimited, &DurableEventQueue::operationFailed);
    QJsonObject large = testEvent();
    large.insert(QStringLiteral("extra"), QString(1024, QLatin1Char('x')));
    QVERIFY(byteLimited.enqueue(QStringLiteral("project-a"), QStringLiteral("node-1"), large));
    QTRY_COMPARE_WITH_TIMEOUT(byteFailure.size(), 1, 5000);
    QCOMPARE(byteFailure.first().first().toString(), QStringLiteral("EVENT_QUEUE_FULL"));
    QCOMPARE(byteLimited.status().value(QStringLiteral("count")).toInt(), 0);
}

void DurableEventQueueTests::paginationAndProjectStreamsRemainIndependent()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    DurableEventQueue queue;
    QVERIFY(open(queue, directory.filePath(QStringLiteral("events.db"))));
    QSignalSpy stored(&queue, &DurableEventQueue::eventStored);
    QVERIFY(queue.enqueue(QStringLiteral("project-a"), QStringLiteral("node-1"), testEvent()));
    QVERIFY(queue.enqueue(QStringLiteral("project-b"), QStringLiteral("node-1"), testEvent()));
    QTRY_COMPARE_WITH_TIMEOUT(stored.size(), 2, 5000);
    QCOMPARE(stored.first().at(2).toULongLong(), quint64(1));
    QCOMPARE(stored.last().at(2).toULongLong(), quint64(1));
    QVERIFY(stored.first().at(1) != stored.last().at(1));
    const auto first = page(queue, 0, 1);
    QVERIFY(first.value(QStringLiteral("hasMore")).toBool());
    const auto second = page(queue, first.value(QStringLiteral("nextAfterId")).toString().toULongLong(), 1);
    QVERIFY(!second.value(QStringLiteral("hasMore")).toBool());
    QCOMPARE(second.value(QStringLiteral("items")).toArray().first().toObject()
                 .value(QStringLiteral("projectId")).toString(), QStringLiteral("project-b"));
    QCOMPARE(page(queue, 0, 101).value(QStringLiteral("errorCode")).toString(), QStringLiteral("EVENT_PAGE_INVALID"));
    QSignalSpy acked(&queue, &DurableEventQueue::acknowledged);
    queue.acknowledge(stored.first().at(1).toString(), 2,
                      QStringLiteral("locallyPersisted"), QStringLiteral("checkpoint-1"));
    QTRY_COMPARE_WITH_TIMEOUT(acked.size(), 1, 5000);
    const auto remaining = page(queue).value(QStringLiteral("items")).toArray();
    QCOMPARE(remaining.size(), 1);
    QCOMPARE(remaining.first().toObject().value(QStringLiteral("projectId")).toString(), QStringLiteral("project-b"));
}

void DurableEventQueueTests::invalidPathReportsUnavailable()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    DurableEventQueue queue;
    QSignalSpy failed(&queue, &DurableEventQueue::operationFailed);
    QVERIFY(!open(queue, directory.path()));
    QCOMPARE(failed.size(), 1);
    QVERIFY(!queue.status().value(QStringLiteral("ready")).toBool());
}

void DurableEventQueueTests::collectorCapturesRepeatedSoeInMixedProtocolProject()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    DurableEventQueue queue;
    QVERIFY(open(queue, directory.filePath(QStringLiteral("events.db"))));
    ProjectModel model;
    ChannelDefinition input;
    input.id = {QStringLiteral("input")};
    input.name = QStringLiteral("IEC104 input");
    Iec104ClientConfig config;
    config.remoteAddress = QStringLiteral("127.0.0.1");
    input.config = config;
    model.channels.append(input);
    ChannelDefinition modbus;
    modbus.id = {QStringLiteral("modbus")};
    modbus.name = QStringLiteral("Modbus input");
    modbus.protocol = ProtocolKind::ModbusTcp;
    ModbusTcpClientConfig modbusConfig;
    modbusConfig.remoteAddress = QStringLiteral("127.0.0.1");
    modbus.config = modbusConfig;
    model.channels.append(modbus);
    PointDefinition point;
    point.id = {QStringLiteral("point-1")};
    point.name = QStringLiteral("SOE point");
    model.points.append(point);
    PointBinding binding;
    binding.id = {QStringLiteral("binding-1")};
    binding.pointId = point.id;
    binding.channelId = input.id;
    binding.address = Iec104Address{1, 1};
    model.bindings.append(binding);
    point.id = {QStringLiteral("point-2")};
    model.points.append(point);
    PointBinding unsupported;
    unsupported.id = {QStringLiteral("binding-2")};
    unsupported.pointId = point.id;
    unsupported.channelId = modbus.id;
    ModbusAddress address;
    address.table = ModbusTable::Coil;
    address.valueEncoding = ModbusValueEncoding::Boolean;
    unsupported.address = address;
    model.bindings.append(unsupported);
    ProjectRuntime runtime;
    const auto loaded = runtime.load(model, {});
    QVERIFY2(loaded, qPrintable(loaded.error().message));
    Scada::ManagedPointSource currentValues;
    QVERIFY(currentValues.attach(&runtime));
    QVERIFY(!currentValues.canStream());
    Scada::SoeEventCollector collector;
    QVERIFY(collector.attach(&runtime, &queue, QStringLiteral("project-a"),
                              QStringLiteral("node-1"), QStringLiteral("revision-9")));
    QCOMPARE(collector.status().value(QStringLiteral("supportedBindings")).toInt(), 1);
    QCOMPARE(collector.status().value(QStringLiteral("unsupportedBindings")).toInt(), 1);
    QSignalSpy stored(&queue, &DurableEventQueue::eventStored);
    for (int i = 0; i < 3; ++i) {
        PointValue value;
        value.pointId = binding.pointId;
        value.value = bool(i % 2);
        value.eventKind = PointEventKind::SequenceOfEvents;
        value.quality.protocolRawCode = QByteArray(1, char(0));
        value.receiveTimestamp.absoluteUtc = QDateTime::currentDateTimeUtc();
        PropagationContext origin;
        origin.originBindingId = binding.id;
        origin.originChannelId = binding.channelId;
        origin.originGeneration = 5;
        QVERIFY(runtime.pointStore()->update(value, origin));
    }
    QTRY_COMPARE_WITH_TIMEOUT(stored.size(), 3, 5000);
    const auto items = page(queue).value(QStringLiteral("items")).toArray();
    QCOMPARE(items.size(), 3);
    const auto saved = items.last().toObject().value(QStringLiteral("event")).toObject();
    QCOMPARE(saved.value(QStringLiteral("sequence")).toString(), QStringLiteral("3"));
    QCOMPARE(saved.value(QStringLiteral("effectiveConfigRevision")).toString(), QStringLiteral("revision-9"));
    QCOMPARE(saved.value(QStringLiteral("sourceGeneration")).toString(), QStringLiteral("5"));
    QVERIFY(saved.value(QStringLiteral("sourceEventId")).isNull());
    QVERIFY(!saved.value(QStringLiteral("eventId")).toString().isEmpty());
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    if (argc == 3 && QString::fromLocal8Bit(argv[1]) == QStringLiteral("--crash-writer")) {
        DurableEventQueue queue;
        QObject::connect(&queue, &DurableEventQueue::ready, &app, [&](bool success) {
            if (!success || !queue.enqueue(QStringLiteral("project-a"),
                                           QStringLiteral("node-1"), testEvent())) app.exit(2);
        });
        QObject::connect(&queue, &DurableEventQueue::eventStored, &app,
            [](const QString &eventId, const QString &streamId, quint64 sequence) {
                QByteArray committed = QJsonDocument(QJsonObject{
                    {QStringLiteral("eventId"), eventId},
                    {QStringLiteral("streamId"), streamId},
                    {QStringLiteral("sequence"), QString::number(sequence)}})
                    .toJson(QJsonDocument::Compact);
                committed.append('\n');
                std::fwrite(committed.constData(), 1, size_t(committed.size()), stdout);
                std::fflush(stdout);
            });
        if (!queue.open(QString::fromLocal8Bit(argv[2]))) return 2;
        return app.exec();
    }
    DurableEventQueueTests tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "durable_event_queue_tests.moc"
