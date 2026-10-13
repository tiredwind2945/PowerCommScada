#include "powercommscada/persistence/mysql/MySqlEventConsumerRepository.h"
#include "powercommscada/persistence/mysql/MySqlEventHistorySampleRepository.h"
#include "powercommscada/persistence/mysql/MySqlEventInboxRepository.h"
#include "powercommscada/persistence/mysql/MySqlProjectRepository.h"
#include "powercommscada/persistence/mysql/MySqlMigrations.h"
#include "powercommscada/persistence/mysql/MySqlMigrationRunner.h"
#include "powercommscada/project/EventConsumerCheckpointPackageCodec.h"
#include "powercommscada/project/EventHistorySamplePackageCodec.h"
#include "powercommscada/project/EventInputPackageCodec.h"
#include <QJsonDocument>
#include <QTest>
#include <limits>
using namespace powercommscada;
using namespace persistence::mysql;
namespace {
QJsonObject eventObject(int sequence) {
    return {{"eventId",QStringLiteral("event-%1").arg(sequence)},{"sequence",QString::number(sequence)},
        {"eventKind","pointTransition"},{"effectiveConfigRevision","revision-old"},
        {"pointId","point-1"},{"bindingId","binding-1"},{"channelId","input"},
        {"sourceGeneration","1"},{"sourceEventId",QJsonValue::Null},{"sourceSequence",QJsonValue::Null},
        {"origin","live"},{"value",QJsonObject{{"kind","singlePoint"},{"value",bool(sequence%2)}}},
        {"quality",QJsonObject{{"validity","good"},{"freshness","fresh"},{"test",false},
            {"substituted",false},{"raw",QJsonValue::Null}}},
        {"sourceTime",QJsonValue::Null},{"receivedTime",QJsonObject{{"seconds","1700000000"},{"nanos",345000000}}}};
}
const event::EventStreamId stream{QStringLiteral("history-project"),QStringLiteral("node-1"),QStringLiteral("stream-1")};
}
class EventHistoryPersistenceTest final:public QObject {
    Q_OBJECT
private slots:
    void backupParticipantsPreserveEventsAndResetConsumers();
    void realMySqlIdempotencyCheckpointsAndRestart();
};
void EventHistoryPersistenceTest::backupParticipantsPreserveEventsAndResetConsumers() {
    using namespace project;
    PackageParticipantRegistry participants;
    QVERIFY(participants.add(ProjectPackageCodec::descriptor()));
    QVERIFY(participants.add(EventInputPackageCodec::descriptor()));
    QVERIFY(participants.add(EventHistorySamplePackageCodec::descriptor()));
    QVERIFY(participants.add(EventConsumerCheckpointPackageCodec::descriptor()));
    QVector<PackageParticipantDescriptor> ordered;
    QVERIFY(participants.resolveOrder(PackageCoverage::FullBackup,&ordered));
    QCOMPARE(ordered.size(),4);QCOMPARE(ordered[1].participantId,QStringLiteral("event.inputs"));
    history::EventHistorySample sample{stream,eventObject(1)};
    const auto bytes=EventHistorySamplePackageCodec::encode(sample);QVERIFY(!bytes.isEmpty());
    std::optional<history::EventHistorySample> restored;
    QVERIFY(EventHistorySamplePackageCodec::decode(bytes,ProjectPackageImportMode::BackupRestore,&restored));
    QVERIFY(restored);QCOMPARE(restored->event,sample.event);QCOMPARE(restored->stream.projectId,stream.projectId);
    QVERIFY(EventHistorySamplePackageCodec::decode(bytes,ProjectPackageImportMode::Clone,&restored));QVERIFY(!restored);
    QVERIFY(EventHistorySamplePackageCodec::decode(bytes,ProjectPackageImportMode::ProjectImport,&restored));QVERIFY(!restored);
    auto corrupt=QJsonDocument::fromJson(bytes).object();corrupt["sampleBase64"]="e30=";
    QVERIFY(!EventHistorySamplePackageCodec::decode(QJsonDocument(corrupt).toJson(),ProjectPackageImportMode::BackupRestore,&restored));
    event::EventConsumerCheckpoint checkpoint{stream,QStringLiteral("history-events-v1"),44,7,QByteArrayLiteral("state-from-backup")};
    const auto checkpointBytes=EventConsumerCheckpointPackageCodec::encode(checkpoint);QVERIFY(!checkpointBytes.isEmpty());
    std::optional<event::EventConsumerCheckpoint> reset;
    QVERIFY(EventConsumerCheckpointPackageCodec::decode(checkpointBytes,ProjectPackageImportMode::BackupRestore,&reset));
    QVERIFY(reset);QCOMPARE(reset->nextSequence,quint64(1));QCOMPARE(reset->rowVersion,quint64(0));QVERIFY(reset->stateBytes.isEmpty());
    QCOMPARE(reset->stream.streamId,checkpoint.stream.streamId);
    QVERIFY(EventConsumerCheckpointPackageCodec::decode(checkpointBytes,ProjectPackageImportMode::Clone,&reset));QVERIFY(!reset);
    corrupt=QJsonDocument::fromJson(checkpointBytes).object();corrupt["stateBase64"]="*invalid*";
    QVERIFY(!EventConsumerCheckpointPackageCodec::decode(QJsonDocument(corrupt).toJson(),ProjectPackageImportMode::BackupRestore,&reset));
    checkpoint.stateBytes=QByteArray(8*1024*1024+1,'x');QVERIFY(EventConsumerCheckpointPackageCodec::encode(checkpoint).isEmpty());
}
void EventHistoryPersistenceTest::realMySqlIdempotencyCheckpointsAndRestart() {
    const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if(!database.startsWith("powercommscada_event_history_") || qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)
        QSKIP("A disposable event-history MySQL database is required");
    MySqlProbeConfig db;db.host=QStringLiteral("127.0.0.1");db.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));db.databaseName=database;db.username=QStringLiteral("root");
    const auto migrations=loadMySqlMigrations();QVERIFY(migrations);
    MySqlMigrationOptions options;options.connection=db;options.actor=QStringLiteral("event-history-test");options.backupConfirmed=true;
    auto migration=MySqlMigrationRunner::apply(options,{},migrations.value());QVERIFY2(migration,migration?"":qPrintable(migration.error().diagnosticCode));QCOMPARE(migration.value().versionAfter,migrations.value().constLast().logicalVersion);
    migration=MySqlMigrationRunner::apply(options,{},migrations.value());QVERIFY(migration);
    auto projects=MySqlProjectRepository::connect(db,{});QVERIFY(projects);
    project::Project p;p.projectId=stream.projectId;p.name=QStringLiteral("event history");p.status=project::ProjectStatus::PendingActivation;QVERIFY(projects.value()->create(p));
    auto inbox=MySqlEventInboxRepository::connect(db,{});QVERIFY(inbox);
    QVERIFY(inbox.value()->persist({stream.projectId,stream.nodeId,stream.streamId,{eventObject(1),eventObject(2),eventObject(3)}}));
    auto connected=MySqlEventConsumerRepository::connect(db,{});QVERIFY(connected);auto consumer=connected.takeValue();
    auto histories=MySqlEventHistorySampleRepository::connect(db,{});QVERIFY(histories);auto historyRepo=histories.takeValue();
    const auto pending=consumer->pendingStreams(u"history-events-v1",std::nullopt,10);QVERIFY(pending);QCOMPARE(pending.value().size(),1);
    auto page=consumer->loadPage(u"history-events-v1",stream,2);QVERIFY(page);QCOMPARE(page.value().checkpoint.rowVersion,quint64(0));QCOMPARE(page.value().events.size(),2);
    auto initial=page.value().checkpoint;
    QVector<history::EventHistorySample> first{{stream,eventObject(1)},{stream,eventObject(2)}};
    QVERIFY(historyRepo->appendBatch(first));QVERIFY(historyRepo->appendBatch(first));
    const realtime::UtcInstant from{1700000000,0},through{1700000001,0};
    auto selected=historyRepo->query(stream.projectId,u"point-1",from,through,10);QVERIFY(selected);QCOMPARE(selected.value().size(),2);
    auto altered=eventObject(1);altered["origin"]="replay";
    QVERIFY(!historyRepo->appendBatch({{stream,eventObject(3)},{stream,altered}}));
    selected=historyRepo->query(stream.projectId,u"point-1",from,through,10);QVERIFY(selected);QCOMPARE(selected.value().size(),2);
    altered=eventObject(3);altered["eventId"]="event-1";QVERIFY(!historyRepo->appendBatch({{stream,altered}}));
    QVERIFY(!consumer->commit(initial,5,{}));QVERIFY(!consumer->commit(initial,2,QByteArray(8*1024*1024+1,'x')));
    auto committed=consumer->commit(initial,3,QByteArrayLiteral("baseline"));QVERIFY(committed);QCOMPARE(committed.value().rowVersion,quint64(1));
    QVERIFY(!consumer->commit(initial,3,{}));
    page=consumer->loadPage(u"history-events-v1",stream,100);QVERIFY(page);QCOMPARE(page.value().events.size(),1);QCOMPARE(page.value().events[0].toObject().value("sequence").toString(),QStringLiteral("3"));
    QVERIFY(historyRepo->appendBatch({{stream,eventObject(3)}}));
    // Reopen after target commit but before checkpoint: the same raw input is retried safely.
    consumer.reset();historyRepo.reset();connected=MySqlEventConsumerRepository::connect(db,{});histories=MySqlEventHistorySampleRepository::connect(db,{});QVERIFY(connected);QVERIFY(histories);consumer=connected.takeValue();historyRepo=histories.takeValue();
    page=consumer->loadPage(u"history-events-v1",stream,100);QVERIFY(page);QCOMPARE(page.value().events.size(),1);
    QVERIFY(historyRepo->appendBatch({{stream,eventObject(3)}}));QVERIFY(consumer->commit(page.value().checkpoint,4,QByteArrayLiteral("final")));
    const auto complete=consumer->pendingStreams(u"history-events-v1",std::nullopt,10);QVERIFY(complete);QVERIFY(complete.value().isEmpty());
    selected=historyRepo->query(stream.projectId,u"point-1",from,through,1);QVERIFY(selected);QCOMPARE(selected.value().size(),1);
    history::EventHistoryCursor cursor{{1700000000,345000000},stream.nodeId,stream.streamId,1};
    selected=historyRepo->query(stream.projectId,u"point-1",from,through,10,cursor);QVERIFY(selected);QCOMPARE(selected.value().size(),2);QCOMPARE(selected.value()[0].event.value("sequence").toString(),QStringLiteral("2"));
    selected=historyRepo->query(u"other-project",u"point-1",from,through,10);QVERIFY(selected);QVERIFY(selected.value().isEmpty());
    QVERIFY(!consumer->loadPage(u"other-consumer",stream,10));
    QVERIFY(!historyRepo->query(stream.projectId,u"point-1",through,from,10));
}
QTEST_GUILESS_MAIN(EventHistoryPersistenceTest)
#include "test_mysql_event_history.moc"
