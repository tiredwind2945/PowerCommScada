#include "powercommscada/persistence/mysql/MySqlEventConsumerRepository.h"
#include "powercommscada/integration/forward/EventHistoryCheckpoint.h"
#include "powercommscada/persistence/mysql/MySqlAlarmRecoveryRepository.h"
#include "powercommscada/persistence/mysql/MySqlEventHistorySampleRepository.h"
#include "powercommscada/persistence/mysql/MySqlHistorySampleRepository.h"
#include "powercommscada/persistence/mysql/MySqlHistoryRetentionRepository.h"
#include "powercommscada/persistence/mysql/MySqlRetentionTaskRepository.h"
#include "powercommscada/project/HistoryRetentionPackageCodec.h"
#include "powercommscada/project/HistorySamplePackageCodec.h"
#include "powercommscada/project/RetentionTaskPackageCodec.h"
#include "powercommscada/project/RetentionCatalogProof.h"
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QSqlError>
#include "../../server/persistence/adapters/mysql/src/infrastructure/AutomaticHistoryPublicationPrivate.h"
#include <QScopeGuard>
#include <QSemaphore>
#include <chrono>
#include <future>
#include <QUuid>
#include <QJsonArray>
#include "powercommscada/persistence/mysql/MySqlEventInboxRepository.h"
#include "powercommscada/persistence/mysql/MySqlProjectRepository.h"
#include "powercommscada/persistence/mysql/MySqlMigrations.h"
#include "powercommscada/persistence/mysql/MySqlMigrationRunner.h"
#include "powercommscada/project/EventConsumerCheckpointPackageCodec.h"
#include "powercommscada/project/EventHistorySamplePackageCodec.h"
#include "powercommscada/project/EventInputPackageCodec.h"
#include "powercommscada/project/EventInputStreamPackageCodec.h"
#include <QJsonDocument>
#include <QCryptographicHash>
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
    void retentionCodecPreservesBoundaryAndQuarantinesAuthority();
    void realMySqlIdempotencyCheckpointsAndRestart();
    // The raw-producer fault fixture intentionally leaves a global unsealed
    // watermark. Verify automatic cleanup before installing that blocker.
    void realMySqlAutomaticHistoryCleanup();
    void realMySqlPersistentRawCleanupAndProducer();
    void realMySqlRateLimitCapsChunksAndPersistsResumeFence();
    void realMySqlRetentionCommitUnknownUsesOriginalChunk();
    void realMySqlProducerBatchEnqueueCommitUnknown();
    void realMySqlProducerBatchRetireCommitUnknown();
    void realMySqlProducerBarrierEnqueueCommitUnknown();
private:
    void producerBatchCommitUnknown(bool retirement,bool withBarrier=false);
};
void EventHistoryPersistenceTest::realMySqlAutomaticHistoryCleanup()
{
    const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if (!database.startsWith("powercommscada_event_history_")
        || qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)
        QSKIP("A disposable event-history MySQL database is required");
    MySqlProbeConfig config;
    config.host="127.0.0.1";
    config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));
    config.databaseName=database;
    config.username="root";
    const auto migrations=loadMySqlMigrations();
    QVERIFY(migrations);
    MySqlMigrationOptions options;
    options.connection=config;
    options.actor="automatic-retention-test";
    options.backupConfirmed=true;
    QVERIFY(MySqlMigrationRunner::apply(options,{},migrations.value()));

    const auto name=QStringLiteral("automatic-history-fixture");
    auto db=QSqlDatabase::addDatabase("QMYSQL",name);
    auto cleanup=qScopeGuard([&]{db.close();db={};QSqlDatabase::removeDatabase(name);});
    db.setHostName(config.host);
    db.setPort(config.port);
    db.setDatabaseName(database);
    QVERIFY(db.open(config.username,{}));
    QSqlQuery sql(db);
    const auto execute=[&](const QString &statement) {
        const bool ok=sql.exec(statement);
        if (!ok) qWarning().noquote()<<sql.lastError().text();
        return ok;
    };
    const auto utc=QStringLiteral("UTC_TIMESTAMP(6)");
    QVERIFY(execute("INSERT INTO projects(project_id,name,project_status,row_version,created_at,updated_at) "
        "VALUES('automatic-project','Automatic history','pending_activation',1,"+utc+","+utc+")"));
    QVERIFY(execute("INSERT INTO project_revisions(revision_id,project_id,revision_number,revision_status,change_note,row_version,created_at,updated_at) "
        "VALUES('automatic-revision','automatic-project',1,'draft','',1,"+utc+","+utc+")"));
    QVERIFY(execute("INSERT INTO project_engineering_setups(revision_id,row_version,setup_json) "
        "VALUES('automatic-revision',1,JSON_OBJECT('scheme','auxiliary','historyAutoCleanupEnabled',TRUE,'historyRetentionDays',1))"));
    QVERIFY(execute("INSERT INTO iam_users VALUES('automatic-authorizer','autoclean','autoclean','Automatic cleanup',1,0,1,1,"+utc+","+utc+")"));
    QVERIFY(execute("INSERT INTO iam_project_users VALUES('automatic-project','automatic-authorizer')"));
    QVERIFY(execute("INSERT INTO iam_roles VALUES('automatic-role','Automatic',1,1,"+utc+","+utc+"),('automatic-split','Split',1,1,"+utc+","+utc+")"));
    QVERIFY(execute("INSERT INTO iam_subject_role_scope_bindings(binding_id,subject_type,subject_id,role_id,project_id,scope_type,scope_id,enabled,row_version,created_at,updated_at) "
        "VALUES('automatic-binding','human_user','automatic-authorizer','automatic-role','automatic-project','project','automatic-project',1,1,"+utc+","+utc+"),"
        "('automatic-other-binding','human_user','automatic-authorizer','automatic-split','automatic-project','project','automatic-project',1,1,"+utc+","+utc+")"));
    for (const auto *action : {"project.publish","history.read","history.retention.manage","history.retention.execute"}) {
        sql.prepare("INSERT INTO iam_role_permissions VALUES(?,?,UTC_TIMESTAMP(6))");
        sql.addBindValue(QString::fromLatin1(action)==u"history.retention.execute"?"automatic-split":"automatic-role");
        sql.addBindValue(QString::fromLatin1(action));
        QVERIFY2(sql.exec(),qPrintable(sql.lastError().text()));
    }
    const equipment::ScopeAuthorization actor{"automatic-authorizer","05f81df4-5614-4a2d-9830-d439af255785",1,false,false,{},true};
    auto repo=MySqlRetentionTaskRepository::connect(config,{});
    QVERIFY(repo);
    const auto draft=repo.value()->automaticCleanup(u"automatic-draft");
    QVERIFY(draft);
    QCOMPARE(draft.value().value("state").toString(),QString("disabled"));
    QVERIFY(db.transaction());
    const auto split=automatic_history::applyPublication(db,u"automatic-project",u"automatic-revision",{},actor,true);
    QVERIFY(!split);
    QCOMPARE(split.error().code,persistence::DbErrorCode::PermissionDenied);
    QVERIFY(db.rollback());

    QVERIFY(execute("UPDATE iam_role_permissions SET role_id='automatic-role' WHERE role_id='automatic-split'"));
    QVERIFY(db.transaction());
    const auto published=automatic_history::applyPublication(db,u"automatic-project",u"automatic-revision",{},actor,true);
    QVERIFY2(published,published?"":qPrintable(published.error().diagnosticCode));
    QVERIFY(execute("UPDATE project_revisions SET revision_status='published' WHERE revision_id='automatic-revision'"));
    QVERIFY(execute("UPDATE projects SET active_revision_id='automatic-revision',project_status='active' WHERE project_id='automatic-project'"));
    QVERIFY(db.commit());

    const auto now=QDateTime::currentDateTimeUtc().toSecsSinceEpoch();
    // A clean producer watermark permits the historical range. The existing
    // task suite independently verifies producer interruptions and replay.
    const auto run=repo.value()->producerBegin("automatic-producer");
    QVERIFY2(run,run?"":qPrintable(run.error().diagnosticCode));
    QVERIFY(repo.value()->producerBarrier(u"automatic-producer",{now,0}));
    QVERIFY(repo.value()->producerAdvance(u"automatic-producer",{now,0},true));
    auto physical=MySqlHistorySampleRepository::connect(config,{});
    QVERIFY(physical);
    history::HistorySample sample;
    sample.identity={"automatic-project","automatic-node","automatic-instance","automatic-revision","automatic-stream"};
    sample.sessionEpoch=1;
    sample.sequence=1;
    sample.point.pointId="retired-point";
    sample.point.bindingId="automatic-binding";
    sample.point.channelId="automatic-channel";
    sample.point.sourceGeneration=1;
    sample.point.value=42.0;
    sample.point.quality.validity=realtime::Validity::Good;
    sample.point.quality.freshness=realtime::Freshness::Fresh;
    sample.point.receivedTime={now-172800,0};
    auto recent=sample;
    recent.sequence=2;
    recent.point.receivedTime={now-60,0};
    const auto instant=[](qint64 seconds){ return QJsonObject{{"seconds",QString::number(seconds)},{"nanos",0}}; };
    const QJsonObject calcQuality{{"validity","good"},{"freshness","fresh"},{"test",false},
        {"substituted",false},{"raw",QJsonValue::Null}};
    const QJsonObject calculated{{"schemaVersion",1},{"sourceKind","calculated"},{"projectId","automatic-project"},
        {"configRevision","automatic-revision"},{"pointId","retired-point"},{"definitionSha256",QString(64,'a')},
        {"executionId","automatic-execution"},{"sequence","1"},{"availability","current"},
        {"value",QJsonObject{{"kind","int64"},{"value","42"}}},{"quality",calcQuality},
        {"sourceTime",QJsonValue::Null},{"calculatedAt",instant(now-172800)},{"dependencies",QJsonArray{"input-point"}},
        {"evidence",QJsonArray{}},{"errorCode",""}};
    history::HistorySample derived;
    QVERIFY(history::HistorySampleCodec::fromCalculated(calculated,&derived));
    QVERIFY(physical.value()->appendBatch({sample,recent,derived}));
    auto events=MySqlEventHistorySampleRepository::connect(config,{});
    QVERIFY(events);
    auto event=eventObject(1);
    event["pointId"]="retired-point";
    event["effectiveConfigRevision"]="automatic-revision";
    const event::EventStreamId eventStream{"automatic-project","automatic-node","separate-soe-stream"};
    QVERIFY(events.value()->appendBatch({{eventStream,event}}));
    const history::RetentionTarget target{"history","automatic-project","retired-point",{},{}};
    QVERIFY(repo.value()->pin("automatic-pin",target,"backup","automatic-backup",instant(now-200000),instant(now-170000)));
    auto batch=repo.value()->automaticCleanup(u"automatic-blocked");
    QVERIFY2(batch,batch?"":qPrintable(batch.error().diagnosticCode));
    QCOMPARE(batch.value().value("state").toString(),QString("blocked"));
    QVERIFY(repo.value()->releasePin(u"automatic-pin",u"automatic-backup"));
    QVERIFY(execute("UPDATE history_automatic_cleanup SET next_eligible_at=NULL WHERE project_id='automatic-project'"));
    const auto mode=qEnvironmentVariable("POWERCOMMSCADA_TEST_RETENTION_COMMIT_MODE");
    if (mode.isEmpty()) {
        batch=repo.value()->automaticCleanup(u"automatic-committed");
        QVERIFY2(batch,batch?"":qPrintable(batch.error().diagnosticCode));
        QVERIFY2(batch.value().value("deleted").toInt()==2,
                 QJsonDocument(batch.value()).toJson(QJsonDocument::Compact).constData());
    } else {
        auto faultConfig=config;
        faultConfig.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_RETENTION_PROXY_PORT"));
        auto fault=MySqlRetentionTaskRepository::connect(faultConfig,{});
        QVERIFY(fault);
        batch=fault.value()->automaticCleanup(u"automatic-committed");
        QVERIFY2(!batch, "Expected a lost COMMIT response");
        QCOMPARE(batch.error().code,persistence::DbErrorCode::CommitResultUnknown);
        auto outcome=repo.value()->automaticCleanup(u"automatic-committed",true);
        QTRY_VERIFY_WITH_TIMEOUT(outcome || (outcome=repo.value()->automaticCleanup(u"automatic-committed",true)),5000);
        if (mode==u"before_commit") {
            QCOMPARE(outcome.value().value("state").toString(),QString("absent"));
            batch=repo.value()->automaticCleanup(u"automatic-committed");
            QVERIFY2(batch,batch?"":qPrintable(batch.error().diagnosticCode));
            QVERIFY2(batch.value().value("deleted").toInt()==2,
                QJsonDocument(batch.value()).toJson(QJsonDocument::Compact).constData());
        } else {
            QCOMPARE(outcome.value().value("state").toString(),QString("committed"));
        }
    }
    repo=MySqlRetentionTaskRepository::connect(config,{});
    QVERIFY(repo);
    const auto original=repo.value()->automaticCleanup(u"automatic-committed",true);
    QVERIFY(original);
    QCOMPARE(original.value().value("state").toString(),QString("committed"));
    const auto missing=repo.value()->automaticCleanup(u"automatic-not-committed",true);
    QVERIFY(missing);
    QCOMPARE(missing.value().value("state").toString(),QString("absent"));
    QVERIFY(!physical.value()->appendBatch({sample}));
    const auto current=physical.value()->query(u"automatic-project",u"retired-point",{now-120,0},{now,0},10);
    QVERIFY(current);
    QCOMPARE(current.value().size(),1);
    const auto soe=events.value()->query(u"automatic-project",u"retired-point",{1700000000,0},{1700000001,0},10);
    QVERIFY(soe);
    QCOMPARE(soe.value().size(),1);
    QVERIFY(execute("UPDATE iam_subject_role_scope_bindings SET enabled=0 WHERE binding_id='automatic-binding'"));
    QVERIFY(execute("UPDATE history_automatic_cleanup SET next_eligible_at=NULL WHERE project_id='automatic-project'"));
    batch=repo.value()->automaticCleanup(u"automatic-revoked");
    QVERIFY(batch);
    QCOMPARE(batch.value().value("reason").toString(),QString("HISTORY_AUTO_CLEANUP_AUTHORIZATION_REQUIRED"));
    QVERIFY(execute("UPDATE history_automatic_cleanup SET enabled=0 WHERE project_id='automatic-project'"));
}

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
    checkpoint.retainedFrom=2;checkpoint.stateBytes=QJsonDocument(QJsonObject{{"schemaVersion",1},{"points",QJsonArray{eventObject(1)}}}).toJson(QJsonDocument::Compact);auto retained=EventConsumerCheckpointPackageCodec::encode(checkpoint);QVERIFY(!retained.isEmpty());QVERIFY(EventConsumerCheckpointPackageCodec::decode(retained,ProjectPackageImportMode::BackupRestore,&reset));QCOMPARE(reset->nextSequence,quint64(44));QCOMPARE(reset->rowVersion,quint64(7));QCOMPARE(reset->retainedFrom,quint64(2));QCOMPARE(reset->stateBytes,checkpoint.stateBytes);event::EventInputStreamCheckpoint input{stream.projectId,stream.nodeId,stream.streamId,44,"stream-checkpoint",2};std::optional<event::EventInputStreamCheckpoint> restoredStream;QVERIFY(EventInputStreamPackageCodec::decode(EventInputStreamPackageCodec::encode(input),ProjectPackageImportMode::BackupRestore,&restoredStream));QCOMPARE(restoredStream->retainedFrom,quint64(2));
    checkpoint.stateBytes=QByteArray(8*1024*1024+1,'x');QVERIFY(EventConsumerCheckpointPackageCodec::encode(checkpoint).isEmpty());
}
void EventHistoryPersistenceTest::retentionCodecPreservesBoundaryAndQuarantinesAuthority() {
    history::HistoryRetentionHead head{{"project-1","point-1","history"},true,1095,7,realtime::UtcInstant{20,99}};
    history::HistoryRetentionRecord record{"head","project-1","point-1","history",{},history::historyRetentionHeadJson(head)};
    auto bytes=project::HistoryRetentionPackageCodec::encode(record);QVERIFY(!bytes.isEmpty());
    std::optional<history::HistoryRetentionRecord> restored;
    QVERIFY(project::HistoryRetentionPackageCodec::decode(bytes,project::ProjectPackageImportMode::BackupRestore,&restored));
    QVERIFY(restored);QVERIFY(!restored->payload["enabled"].toBool());QCOMPARE(restored->payload["retainedFrom"],record.payload["retainedFrom"]);
    QVERIFY(project::HistoryRetentionPackageCodec::decode(bytes,project::ProjectPackageImportMode::Clone,&restored));QVERIFY(!restored);
    const auto now=QDateTime::currentDateTimeUtc();
    record={"pin",{}, {},"all","pin-1",{{"ownerId","backup-1"},{"ownerKind","backup"},{"createdAt",now.toString(Qt::ISODateWithMs)},{"state","active"}}};
    bytes=project::HistoryRetentionPackageCodec::encode(record);QVERIFY(!bytes.isEmpty());
    QVERIFY(project::HistoryRetentionPackageCodec::decode(bytes,project::ProjectPackageImportMode::BackupRestore,&restored));QCOMPARE(restored->payload["state"].toString(),QStringLiteral("archived"));
    history::HistorySample sample;sample.identity={"project-1","node-1","instance-1","revision-old","stream-1"};sample.sessionEpoch=1;sample.sequence=9;
    sample.point.pointId="point-1";sample.point.bindingId="binding-1";sample.point.channelId="channel-1";sample.point.sourceGeneration=1;
    sample.point.value=quint64{18446744073709551615ULL};sample.point.quality.validity=realtime::Validity::Good;sample.point.quality.freshness=realtime::Freshness::Fresh;sample.point.receivedTime={19,999999999};
    QByteArray raw;QVERIFY(history::HistorySampleCodec::encode(sample,&raw));
    record={"baseline","project-1","point-1","history",{},{{"retainedFrom",QJsonObject{{"seconds","20"},{"nanos",0}}},{"sampleBase64",QString::fromLatin1(raw.toBase64())},{"sampleSha256",QString::fromLatin1(QCryptographicHash::hash(raw,QCryptographicHash::Sha256).toHex())}}};
    bytes=project::HistoryRetentionPackageCodec::encode(record);QVERIFY(!bytes.isEmpty());
    QVERIFY(project::HistoryRetentionPackageCodec::decode(bytes,project::ProjectPackageImportMode::BackupRestore,&restored));QCOMPARE(restored->payload,record.payload);
    record.payload["sampleSha256"]=QString(64,'0');QVERIFY(project::HistoryRetentionPackageCodec::encode(record).isEmpty());
    const history::RetentionTarget rawTarget{"eventInputs","project-1",{},"node-1","raw-stream"};history::RetentionTaskRecord rawHead{"rawHead",history::retentionTargetKey(rawTarget),rawTarget,1,{{"retainedFrom","1"},{"sourceNextSequence","1"},{"baselineSha256",""},{"lastTaskId",""},{"lastChunkId",""}}};QVERIFY(!project::RetentionTaskPackageCodec::encode(rawHead).isEmpty());project::RetentionCatalogProof tiny(32);QString budgetError;QVERIFY(!tiny.observe(rawHead,&budgetError));QCOMPARE(budgetError,QString("RETENTION_ARCHIVE_METADATA_BYTES_BUDGET"));rawHead.payload["retainedFrom"]="2";QVERIFY(project::RetentionTaskPackageCodec::encode(rawHead).isEmpty());history::RetentionTaskRecord policy{"policy",history::retentionTargetKey(rawTarget),rawTarget,2,{{"enabled",true},{"retentionDays",1},{"rowsPerSecond",1000}}};std::optional<history::RetentionTaskRecord> retainedPolicy;QVERIFY(project::RetentionTaskPackageCodec::decode(project::RetentionTaskPackageCodec::encode(policy),project::ProjectPackageImportMode::BackupRestore,&retainedPolicy));QVERIFY(!retainedPolicy->payload["enabled"].toBool());QVERIFY(project::RetentionTaskPackageCodec::decode(project::RetentionTaskPackageCodec::encode(policy),project::ProjectPackageImportMode::Clone,&retainedPolicy));QVERIFY(!retainedPolicy);QVERIFY(!history::validateRetentionTarget({"history","project-1","point-1","fake-node",{}}));

}
void EventHistoryPersistenceTest::realMySqlIdempotencyCheckpointsAndRestart() {
    const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if(!database.startsWith("powercommscada_event_history_") || qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)
        QSKIP("A disposable event-history MySQL database is required");
    MySqlProbeConfig db;db.host=QStringLiteral("127.0.0.1");db.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));db.databaseName=database;db.username=QStringLiteral("root");
    const auto migrations=loadMySqlMigrations();QVERIFY(migrations);
    MySqlMigrationOptions options;options.connection=db;options.connection.connectOptions="MYSQL_OPT_CONNECT_TIMEOUT=5;MYSQL_OPT_READ_TIMEOUT=60;MYSQL_OPT_WRITE_TIMEOUT=5";options.actor=QStringLiteral("event-history-test");options.backupConfirmed=true;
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
    QVERIFY(selected.value()[0].centerIngestedAt.has_value());
    const auto firstIngress=*selected.value()[0].centerIngestedAt;
    QVERIFY(firstIngress.seconds>from.seconds);
    QVERIFY(inbox.value()->persist({stream.projectId,stream.nodeId,stream.streamId,{eventObject(2)}}));
    const auto afterRetry=historyRepo->query(stream.projectId,u"point-1",from,through,10,cursor);
    QVERIFY(afterRetry && afterRetry.value()[0].centerIngestedAt);
    QCOMPARE(afterRetry.value()[0].centerIngestedAt->seconds,firstIngress.seconds);
    QCOMPARE(afterRetry.value()[0].centerIngestedAt->nanos,firstIngress.nanos);
    selected=historyRepo->query(u"other-project",u"point-1",from,through,10);QVERIFY(selected);QVERIFY(selected.value().isEmpty());
    // Both export sources keep one real read-only RR connection across pages.
    auto snapshotEvents=MySqlEventHistorySampleRepository::connect(db,{});QVERIFY(snapshotEvents);
    QVERIFY(snapshotEvents.value()->beginReadSnapshot());
    auto beforeEvents=snapshotEvents.value()->query(stream.projectId,u"point-1",from,through,1);QVERIFY(beforeEvents);QCOMPARE(beforeEvents.value().size(),1);
    QVERIFY(inbox.value()->persist({stream.projectId,stream.nodeId,stream.streamId,{eventObject(4)}}));
    QVERIFY(historyRepo->appendBatch({{stream,eventObject(4)}}));
    auto frozenEvents=snapshotEvents.value()->query(stream.projectId,u"point-1",from,through,10,cursor);QVERIFY(frozenEvents);
    QCOMPARE(frozenEvents.value().size(),2); // committed event 4 is outside the original RR snapshot
    QVERIFY(!snapshotEvents.value()->appendBatch({{stream,eventObject(5)}}));
    auto liveEvents=historyRepo->query(stream.projectId,u"point-1",from,through,10);QVERIFY(liveEvents);QCOMPARE(liveEvents.value().size(),4);
    auto raw=MySqlHistorySampleRepository::connect(db,{});QVERIFY(raw);
    history::HistorySample rawSample;
    rawSample.identity={stream.projectId,stream.nodeId,"instance-raw","revision-old","raw-stream"};
    rawSample.sessionEpoch=1;rawSample.sequence=1;
    rawSample.point.pointId="point-raw";rawSample.point.bindingId="binding-raw";rawSample.point.channelId="input";
    rawSample.point.sourceGeneration=1;rawSample.point.value=quint64{9007199254740993ULL};
    rawSample.point.quality.validity=realtime::Validity::Good;rawSample.point.quality.freshness=realtime::Freshness::Fresh;
    rawSample.point.receivedTime={1700000000,1};QVERIFY(raw.value()->appendBatch({rawSample}));
    auto rawSnapshot=MySqlHistorySampleRepository::connect(db,{});QVERIFY(rawSnapshot);QVERIFY(rawSnapshot.value()->beginReadSnapshot());
    auto firstRaw=rawSnapshot.value()->query(stream.projectId,u"point-raw",from,through,1);QVERIFY(firstRaw);QCOMPARE(firstRaw.value().size(),1);
    auto secondRaw=rawSample;secondRaw.sequence=2;secondRaw.point.receivedTime.nanos=2;QVERIFY(raw.value()->appendBatch({secondRaw}));
    history::HistorySampleCursor rawCursor{rawSample.point.receivedTime,rawSample.identity.nodeId,rawSample.identity.instanceId,rawSample.identity.streamId,rawSample.sessionEpoch,rawSample.sequence};
    auto frozenRaw=rawSnapshot.value()->query(stream.projectId,u"point-raw",from,through,10,rawCursor);QVERIFY(frozenRaw);QVERIFY(frozenRaw.value().isEmpty());
    QVERIFY(!rawSnapshot.value()->appendBatch({secondRaw}));
    auto liveRaw=raw.value()->query(stream.projectId,u"point-raw",from,through,10);QVERIFY(liveRaw);QCOMPARE(liveRaw.value().size(),2);
    // A real cleanup never treats absence of a consumer checkpoint as complete.
    auto producer=MySqlRetentionTaskRepository::connect(db,{});QVERIFY(producer);QVERIFY(producer.value()->producerBegin("history-fixture-clean-producer"));QVERIFY(producer.value()->producerAdvance(u"history-fixture-clean-producer",{QDateTime::currentSecsSinceEpoch(),0},true));
    auto retention=MySqlHistoryRetentionRepository::connect(db,{});QVERIFY(retention);
    const history::HistoryRetentionKey retentionKey{stream.projectId,"point-raw","history"};
    const history::HistoryRetentionAuthorizer authorized=[] {return history::HistoryRetentionAuthorization{"retention-admin",{},1,true};};
    auto state=retention.value()->inspect(retentionKey);QVERIFY(state);QVERIFY(!state.value()["enabled"].toBool());
    auto configured=retention.value()->configure(retentionKey,0,true,1,authorized);QVERIFY(configured);
    auto blocked=retention.value()->prepare(retentionKey,"cleanup-protected",1,authorized);QVERIFY(!blocked);QCOMPARE(blocked.error().diagnosticCode,QStringLiteral("HISTORY_RETENTION_PROTECTED"));
    auto remaining=consumer->loadPage(u"history-events-v1",stream,100);QVERIFY(remaining);
    QVERIFY(consumer->commit(remaining.value().checkpoint,5,QByteArrayLiteral("retention-finished")));
    // The alarm consumer advances only through its own guarded recovery transaction.
    // This fixture has no published old revision, so each retained input records a gap.
    auto alarmPage=consumer->loadPage(u"alarm-events-v1",stream,100);QVERIFY(alarmPage);
    auto recovered=alarm::AlarmEventRecovery::prepare(alarmPage.value(),[](QStringView,QStringView,QStringView){return persistence::DbResult<std::optional<QVector<alarm::AlarmRule>>>::success(std::nullopt);},{1700000001,0});QVERIFY(recovered);
    auto alarmConsumer=MySqlAlarmRecoveryRepository::connect(db,{});QVERIFY(alarmConsumer);
    const auto alarmCommitted=alarmConsumer.value()->commit(recovered.value());QVERIFY2(alarmCommitted,alarmCommitted?"":qPrintable(alarmCommitted.error().diagnosticCode));
    QVERIFY(retention.value()->pin("backup-pin",stream.projectId,"backup","backup-owner"));
    blocked=retention.value()->prepare(retentionKey,"cleanup-pin-protected",1,authorized);QVERIFY(!blocked);
    QVERIFY(!retention.value()->releasePin(u"backup-pin",u"wrong-owner"));QVERIFY(retention.value()->releasePin(u"backup-pin",u"backup-owner"));
    auto planned=retention.value()->prepare(retentionKey,"cleanup-first",1,authorized);QVERIFY(planned);
    auto inserted=secondRaw;inserted.sequence=3;inserted.point.receivedTime.nanos=3;QVERIFY(raw.value()->appendBatch({inserted}));
    auto changed=retention.value()->execute(stream.projectId,u"cleanup-first",authorized);QVERIFY(!changed);QCOMPARE(changed.error().diagnosticCode,QStringLiteral("HISTORY_RETENTION_CANDIDATES_CHANGED"));
    planned=retention.value()->prepare(retentionKey,"cleanup-second",1,authorized);QVERIFY(planned);
    int checks=0;const history::HistoryRetentionAuthorizer revoked=[&] {return history::HistoryRetentionAuthorization{"retention-admin",{},1,++checks==1};};
    auto refused=retention.value()->execute(stream.projectId,u"cleanup-second",revoked);QVERIFY(!refused);
    liveRaw=raw.value()->query(stream.projectId,u"point-raw",from,through,10);QVERIFY(liveRaw);QCOMPARE(liveRaw.value().size(),3);
    auto completed=retention.value()->execute(stream.projectId,u"cleanup-second",authorized);QVERIFY(completed);QCOMPARE(completed.value()["payload"].toObject()["deletedCount"].toString(),QStringLiteral("3"));
    auto repeated=retention.value()->execute(stream.projectId,u"cleanup-second",authorized);QVERIFY(repeated);QCOMPARE(repeated.value(),completed.value());
    auto persisted=retention.value()->operation(stream.projectId,u"cleanup-second");QVERIFY(persisted);QCOMPARE(persisted.value(),completed.value());
    liveRaw=raw.value()->query(stream.projectId,u"point-raw",from,through,10);QVERIFY(liveRaw);QVERIFY(liveRaw.value().isEmpty());
    auto old=raw.value()->appendBatch({rawSample});QVERIFY(!old);QCOMPARE(old.error().diagnosticCode,QStringLiteral("HISTORY_RETAINED_INPUT_GAP"));
    state=retention.value()->inspect(retentionKey);QVERIFY(state);QVERIFY(state.value()["retainedFrom"].isObject());QVERIFY(state.value()["baselinePresent"].toBool());
    // RR snapshot opened before cleanup still sees its own consistent old rows.
    frozenRaw=rawSnapshot.value()->query(stream.projectId,u"point-raw",from,through,10);QVERIFY(frozenRaw);QCOMPARE(frozenRaw.value().size(),1);
    // A calculation has its own persistent identity; history can cross a source change.
    auto mixedRaw=rawSample;mixedRaw.point.pointId="point-mixed";mixedRaw.sequence=10;QVERIFY(raw.value()->appendBatch({mixedRaw}));
    const QJsonObject calcQuality{{"validity","good"},{"freshness","fresh"},{"test",false},{"substituted",false},{"raw",QJsonValue::Null}};
    QJsonObject calculated{{"schemaVersion",1},{"sourceKind","calculated"},{"projectId",stream.projectId},{"configRevision","revision-old"},{"pointId","point-mixed"},{"definitionSha256",QString(64,'a')},{"executionId","calculation-execution"},{"sequence","1"},{"availability","current"},{"value",QJsonObject{{"kind","int64"},{"value","9223372036854775807"}}},{"quality",calcQuality},{"sourceTime",QJsonValue::Null},{"calculatedAt",QJsonObject{{"seconds","1700000000"},{"nanos",1}}},{"dependencies",QJsonArray{"point-raw"}},{"evidence",QJsonArray{}},{"errorCode",""}};
    history::HistorySample central;QVERIFY(history::HistorySampleCodec::fromCalculated(calculated,&central));QVERIFY(raw.value()->appendBatch({central}));QVERIFY(raw.value()->appendBatch({central}));
    auto conflict=calculated;conflict["definitionSha256"]=QString(64,'b');history::HistorySample conflicting;QVERIFY(history::HistorySampleCodec::fromCalculated(conflict,&conflicting));QVERIFY(!raw.value()->appendBatch({conflicting}));
    auto mixed=raw.value()->query(stream.projectId,u"point-mixed",from,through,10);QVERIFY(mixed);QCOMPARE(mixed.value().size(),2);QVERIFY(!mixed.value()[0].calculated);QVERIFY(mixed.value()[1].calculated);QVERIFY(mixed.value()[1].identity.nodeId.isEmpty());
    history::HistorySampleCursor mixedCursor{mixedRaw.point.receivedTime,mixedRaw.identity.nodeId,mixedRaw.identity.instanceId,mixedRaw.identity.streamId,mixedRaw.sessionEpoch,mixedRaw.sequence};
    auto afterAcquired=raw.value()->query(stream.projectId,u"point-mixed",from,through,10,mixedCursor);QVERIFY(afterAcquired);QCOMPARE(afterAcquired.value().size(),1);QVERIFY(afterAcquired.value()[0].calculated);
    auto calculatedSnapshot=MySqlHistorySampleRepository::connect(db,{});QVERIFY(calculatedSnapshot);QVERIFY(calculatedSnapshot.value()->beginReadSnapshot());QVERIFY(calculatedSnapshot.value()->query(stream.projectId,u"point-mixed",from,through,10));
    calculated["sequence"]="2";QVERIFY(history::HistorySampleCodec::fromCalculated(calculated,&central));QVERIFY(raw.value()->appendBatch({central}));
    history::HistorySampleCursor calculatedCursor{mixedRaw.point.receivedTime,{},{},{},0,1,"calculated","calculation-execution"};
    auto frozenCentral=calculatedSnapshot.value()->query(stream.projectId,u"point-mixed",from,through,10,calculatedCursor);QVERIFY(frozenCentral);QVERIFY(frozenCentral.value().isEmpty());
    auto liveCentral=raw.value()->query(stream.projectId,u"point-mixed",from,through,10,calculatedCursor);QVERIFY(liveCentral);QCOMPARE(liveCentral.value().size(),1);QCOMPARE(liveCentral.value()[0].sequence,quint64(2));
    const history::HistoryRetentionKey mixedKey{stream.projectId,"point-mixed","history"};QVERIFY(retention.value()->configure(mixedKey,0,true,1,authorized));
    auto mixedPlan=retention.value()->prepare(mixedKey,"cleanup-calculated",1,authorized);QVERIFY(mixedPlan);QCOMPARE(mixedPlan.value()["payload"].toObject()["candidateCount"].toString(),QStringLiteral("3"));
    auto mixedDone=retention.value()->execute(stream.projectId,u"cleanup-calculated",authorized);QVERIFY(mixedDone);QCOMPARE(mixedDone.value()["payload"].toObject()["deletedCount"].toString(),QStringLiteral("3"));
    auto afterCleanup=raw.value()->query(stream.projectId,u"point-mixed",from,through,10);QVERIFY(afterCleanup);QVERIFY(afterCleanup.value().isEmpty());QVERIFY(!raw.value()->appendBatch({central}));
    auto mixedState=retention.value()->inspect(mixedKey);QVERIFY(mixedState);QVERIFY(mixedState.value()["baselinePresent"].toBool());QCOMPARE(mixedState.value()["retainedRows"].toString(),QStringLiteral("0"));
    QVERIFY(!consumer->loadPage(u"other-consumer",stream,10));
    QVERIFY(!historyRepo->query(stream.projectId,u"point-1",through,from,10));
}
void EventHistoryPersistenceTest::realMySqlPersistentRawCleanupAndProducer(){
 const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");if(!database.startsWith("powercommscada_event_history_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)QSKIP("Disposable retention MySQL required");MySqlProbeConfig config;config.host="127.0.0.1";config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));config.databaseName=database;config.username="root";
 const auto name="retention-fixture-"+QUuid::createUuid().toString(QUuid::WithoutBraces);struct Connection{QString name;QSqlDatabase db;~Connection(){db.close();db={};QSqlDatabase::removeDatabase(name);}} fixture{name,QSqlDatabase::addDatabase("QMYSQL",name)};fixture.db.setHostName(config.host);fixture.db.setPort(config.port);fixture.db.setDatabaseName(database);QVERIFY(fixture.db.open("root",{}));QSqlQuery sql(fixture.db);
 const event::EventStreamId raw{stream.projectId,"node-retention","stream-retention"};auto inbox=MySqlEventInboxRepository::connect(config,{});auto consumers=MySqlEventConsumerRepository::connect(config,{});auto alarms=MySqlAlarmRecoveryRepository::connect(config,{});auto repo=MySqlRetentionTaskRepository::connect(config,{});QVERIFY(inbox);QVERIFY(consumers);QVERIFY(alarms);QVERIFY(repo);
 for(int first=1;first<=1002;first+=100){QJsonArray events;for(int n=first;n<=qMin(first+99,1002);++n)events.append(eventObject(n));QVERIFY(inbox.value()->persist({raw.projectId,raw.nodeId,raw.streamId,events}));}
 const auto shareRetentionGuard=[&] {
     if (!fixture.db.transaction()) return false;
     QSqlQuery guard(fixture.db);
     return guard.exec("SELECT row_version FROM history_retention_heads WHERE project_id='instance-retention-guard' "
                       "AND point_id='retention-guard' AND kind='guard' FOR SHARE") && guard.next();
 };
 // Missing guard bootstrap must take the original exclusive path. Ordinary
 // reads by both consumers must coexist with a concurrent shared append.
 QVERIFY(sql.exec("DELETE FROM history_retention_heads WHERE project_id='instance-retention-guard' "
                  "AND point_id='retention-guard' AND kind='guard'"));
 QVERIFY(consumers.value()->loadPage(u"history-events-v1",raw,1));
 QVERIFY(shareRetentionGuard());
 for (const auto id:{u"history-events-v1",u"alarm-events-v1"}) {
     const auto page=consumers.value()->loadPage(id,raw,1);
     QVERIFY2(page,page?"":qPrintable(page.error().diagnosticCode));
     QCOMPARE(page.value().events.size(),1);
     QCOMPARE(page.value().checkpoint.retainedFrom,quint64(1));
     QCOMPARE(page.value().checkpoint.rowVersion,quint64(0));
 }
 QVERIFY(fixture.db.rollback());
 for(const QString consumer:{QString("history-events-v1"),QString("alarm-events-v1")})for(;;){auto page=consumers.value()->loadPage(consumer,raw,100);QVERIFY(page);if(page.value().events.isEmpty())break;const auto next=page.value().events.last().toObject()["sequence"].toString().toULongLong()+1;if(consumer==u"history-events-v1"){const auto bytes=integration::forward_::eventHistoryCheckpoint();QVERIFY(consumers.value()->commit(page.value().checkpoint,next,bytes));}else{auto candidate=alarm::AlarmEventRecovery::prepare(page.value(),[](QStringView,QStringView,QStringView){return persistence::DbResult<std::optional<QVector<alarm::AlarmRule>>>::success(std::nullopt);},{1700000001,0});QVERIFY(candidate);auto committed=alarms.value()->commit(candidate.value());QVERIFY2(committed,committed?"":qPrintable(committed.error().diagnosticCode));}}
 sql.prepare("UPDATE event_inputs SET retention_received_at=UTC_TIMESTAMP(6)-INTERVAL 2 DAY WHERE project_id=? AND node_id=? AND stream_id=? AND sequence<1002");sql.addBindValue(raw.projectId);sql.addBindValue(raw.nodeId);sql.addBindValue(raw.streamId);QVERIFY(sql.exec());
 const history::RetentionTarget target{"eventInputs",raw.projectId,{},raw.nodeId,raw.streamId};const history::HistoryRetentionAuthorizer auth=[] {return history::HistoryRetentionAuthorization{"retention-admin","10000000-0000-4000-8000-000000000045",1,true};};auto inspected=repo.value()->inspect(target);QVERIFY(inspected);QVERIFY(!inspected.value()["policy"].toObject()["payload"].toObject()["enabled"].toBool());auto configured=repo.value()->configure(target,1,true,1,1000,auth,"raw-policy-command");QVERIFY2(configured,configured?"":qPrintable(configured.error().diagnosticCode));auto repeated=repo.value()->configure(target,1,true,1,1000,auth,"raw-policy-command");QVERIFY(repeated);QCOMPARE(repeated.value(),configured.value());QVERIFY(!repo.value()->configure(target,1,false,1,1000,auth,"raw-policy-command"));QVERIFY(repo.value()->command(raw.projectId,u"raw-policy-command"));
 auto task=repo.value()->create("raw-cleanup-task",target,2,auth);QVERIFY(task);task=repo.value()->transition(raw.projectId,u"raw-cleanup-task",u"start",1,auth,"raw-start-command");QVERIFY(task);const auto version=task.value()["record"].toObject()["rowVersion"].toString().toULongLong();task=repo.value()->prepareChunk(raw.projectId,u"raw-cleanup-task",version,auth);QVERIFY2(task,task?"":qPrintable(task.error().diagnosticCode));const auto chunk=task.value()["activeChunk"].toObject()["recordId"].toString();QCOMPARE(task.value()["activeChunk"].toObject()["payload"].toObject()["candidateCount"].toString(),QString("1000"));
 QVERIFY(repo.value()->pin("raw-read-pin",target,"recovery","read-owner","1","1001"));QVERIFY(!repo.value()->commitChunk(raw.projectId,u"raw-cleanup-task",chunk,auth));QVERIFY(repo.value()->releasePin(u"raw-read-pin",u"read-owner"));int checks=0;const history::HistoryRetentionAuthorizer revoked=[&]{return history::HistoryRetentionAuthorization{"retention-admin","10000000-0000-4000-8000-000000000045",1,++checks==1};};QVERIFY(!repo.value()->commitChunk(raw.projectId,u"raw-cleanup-task",chunk,revoked));QVERIFY(sql.exec("SELECT COUNT(*) FROM event_inputs WHERE node_id='node-retention'"));QVERIFY(sql.next());QCOMPARE(sql.value(0).toInt(),1002);sql.finish();
 task=repo.value()->commitChunk(raw.projectId,u"raw-cleanup-task",chunk,auth);QVERIFY2(task,task?"":qPrintable(task.error().diagnosticCode));repeated=repo.value()->commitChunk(raw.projectId,u"raw-cleanup-task",chunk,auth);QVERIFY(repeated);QCOMPARE(repeated.value(),task.value());auto tooFast=repo.value()->prepareChunk(raw.projectId,u"raw-cleanup-task",task.value()["record"].toObject()["rowVersion"].toString().toULongLong(),auth);QVERIFY(!tooFast);QCOMPARE(tooFast.error().diagnosticCode,QString("RETENTION_RATE_LIMIT"));auto gap=inbox.value()->read(raw.projectId,raw.nodeId,raw.streamId,0,10);QVERIFY(!gap);QCOMPARE(gap.error().diagnosticCode,QString("EVENT_RETAINED_INPUT_GAP"));QVERIFY(!inbox.value()->persist({raw.projectId,raw.nodeId,raw.streamId,{eventObject(1)}}));
 auto archivedRecovery=alarms.value()->query(raw.projectId,u"point-1",100,0);QVERIFY2(archivedRecovery,archivedRecovery?"":qPrintable(archivedRecovery.error().diagnosticCode));bool usedLeaf=false;for(const auto &r:archivedRecovery.value())if(r.record.stream.nodeId==raw.nodeId&&r.record.sequence<1001)usedLeaf=true;QVERIFY(usedLeaf);
 sql.prepare("SELECT record_bytes FROM history_retention_evidence WHERE target_key=? AND sequence=1");sql.addBindValue(history::retentionTargetKey(target));QVERIFY(sql.exec()&&sql.next());const auto originalLeaf=sql.value(0).toByteArray();history::RetentionTaskRecord corruptLeaf;QVERIFY(history::decodeRetentionTaskRecord(originalLeaf,&corruptLeaf));corruptLeaf.payload["recordSha256"]=QString(64,'0');sql.finish();sql.prepare("UPDATE history_retention_evidence SET record_bytes=? WHERE target_key=? AND sequence=1");sql.addBindValue(history::encodeRetentionTaskRecord(corruptLeaf));sql.addBindValue(history::retentionTargetKey(target));QVERIFY(sql.exec());QVERIFY(!alarms.value()->query(raw.projectId,u"point-1",100,0));sql.prepare("UPDATE history_retention_evidence SET record_bytes=? WHERE target_key=? AND sequence=1");sql.addBindValue(originalLeaf);sql.addBindValue(history::retentionTargetKey(target));QVERIFY(sql.exec());
 // Restore a missing consumer only from the persisted full checkpoint, never
 // from an invented empty reducer state or from a leaf commitment.
 QVERIFY(sql.exec("DELETE FROM event_consumer_checkpoints WHERE node_id='node-retention'"));
 // Repair must wait for the exclusive guard, release its earlier row locks,
 // and revalidate the baseline even if it was valid during the shared read.
 {
     QVERIFY(shareRetentionGuard());
     QSemaphore started;
     auto pendingRead=std::async(std::launch::async,[&] {
         auto reader=MySqlEventConsumerRepository::connect(config,{});
         started.release();
         if (!reader) return persistence::DbResult<event::EventConsumerPage>::failure(reader.error());
         return reader.value()->loadPage(u"history-events-v1",raw,100);
     });
     auto releaseGuard=qScopeGuard([&] { fixture.db.rollback(); });
     QVERIFY(started.tryAcquire(1,3000));
     QVERIFY(pendingRead.wait_for(std::chrono::milliseconds(150))==std::future_status::timeout);
     sql.prepare("UPDATE history_retention_raw_baselines SET row_version=row_version+1 WHERE target_key=?");
     sql.addBindValue(history::retentionTargetKey(target));
     QVERIFY(sql.exec());
     QCOMPARE(sql.numRowsAffected(),1);
     QVERIFY(fixture.db.commit());
     releaseGuard.dismiss();
     const auto rejected=pendingRead.get();
     QVERIFY(!rejected);
     QCOMPARE(rejected.error().diagnosticCode,QStringLiteral("RETENTION_RAW_BASELINE_INVALID"));
     QVERIFY(sql.exec("SELECT COUNT(*) FROM event_consumer_checkpoints WHERE node_id='node-retention'"));
     QVERIFY(sql.next());
     QCOMPARE(sql.value(0).toInt(),0);
     sql.finish();
     sql.prepare("UPDATE history_retention_raw_baselines SET row_version=row_version-1 WHERE target_key=?");
     sql.addBindValue(history::retentionTargetKey(target));
     QVERIFY(sql.exec());
     QCOMPARE(sql.numRowsAffected(),1);
 }
 for(const QString consumer:{QString("history-events-v1"),QString("alarm-events-v1")}){auto page=consumers.value()->loadPage(consumer,raw,100);QVERIFY2(page,page?"":qPrintable(page.error().diagnosticCode));QCOMPARE(page.value().checkpoint.retainedFrom,quint64(1001));QCOMPARE(page.value().checkpoint.nextSequence,quint64(1003));QVERIFY(page.value().events.isEmpty());QVERIFY(!page.value().checkpoint.stateBytes.isEmpty());}
 QTest::qWait(1100);task=repo.value()->task(raw.projectId,u"raw-cleanup-task");QVERIFY(task);task=repo.value()->prepareChunk(raw.projectId,u"raw-cleanup-task",task.value()["record"].toObject()["rowVersion"].toString().toULongLong(),auth);QVERIFY(task);const auto second=task.value()["activeChunk"].toObject()["recordId"].toString();QCOMPARE(task.value()["activeChunk"].toObject()["payload"].toObject()["candidateCount"].toString(),QString("1"));task=repo.value()->commitChunk(raw.projectId,u"raw-cleanup-task",second,auth);QVERIFY(task);QCOMPARE(task.value()["record"].toObject()["payload"].toObject()["committedRows"].toString(),QString("1001"));
 project::RetentionCatalogProof proof;for(const QString table:{QString("history_retention_raw_heads"),QString("history_retention_raw_baselines"),QString("history_retention_chunks"),QString("history_retention_evidence")}){QVERIFY(sql.exec("SELECT record_bytes FROM "+table+(table.endsWith("evidence")?" ORDER BY target_key,sequence":"")));while(sql.next()){history::RetentionTaskRecord r;QVERIFY(history::decodeRetentionTaskRecord(sql.value(0).toByteArray(),&r));QString error;QVERIFY2(proof.observe(r,&error),qPrintable(error));const auto bytes=project::RetentionTaskPackageCodec::encode(r);std::optional<history::RetentionTaskRecord> restored;QVERIFY(project::RetentionTaskPackageCodec::decode(bytes,project::ProjectPackageImportMode::BackupRestore,&restored));QVERIFY(restored);QVERIFY(project::RetentionTaskPackageCodec::decode(bytes,project::ProjectPackageImportMode::Clone,&restored));QVERIFY(!restored);}}QString proofError;QVERIFY2(proof.close(&proofError),qPrintable(proofError));QCOMPARE(proof.retainedFrom(target),quint64(1002));
 // Cancellation releases only the uncommitted frozen chunk; it cannot undo a
 // committed deletion or create a fresh prefix under the same command ID.
 const history::HistoryRetentionAuthorizer cancelAdmin=[]{return history::HistoryRetentionAuthorization{"other-project-admin","10000000-0000-4000-8000-000000000046",2,true};};const auto cancelVersion=task.value()["record"].toObject()["rowVersion"].toString().toULongLong();auto deniedResume=repo.value()->transition(raw.projectId,u"raw-cleanup-task",u"resume",cancelVersion,cancelAdmin,"raw-other-resume-command");QVERIFY(!deniedResume);QCOMPARE(deniedResume.error().diagnosticCode,QString("RETENTION_OWNER_MISMATCH"));QVERIFY(!repo.value()->transition(u"another-project",u"raw-cleanup-task",u"cancel",cancelVersion,cancelAdmin,"raw-other-project-cancel"));
 task=repo.value()->transition(raw.projectId,u"raw-cleanup-task",u"cancel",cancelVersion,cancelAdmin,"raw-cancel-command");QVERIFY(task);QCOMPARE(task.value()["record"].toObject()["payload"].toObject()["state"].toString(),QString("cancelled"));QCOMPARE(task.value()["record"].toObject()["payload"].toObject()["actorId"].toString(),QString("retention-admin"));auto cancelReceipt=repo.value()->command(raw.projectId,u"raw-cancel-command");QVERIFY(cancelReceipt);QCOMPARE(cancelReceipt.value()["payload"].toObject()["actorId"].toString(),QString("other-project-admin"));QVERIFY(sql.exec("SELECT actor_id FROM iam_administration_audit WHERE command_id='raw-cancel-command'"));QVERIFY(sql.next());QCOMPARE(sql.value(0).toString(),QString("other-project-admin"));sql.finish();QVERIFY(!repo.value()->prepareChunk(raw.projectId,u"raw-cleanup-task",999,auth));
 QVERIFY(repo.value()->producerBegin("new-durable-run"));const auto acceptedSeconds=QDateTime::currentSecsSinceEpoch()+2;const QJsonObject calculated{{"schemaVersion",1},{"sourceKind","calculated"},{"projectId",raw.projectId},{"configRevision","revision-old"},{"pointId","point-durable"},{"definitionSha256",QString(64,'a')},{"executionId","durable-execution"},{"sequence","1"},{"availability","current"},{"value",QJsonObject{{"kind","int64"},{"value","9007199254740993"}}},{"quality",QJsonObject{{"validity","good"},{"freshness","fresh"},{"test",false},{"substituted",false},{"raw",QJsonValue::Null}}},{"sourceTime",QJsonValue::Null},{"calculatedAt",QJsonObject{{"seconds",QString::number(acceptedSeconds)},{"nanos",17}}},{"dependencies",QJsonArray{"input"}},{"evidence",QJsonArray{}},{"errorCode",""}};auto enqueued=repo.value()->producerEnqueue(u"new-durable-run",calculated);QVERIFY2(enqueued,enqueued?"":qPrintable(enqueued.error().diagnosticCode));auto duplicated=repo.value()->producerEnqueue(u"new-durable-run",calculated);QVERIFY(duplicated);QCOMPARE(duplicated.value(),enqueued.value());auto changed=calculated;changed["sequence"]="1";changed["errorCode"]="changed";QVERIFY(!repo.value()->producerEnqueue(u"new-durable-run",changed));auto reopened=MySqlRetentionTaskRepository::connect(config,{});QVERIFY(reopened);auto pending=reopened.value()->producerPending();QVERIFY(pending);QCOMPARE(pending.value().size(),1);QCOMPARE(pending.value().first()["payload"].toObject()["sample"].toObject(),calculated);auto projects=MySqlProjectRepository::connect(config,{});QVERIFY(projects);project::Project colonProject;colonProject.projectId=raw.projectId+":sub";colonProject.name="colon identity fixture";colonProject.status=project::ProjectStatus::PendingActivation;QVERIFY(projects.value()->create(colonProject));auto left=calculated,right=calculated;left["projectId"]=colonProject.projectId;right["executionId"]="sub:"+calculated["executionId"].toString();auto leftInput=reopened.value()->producerEnqueue(u"new-durable-run",left);auto rightInput=reopened.value()->producerEnqueue(u"new-durable-run",right);QVERIFY(leftInput);QVERIFY(rightInput);QVERIFY(leftInput.value()["recordId"]!=rightInput.value()["recordId"]);QVERIFY(!reopened.value()->producerAdvance(u"new-durable-run",{acceptedSeconds+1,0},true));QVERIFY(reopened.value()->producerRetire(u"new-durable-run",enqueued.value()["recordId"].toString(),u"filtered"));QVERIFY(reopened.value()->producerRetire(u"new-durable-run",leftInput.value()["recordId"].toString(),u"filtered"));QVERIFY(reopened.value()->producerRetire(u"new-durable-run",rightInput.value()["recordId"].toString(),u"filtered"));QVERIFY(reopened.value()->producerRetire(u"new-durable-run",rightInput.value()["recordId"].toString(),u"filtered"));QVERIFY(!reopened.value()->producerRetire(u"new-durable-run",rightInput.value()["recordId"].toString(),u"committed"));auto retiredDuplicate=reopened.value()->producerEnqueue(u"new-durable-run",right);QVERIFY(retiredDuplicate);QVERIFY(retiredDuplicate.value()["payload"].toObject()["sample"].isNull());QVERIFY(retiredDuplicate.value()["payload"].toObject()["sampleIdentity"].isObject());QVERIFY(sql.exec("SELECT record_bytes FROM history_retention_producer_inputs WHERE input_state<>'pending'"));while(sql.next()){history::RetentionTaskRecord receipt;QVERIFY(history::decodeRetentionTaskRecord(sql.value(0).toByteArray(),&receipt));QVERIFY(receipt.payload["sample"].isNull());QVERIFY(!project::RetentionTaskPackageCodec::encode(receipt).isEmpty());}sql.finish();
 // Compatibility fixture: the original schema45 implementation retained the
 // full sample after retirement. The admission barrier must safely GC that
 // legal old representation as well as new compact receipts.
 history::RetentionTaskRecord legacyReceipt;QVERIFY(history::decodeRetentionTaskRecord(QJsonDocument(retiredDuplicate.value()).toJson(QJsonDocument::Compact),&legacyReceipt));legacyReceipt.payload.remove("sampleIdentity");legacyReceipt.payload.remove("calculatedAt");legacyReceipt.payload["sample"]=right;const auto legacyBytes=history::encodeRetentionTaskRecord(legacyReceipt);QVERIFY(!legacyBytes.isEmpty());sql.prepare("UPDATE history_retention_producer_inputs SET record_bytes=? WHERE input_id=?");sql.addBindValue(legacyBytes);sql.addBindValue(legacyReceipt.recordId);QVERIFY(sql.exec());QCOMPARE(sql.numRowsAffected(),qint64(1));
 QVERIFY(reopened.value()->producerBarrier(u"new-durable-run",{acceptedSeconds+1,0}));QVERIFY(sql.exec("SELECT COUNT(*) FROM history_retention_producer_inputs WHERE input_state<>'pending'"));QVERIFY(sql.next());QCOMPARE(sql.value(0).toInt(),0);sql.finish();auto expiredReceipt=reopened.value()->producerRetire(u"new-durable-run",rightInput.value()["recordId"].toString(),u"filtered");QVERIFY(!expiredReceipt);QCOMPARE(expiredReceipt.error().diagnosticCode,QString("RETENTION_PRODUCER_RECEIPT_EXPIRED"));auto cannotReappear=reopened.value()->producerEnqueue(u"new-durable-run",right);QVERIFY(!cannotReappear);QCOMPARE(cannotReappear.error().diagnosticCode,QString("CALCULATED_PRODUCER_TIME_BEFORE_WATERMARK"));
 // A complete 32-sample batch preserves intermediate values and quality,
 // and replay verifies all original identities before changing any counters.
 QVector<QJsonObject> samples;QVector<history::HistorySample> historySamples;
 for(int i=0;i<32;++i){auto sample=calculated;sample["sequence"]=QString::number(i+2);
     sample["calculatedAt"]=QJsonObject{{"seconds",QString::number(acceptedSeconds+2)},{"nanos",17}};
     sample["value"]=QJsonObject{{"kind","int64"},{"value",QString::number(i%2)}};
     if(i==15){auto quality=sample["quality"].toObject();quality["validity"]="bad";sample["quality"]=quality;}
     samples.append(sample);history::HistorySample decoded;QVERIFY(history::HistorySampleCodec::fromCalculated(sample,&decoded));historySamples.append(decoded);
 }
 auto repeatedInput=samples;repeatedInput.append(samples.first());
 const auto duplicateBatch=reopened.value()->producerEnqueueBatch(u"new-durable-run",repeatedInput);
 QVERIFY(!duplicateBatch);QCOMPARE(duplicateBatch.error().diagnosticCode,QString("RETENTION_PRODUCER_BATCH_DUPLICATE"));
 // This instance is isolated. Count client statements across connections to
 // catch a return to one lookup or write per input in a full 32-record batch.
 const auto questions=[&]()->qint64{
     QSqlQuery count(fixture.db);
     if(!count.exec("SHOW GLOBAL STATUS LIKE 'Questions'")||!count.next())return -1;
     return count.value(1).toLongLong();
 };
 const auto holdSharedGuard=[&]{
     if(!fixture.db.transaction())return false;
     QSqlQuery guard(fixture.db);
     return guard.exec("SELECT row_version FROM history_retention_heads WHERE project_id='instance-retention-guard' "
         "AND point_id='retention-guard' AND kind='guard' FOR SHARE")&&guard.next();
 };
 QVERIFY(holdSharedGuard());
 const auto beforeEnqueue=questions();QVERIFY(beforeEnqueue>0);
 MySqlRetentionTaskRepository::ProducerAdmission admission;
 const auto batch=reopened.value()->producerEnqueueBatch(u"new-durable-run",samples,&admission);QVERIFY(batch);QCOMPARE(batch.value().size(),32);
 QVERIFY(admission.entirePendingBatch);QCOMPARE(admission.pendingCount,quint64(32));QVERIFY(admission.pendingBytes>0);
 const auto enqueueStatements=questions()-beforeEnqueue;
 QVERIFY2(enqueueStatements>0&&enqueueStatements<=12,qPrintable(QString::number(enqueueStatements)));
 QVERIFY(fixture.db.rollback());
 const auto repeatedBatch=reopened.value()->producerEnqueueBatch(u"new-durable-run",samples,&admission);QVERIFY(repeatedBatch);QCOMPARE(repeatedBatch.value(),batch.value());
 QVERIFY(admission.entirePendingBatch);
 QVERIFY(reopened.value()->producerEnqueueBatch(u"new-durable-run",samples.mid(1),&admission));
 QVERIFY(!admission.entirePendingBatch);QCOMPARE(admission.pendingCount,quint64(32));
 QVERIFY(!reopened.value()->producerEnqueueBatch(u"new-durable-run",{samples[1],samples[0]},&admission));
 QVERIFY(!admission.entirePendingBatch);QCOMPARE(admission.pendingCount,quint64(0));
 auto head=reopened.value()->producerState(u"new-durable-run");QVERIFY(head);QCOMPARE(head.value()["payload"].toObject()["pendingCount"].toString(),QString("32"));
 const auto beforeConflict=head.value();auto extra=samples.first();extra["sequence"]="34";
 auto conflict=samples.last();conflict["value"]=QJsonObject{{"kind","int64"},{"value","100"}};
 const auto conflictingBatch=reopened.value()->producerEnqueueBatch(u"new-durable-run",{extra,conflict});QVERIFY(!conflictingBatch);
 QCOMPARE(conflictingBatch.error().diagnosticCode,QString("RETENTION_PRODUCER_IDEMPOTENCY_CONFLICT"));
 head=reopened.value()->producerState(u"new-durable-run");QVERIFY(head);QCOMPARE(head.value(),beforeConflict);
 pending=reopened.value()->producerPending(32);QVERIFY(pending);QCOMPARE(pending.value().size(),32);
 for(int i=0;i<32;++i)QCOMPARE(pending.value()[i]["payload"].toObject()["sample"].toObject(),samples[i]);
 auto batchHistory=MySqlHistorySampleRepository::connect(config,{});QVERIFY(batchHistory);
 QVERIFY(batchHistory.value()->appendBatch(historySamples));QVERIFY(batchHistory.value()->appendBatch(historySamples));
 QVector<MySqlRetentionTaskRepository::ProducerRetirement> retirements;
 for(const auto &record:batch.value())retirements.append({record["recordId"].toString(),"committed",{}});
 QVERIFY(!reopened.value()->producerRetireBatch(u"new-durable-run",{retirements[1],retirements[0]}));
 const auto partial=reopened.value()->producerRetireAndAdvanceIfDrained(u"new-durable-run",retirements.mid(0,16),{acceptedSeconds+1,0});
 QVERIFY(partial);QVERIFY(!partial.value());
 QVERIFY(reopened.value()->producerEnqueueBatch(u"new-durable-run",samples,&admission));
 QVERIFY(!admission.entirePendingBatch);QCOMPARE(admission.pendingCount,quint64(16));
 // A previously committed prefix followed by pending suffix is still exactly
 // one FIFO replay, and neither counters nor receipts are advanced twice.
 QVERIFY(reopened.value()->producerRetireBatch(u"new-durable-run",retirements));
 QVERIFY(reopened.value()->producerRetireBatch(u"new-durable-run",retirements));
 auto changedRetirement=retirements;changedRetirement[15].disposition="filtered";
 QVERIFY(!reopened.value()->producerRetireBatch(u"new-durable-run",changedRetirement));
 head=reopened.value()->producerState(u"new-durable-run");QVERIFY(head);QCOMPARE(head.value()["payload"].toObject()["pendingCount"].toString(),QString("0"));
 QCOMPARE(head.value()["payload"].toObject()["pendingBytes"].toString(),QString("0"));
 // Controlled valid producer counters exercise each unchanged budget and
 // whole-transaction rollback without writing thousands of unrelated fixtures.
 QVERIFY(sql.exec("SELECT record_bytes FROM history_retention_producers WHERE producer_id='calculated-history'"));QVERIFY(sql.next());
 const auto originalProducer=sql.value(0).toByteArray();sql.finish();history::RetentionTaskRecord capacityHead;
 QVERIFY(history::decodeRetentionTaskRecord(originalProducer,&capacityHead));
 const auto replaceHead=[&](const QByteArray &bytes){sql.prepare("UPDATE history_retention_producers SET record_bytes=? WHERE producer_id='calculated-history'");sql.addBindValue(bytes);const bool ok=sql.exec();sql.finish();return ok;};
 auto restoreCapacityHead=qScopeGuard([&]{replaceHead(originalProducer);});
 extra["calculatedAt"]=QJsonObject{{"seconds",QString::number(acceptedSeconds+3)},{"nanos",17}};
 auto extraSecond=extra;extraSecond["sequence"]="35";
 for(bool byteBudget:{false,true}){
  auto full=capacityHead;
  if(byteBudget)full.payload["pendingBytes"]=QString::number(history::RetentionTaskBudget::ProducerPendingBytes-1);
  else {full.payload["pendingCount"]=QString::number(history::RetentionTaskBudget::ProducerPendingRecords-1);
   full.payload["nextSequence"]=QString::number(full.payload["retiredThrough"].toString().toULongLong()+history::RetentionTaskBudget::ProducerPendingRecords);}
  const auto bytes=history::encodeRetentionTaskRecord(full);QVERIFY(!bytes.isEmpty());QVERIFY(replaceHead(bytes));
  const auto exhausted=reopened.value()->producerBarrierAndEnqueueBatch(u"new-durable-run",{acceptedSeconds+3,0},{extra,extraSecond});QVERIFY(!exhausted);
  QCOMPARE(exhausted.error().diagnosticCode,QString("RETENTION_PRODUCER_INBOX_BUDGET"));QVERIFY(exhausted.error().retryable);
  const auto unchanged=reopened.value()->producerState(u"new-durable-run");QVERIFY(unchanged);
  QCOMPARE(QJsonDocument(unchanged.value()).toJson(QJsonDocument::Compact),bytes);
  const auto absent=reopened.value()->producerPending(32);QVERIFY(absent);QVERIFY(absent.value().isEmpty());
  QVERIFY(sql.exec("SELECT COUNT(*) FROM history_retention_producer_inputs WHERE input_state<>'pending'"));QVERIFY(sql.next());QCOMPARE(sql.value(0).toInt(),32);sql.finish();
  QVERIFY(replaceHead(originalProducer));
 }
 restoreCapacityHead.dismiss();
 auto stored=batchHistory.value()->query(raw.projectId,u"point-durable",{acceptedSeconds+2,0},{acceptedSeconds+3,0},100);QVERIFY(stored);QCOMPARE(stored.value().size(),32);
 for(int i=0;i<32;++i){QCOMPARE(stored.value()[i].sequence,quint64(i+2));QCOMPARE(*stored.value()[i].calculated,samples[i]);}
 // Failure in the last member rolls back earlier inserts, receipt expiry,
 // and the admission floor as one transaction.
 const auto combinedBefore=reopened.value()->producerState(u"new-durable-run");QVERIFY(combinedBefore);
 const QJsonValue protection=combinedBefore.value()["payload"].toObject()["protectedFrom"];
 QVector<QJsonObject> combinedSamples;
 for(int i=0;i<32;++i){auto sample=samples[i];sample["sequence"]=QString::number(100+i);
  sample["calculatedAt"]=QJsonObject{{"seconds",QString::number(acceptedSeconds+3)},{"nanos",17}};combinedSamples.append(sample);}
 auto badLast=combinedSamples;badLast.last()=samples.last();
 const auto failedCombined=reopened.value()->producerBarrierAndEnqueueBatch(u"new-durable-run",{acceptedSeconds+3,0},badLast);
 QVERIFY(!failedCombined);QCOMPARE(failedCombined.error().diagnosticCode,QString("CALCULATED_PRODUCER_TIME_BEFORE_WATERMARK"));
 const auto rolledBack=reopened.value()->producerState(u"new-durable-run");QVERIFY(rolledBack);QCOMPARE(rolledBack.value(),combinedBefore.value());
 QVERIFY(sql.exec("SELECT COUNT(*) FROM history_retention_producer_inputs WHERE input_state<>'pending'"));QVERIFY(sql.next());QCOMPARE(sql.value(0).toInt(),32);sql.finish();
 const auto noPartial=reopened.value()->producerPending(32);QVERIFY(noPartial);QVERIFY(noPartial.value().isEmpty());
 const auto combined=reopened.value()->producerBarrierAndEnqueueBatch(u"new-durable-run",{acceptedSeconds+2,0},combinedSamples);QVERIFY(combined);QCOMPARE(combined.value().size(),32);
 // A wholly repeated pending batch still commits a new floor and expires
 // older receipts. It retains every original input sequence and typed byte.
 const auto replayedCombined=reopened.value()->producerBarrierAndEnqueueBatch(u"new-durable-run",{acceptedSeconds+3,0},combinedSamples);
 QVERIFY(replayedCombined);QCOMPARE(replayedCombined.value(),combined.value());
 QVERIFY(sql.exec("SELECT COUNT(*) FROM history_retention_producer_inputs WHERE input_state<>'pending'"));QVERIFY(sql.next());QCOMPARE(sql.value(0).toInt(),0);sql.finish();
 const auto afterCombined=reopened.value()->producerState(u"new-durable-run");QVERIFY(afterCombined);
 QCOMPARE(afterCombined.value()["payload"].toObject()["minimumAcceptedAt"],QJsonValue(QJsonObject{{"seconds",QString::number(acceptedSeconds+3)},{"nanos",0}}));
 QCOMPARE(afterCombined.value()["payload"].toObject()["protectedFrom"],protection);
 QCOMPARE(afterCombined.value()["payload"].toObject()["pendingCount"],QJsonValue("32"));
 const auto sameRun=reopened.value()->producerBegin("new-durable-run");QVERIFY(sameRun);QCOMPARE(sameRun.value(),afterCombined.value());
 auto altered=combinedSamples;altered[15]["value"]=QJsonObject{{"kind","int64"},{"value","42"}};
 QVERIFY(!reopened.value()->producerBarrierAndEnqueueBatch(u"new-durable-run",{acceptedSeconds+3,0},altered));
 QVERIFY(!reopened.value()->producerBarrierAndEnqueueBatch(u"other-run",{acceptedSeconds+3,0},combinedSamples));
 QVERIFY(!reopened.value()->producerAdvance(u"new-durable-run",{acceptedSeconds+4,0},true));
 const auto busyAdvance=reopened.value()->producerAdvanceIfIdle(u"new-durable-run",{acceptedSeconds+4,0});
 QVERIFY(busyAdvance);QVERIFY(!busyAdvance.value());
 const auto stillPending=reopened.value()->producerState(u"new-durable-run");
 QVERIFY(stillPending);QCOMPARE(stillPending.value(),afterCombined.value());
 QVector<MySqlRetentionTaskRepository::ProducerRetirement> combinedRetirements;
 for(const auto &record:combined.value())combinedRetirements.append({record["recordId"].toString(),"filtered",{}});
 QVERIFY(holdSharedGuard());
 const auto beforeRetire=questions();QVERIFY(beforeRetire>0);
 const auto retiredAndAdvanced=reopened.value()->producerRetireAndAdvanceIfDrained(
     u"new-durable-run",combinedRetirements,{acceptedSeconds+3,0});
 QVERIFY(retiredAndAdvanced);QVERIFY(retiredAndAdvanced.value());
 const auto retireStatements=questions()-beforeRetire;
 QVERIFY2(retireStatements>0&&retireStatements<=12,qPrintable(QString::number(retireStatements)));
 const auto afterRetirement=reopened.value()->producerState(u"new-durable-run");QVERIFY(afterRetirement);
 QCOMPARE(afterRetirement.value()["rowVersion"].toString().toULongLong(),afterCombined.value()["rowVersion"].toString().toULongLong()+1);
 QCOMPARE(afterRetirement.value()["payload"].toObject()["protectedFrom"],afterCombined.value()["payload"].toObject()["minimumAcceptedAt"]);
 const auto replayedRetirement=reopened.value()->producerRetireAndAdvanceIfDrained(
     u"new-durable-run",combinedRetirements,{acceptedSeconds+4,0});
 QVERIFY(replayedRetirement);QVERIFY(!replayedRetirement.value());
 const auto unchangedRetirement=reopened.value()->producerState(u"new-durable-run");QVERIFY(unchangedRetirement);
 QCOMPARE(unchangedRetirement.value(),afterRetirement.value());
 // Keep a shared guard on a separate connection for both ordinary and idle
 // advancement. The latter must update both floors in one head version.
 QVERIFY(reopened.value()->producerAdvance(u"new-durable-run",{acceptedSeconds+3,0}));
 const auto beforeIdle=reopened.value()->producerState(u"new-durable-run");QVERIFY(beforeIdle);
 QVERIFY(!reopened.value()->producerAdvanceIfIdle(u"other-run",{acceptedSeconds+4,0}));
 QVERIFY(!reopened.value()->producerAdvanceIfIdle(u"new-durable-run",{acceptedSeconds+2,0}));
 const auto unchangedIdle=reopened.value()->producerState(u"new-durable-run");QVERIFY(unchangedIdle);
 QCOMPARE(unchangedIdle.value(),beforeIdle.value());
 const auto idleAdvance=reopened.value()->producerAdvanceIfIdle(u"new-durable-run",{acceptedSeconds+4,0});
 QVERIFY(idleAdvance);QVERIFY(idleAdvance.value());
 const auto afterIdle=reopened.value()->producerState(u"new-durable-run");QVERIFY(afterIdle);
 QCOMPARE(afterIdle.value()["rowVersion"].toString().toULongLong(),beforeIdle.value()["rowVersion"].toString().toULongLong()+1);
 const auto idlePayload=afterIdle.value()["payload"].toObject();
 QCOMPARE(idlePayload["protectedFrom"],idlePayload["minimumAcceptedAt"]);
 QCOMPARE(idlePayload["minimumAcceptedAt"].toObject()["seconds"].toString(),QString::number(acceptedSeconds+4));
 QVERIFY(fixture.db.rollback());
 QVERIFY(sql.exec("SELECT COUNT(*) FROM history_retention_producer_inputs WHERE producer_id='calculated-history'"));
 QVERIFY(sql.next());QCOMPARE(sql.value(0).toInt(),0);sql.finish();
 QVERIFY(reopened.value()->producerBarrier(u"new-durable-run",{acceptedSeconds+4,0}));
 QVERIFY(!reopened.value()->producerEnqueueBatch(u"new-durable-run",samples));
 // A burst spans four SQL pages. A fault on its very last row must leave
 // neither the first three pages nor an advanced admission floor behind.
 {
     using Producer=MySqlRetentionTaskRepository;
     static_assert(Producer::MaximumProducerAdmission==128&&Producer::MaximumProducerBatch==32);
     auto &writer=*reopened.value();
     constexpr auto run=u"new-durable-run";
     QVector<QJsonObject> burst;
     for(int i=0;i<129;++i){
         auto input=samples.at(i%32);
         input["sequence"]=QString::number(500+i);
         input["calculatedAt"]=QJsonObject{{"seconds",QString::number(acceptedSeconds+4)},{"nanos",17}};
         burst.append(input);
     }
     const auto before=writer.producerState(run);
     QVERIFY(before);
     const auto sequence=before.value()["payload"].toObject()["nextSequence"].toString().toULongLong();
     const auto oversized=writer.producerEnqueueBatch(run,burst);
     QVERIFY(!oversized);
     QCOMPARE(oversized.error().diagnosticCode,QStringLiteral("RETENTION_PRODUCER_BATCH_INVALID"));
     burst.removeLast();
     QVERIFY(sql.exec(QStringLiteral("CREATE TRIGGER reject_inbox_tail BEFORE INSERT ON history_retention_producer_inputs "
         "FOR EACH ROW BEGIN IF NEW.producer_sequence=%1 THEN SIGNAL SQLSTATE '45000' "
         "SET MESSAGE_TEXT='injected final admission page failure'; END IF; END").arg(sequence+127)));
     Producer::ProducerAdmission proof{1,1,true};
     const auto failed=writer.producerBarrierAndEnqueueBatch(run,{acceptedSeconds+4,17},burst,&proof);
     QVERIFY(sql.exec("DROP TRIGGER reject_inbox_tail"));
     QVERIFY(!failed);
     QCOMPARE(failed.error().diagnosticCode,QStringLiteral("RETENTION_RECORD_WRITE_FAILED"));
     QVERIFY(!proof.pendingCount&&!proof.pendingBytes&&!proof.entirePendingBatch);
     const auto untouched=writer.producerState(run);
     QVERIFY(untouched);
     QCOMPARE(untouched.value(),before.value());
     const auto empty=writer.producerPending(128);
     QVERIFY(empty&&empty.value().isEmpty());

     // Two earlier instants are interleaved with retained receipts. Their
     // input IDs, not their sequence position, determine partial expiry.
     for(int index:{2,20})
         burst[index]["calculatedAt"]=QJsonObject{{"seconds",QString::number(acceptedSeconds+4)},{"nanos",16}};
     const auto saved=writer.producerBarrierAndEnqueueBatch(run,{acceptedSeconds+4,0},burst,&proof);
     QVERIFY2(saved,saved?"":qPrintable(saved.error().diagnosticCode));
     QCOMPARE(saved.value().size(),128);
     QVERIFY(proof.entirePendingBatch&&proof.pendingBytes>0);
     QCOMPARE(proof.pendingCount,quint64(128));
     const auto savedHead=writer.producerState(run);
     QVERIFY(savedHead);
     QCOMPARE(savedHead.value()["rowVersion"].toString().toULongLong(),
              before.value()["rowVersion"].toString().toULongLong()+1);
     const auto retry=writer.producerEnqueueBatch(run,burst,&proof);
     QVERIFY(retry&&proof.entirePendingBatch);
     QCOMPARE(retry.value(),saved.value());
     auto tampered=burst;
     tampered.last()["value"]=QJsonObject{{"kind","int64"},{"value","99"}};
     const auto rejected=writer.producerEnqueueBatch(run,tampered);
     QVERIFY(!rejected);
     QCOMPARE(rejected.error().diagnosticCode,QStringLiteral("RETENTION_PRODUCER_IDEMPOTENCY_CONFLICT"));
     const auto sameHead=writer.producerState(run);
     QVERIFY(sameHead);
     QCOMPARE(sameHead.value(),savedHead.value());

     QVector<Producer::ProducerRetirement> dispositions;
     for(int i=0;i<128;++i){
         const auto row=saved.value().at(i);
         const auto payload=row["payload"].toObject();
         QCOMPARE(payload["sequence"].toString().toULongLong(),sequence+quint64(i));
         QCOMPARE(payload["sample"].toObject(),burst.at(i));
         dispositions.append({row["recordId"].toString(),"filtered",{}});
     }
     const auto tooMany=writer.producerRetireBatch(run,dispositions.mid(0,33));
     QVERIFY(!tooMany);
     QCOMPARE(tooMany.error().diagnosticCode,QStringLiteral("RETENTION_PRODUCER_BATCH_INVALID"));
     for(int first=0;first<128;first+=32){
         const auto page=writer.producerPending(32);
         QVERIFY(page);
         QCOMPARE(page.value(),saved.value().mid(first,32));
         QVERIFY(writer.producerRetireBatch(run,dispositions.mid(first,32)));
         if(!first){
             const auto mixed=writer.producerEnqueueBatch(run,burst,&proof);
             QVERIFY(mixed&&!proof.entirePendingBatch);
             QCOMPARE(proof.pendingCount,quint64(96));
             QCOMPARE(mixed.value().at(31)["payload"].toObject()["state"].toString(),QString("filtered"));
             QCOMPARE(mixed.value().mid(32),saved.value().mid(32));

             // A row in the middle of the 96 pending inputs must not be
             // read-locked when a separate connection expires receipts.
             QVERIFY(fixture.db.transaction());
             auto releaseLock=qScopeGuard([&]{fixture.db.rollback();});
             QVERIFY(sql.prepare("SELECT input_id FROM history_retention_producer_inputs "
                                 "WHERE input_id=? AND input_state='pending' FOR UPDATE"));
             sql.addBindValue(dispositions.at(64).inputId);
             QVERIFY(sql.exec()&&sql.next());
             sql.finish();
             const auto sameInstant=writer.producerBarrier(run,{acceptedSeconds+4,16});
             QVERIFY2(sameInstant,sameInstant?"":qPrintable(sameInstant.error().diagnosticCode));
             QVERIFY(fixture.db.rollback());
             releaseLock.dismiss();

             const auto oldHead=writer.producerState(run);
             QVERIFY(oldHead);
             QVERIFY(sql.exec("CREATE TRIGGER reject_receipt_expiry BEFORE DELETE ON history_retention_producer_inputs "
                              "FOR EACH ROW SIGNAL SQLSTATE '45000' SET MYSQL_ERRNO=1644, "
                              "MESSAGE_TEXT='injected receipt delete failure'"));
             const auto failedPurge=writer.producerBarrierAndEnqueueBatch(
                 run,{acceptedSeconds+4,17},{burst.at(64)},&proof);
             QVERIFY(sql.exec("DROP TRIGGER reject_receipt_expiry"));
             QVERIFY(!failedPurge);
             QCOMPARE(failedPurge.error().code,persistence::DbErrorCode::Unavailable);
             QVERIFY(failedPurge.error().retryable);
             QCOMPARE(failedPurge.error().diagnosticCode,QStringLiteral("RETENTION_PRODUCER_RECEIPT_DELETE_MYSQL_1644"));
             QVERIFY(!proof.pendingCount&&!proof.pendingBytes&&!proof.entirePendingBatch);
             const auto unchanged=writer.producerState(run);
             QVERIFY(unchanged);
             QCOMPARE(unchanged.value(),oldHead.value());
             QVERIFY(writer.producerRetireBatch(run,dispositions.mid(0,32)));

             QVERIFY(writer.producerBarrier(run,{acceptedSeconds+4,17}));
             for(int index:{2,20}){
                 const auto expired=writer.producerRetireBatch(run,{dispositions.at(index)});
                 QVERIFY(!expired);
                 QCOMPARE(expired.error().diagnosticCode,QStringLiteral("RETENTION_PRODUCER_RECEIPT_EXPIRED"));
             }
             for(int index:{0,1,3,19,21,31})
                 QVERIFY(writer.producerRetireBatch(run,{dispositions.at(index)}));
         }
     }
     const auto drained=writer.producerPending(128);
     QVERIFY(drained&&drained.value().isEmpty());
     QVERIFY(sql.exec("SELECT COUNT(*) FROM history_retention_producer_inputs WHERE input_state<>'pending'"));
     QVERIFY(sql.next());
     QCOMPARE(sql.value(0).toInt(),126);
     sql.finish();
     QVERIFY(writer.producerBarrier(run,{acceptedSeconds+4,18}));
     QVERIFY(sql.exec("SELECT COUNT(*) FROM history_retention_producer_inputs"));
     QVERIFY(sql.next());
     QCOMPARE(sql.value(0).toInt(),0);
     sql.finish();
 }
 QVERIFY(reopened.value()->producerAdvance(u"new-durable-run",{acceptedSeconds+4,18},true));QVERIFY(repo.value()->producerBegin("faulted-durable-run"));QVERIFY(repo.value()->producerFault(u"faulted-durable-run","SIMULATED_RAM_LOSS"));QVERIFY(repo.value()->producerAdvance(u"faulted-durable-run",{acceptedSeconds+5,0},true));auto legacy=MySqlHistoryRetentionRepository::connect(config,{});QVERIFY(legacy);auto protectedHistory=legacy.value()->inspect({raw.projectId,"point-raw","history"});QVERIFY(protectedHistory);QVERIFY(protectedHistory.value()["blockers"].toArray().contains("calculatedProducerUnsealed"));
 const auto interruptedBefore=repo.value()->producerState(u"faulted-durable-run");QVERIFY(interruptedBefore);
 const auto interruptedAdvance=repo.value()->producerAdvanceIfIdle(u"faulted-durable-run",{acceptedSeconds+6,0});
 QVERIFY(interruptedAdvance);QVERIFY(!interruptedAdvance.value());
 const auto interruptedAfter=repo.value()->producerState(u"faulted-durable-run");QVERIFY(interruptedAfter);
 QCOMPARE(interruptedAfter.value(),interruptedBefore.value());
}

void EventHistoryPersistenceTest::realMySqlRateLimitCapsChunksAndPersistsResumeFence()
{
 const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
 if(!database.startsWith("powercommscada_event_history_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)QSKIP("Disposable retention MySQL required");
 MySqlProbeConfig config;config.host="127.0.0.1";config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));config.databaseName=database;config.username="root";
 const auto name="retention-rate-"+QUuid::createUuid().toString(QUuid::WithoutBraces);
 struct Connection{QString name;QSqlDatabase db;~Connection(){db.close();db={};QSqlDatabase::removeDatabase(name);}} fixture{name,QSqlDatabase::addDatabase("QMYSQL",name)};
 fixture.db.setHostName(config.host);fixture.db.setPort(config.port);fixture.db.setDatabaseName(database);QVERIFY(fixture.db.open("root",{}));QSqlQuery sql(fixture.db);
 auto inbox=MySqlEventInboxRepository::connect(config,{});auto consumers=MySqlEventConsumerRepository::connect(config,{});auto alarms=MySqlAlarmRecoveryRepository::connect(config,{});auto repo=MySqlRetentionTaskRepository::connect(config,{});QVERIFY(inbox&&consumers&&alarms&&repo);
 const history::HistoryRetentionAuthorizer auth=[]{return history::HistoryRetentionAuthorization{"retention-admin","10000000-0000-4000-8000-000000000045",1,true};};
 const auto version=[](const QJsonObject &task){return task["record"].toObject()["rowVersion"].toString().toULongLong();};
 const auto chunkId=[](const QJsonObject &task){return task["activeChunk"].toObject()["recordId"].toString();};
 const auto candidateCount=[](const QJsonObject &task){return task["activeChunk"].toObject()["payload"].toObject()["candidateCount"].toString().toULongLong();};
 const auto waitForOriginalGate=[&](const QJsonObject &task){
     const auto at=QDateTime::fromString(task["record"].toObject()["payload"].toObject()["nextEligibleAt"].toString(),Qt::ISODateWithMs);
     if(!at.isValid()||QDateTime::currentDateTimeUtc().msecsTo(at)>5000)return false;
     QDeadlineTimer bounded(5500);while(QDateTime::currentDateTimeUtc()<at&&!bounded.hasExpired())QTest::qWait(10);
     return !bounded.hasExpired();
 };
 const auto consumeAll=[&](const event::EventStreamId &raw){
     for(const QString consumer:{QString("history-events-v1"),QString("alarm-events-v1")})for(;;){
         auto page=consumers.value()->loadPage(consumer,raw,100);if(!page)return false;if(page.value().events.isEmpty())break;
         const auto next=page.value().events.last().toObject()["sequence"].toString().toULongLong()+1;
         if(consumer==u"history-events-v1"){
             const auto bytes=QJsonDocument(QJsonObject{{"schemaVersion",1},{"points",QJsonArray{page.value().events.last()}}}).toJson(QJsonDocument::Compact);
             if(!consumers.value()->commit(page.value().checkpoint,next,bytes))return false;
         }else{
             auto candidate=alarm::AlarmEventRecovery::prepare(page.value(),[](QStringView,QStringView,QStringView){return persistence::DbResult<std::optional<QVector<alarm::AlarmRule>>>::success(std::nullopt);},{1700000001,0});
             if(!candidate||!alarms.value()->commit(candidate.value()))return false;
         }
     }return true;
 };
 const auto age=[&](const event::EventStreamId &raw){QSqlQuery q(fixture.db);q.prepare("UPDATE event_inputs SET retention_received_at=UTC_TIMESTAMP(6)-INTERVAL 2 DAY WHERE project_id=? AND node_id=? AND stream_id=?");q.addBindValue(raw.projectId);q.addBindValue(raw.nodeId);q.addBindValue(raw.streamId);return q.exec();};
 const event::EventStreamId slow{stream.projectId,"node-rate-one","stream-rate-one"};
 QVERIFY(inbox.value()->persist({slow.projectId,slow.nodeId,slow.streamId,{eventObject(1),eventObject(2),eventObject(3)}}));QVERIFY(consumeAll(slow));QVERIFY(age(slow));
 const history::RetentionTarget target{"eventInputs",slow.projectId,{},slow.nodeId,slow.streamId};
 QVERIFY(repo.value()->configure(target,1,true,1,1,auth,"rate-one-policy"));QVERIFY(repo.value()->create("rate-one-task",target,2,auth));
 auto task=repo.value()->transition(slow.projectId,u"rate-one-task",u"start",1,auth,"rate-one-start");QVERIFY(task);
 task=repo.value()->prepareChunk(slow.projectId,u"rate-one-task",version(task.value()),auth);QVERIFY(task);QCOMPARE(candidateCount(task.value()),quint64(1));
 task=repo.value()->commitChunk(slow.projectId,u"rate-one-task",chunkId(task.value()),auth);QVERIFY(task);QCOMPARE(task.value()["record"].toObject()["payload"].toObject()["committedRows"],QJsonValue("1"));
 // A fresh connection observes the original durable fence. An explicit resume
 // adds a complete new interval, and replaying its receipt never extends or
 // shortens that original interval.
 auto reopened=MySqlRetentionTaskRepository::connect(config,{});QVERIFY(reopened);
 auto early=reopened.value()->prepareChunk(slow.projectId,u"rate-one-task",version(task.value()),auth);QVERIFY(!early);QCOMPARE(early.error().diagnosticCode,QString("RETENTION_RATE_LIMIT"));
 const auto beforeResume=QDateTime::currentDateTimeUtc();const auto expected=version(task.value());
 task=reopened.value()->transition(slow.projectId,u"rate-one-task",u"resume",expected,auth,"rate-one-resume");QVERIFY(task);
 const auto gate=QDateTime::fromString(task.value()["record"].toObject()["payload"].toObject()["nextEligibleAt"].toString(),Qt::ISODateWithMs);QVERIFY(gate>=beforeResume.addMSecs(1000));
 auto replay=reopened.value()->transition(slow.projectId,u"rate-one-task",u"resume",expected,auth,"rate-one-resume");QVERIFY(replay);QCOMPARE(replay.value(),task.value());
 auto original=reopened.value()->task(slow.projectId,u"rate-one-task");QVERIFY(original);QCOMPARE(original.value()["record"],task.value()["record"]);
 early=reopened.value()->prepareChunk(slow.projectId,u"rate-one-task",version(task.value()),auth);QVERIFY(!early);QCOMPARE(early.error().diagnosticCode,QString("RETENTION_RATE_LIMIT"));QVERIFY(waitForOriginalGate(task.value()));
 task=reopened.value()->prepareChunk(slow.projectId,u"rate-one-task",version(task.value()),auth);QVERIFY(task);QCOMPARE(candidateCount(task.value()),quint64(1));const auto frozen=chunkId(task.value());
 task=reopened.value()->transition(slow.projectId,u"rate-one-task",u"resume",version(task.value()),auth,"rate-prepared-resume");QVERIFY(task);
 early=reopened.value()->commitChunk(slow.projectId,u"rate-one-task",frozen,auth);QVERIFY(!early);QCOMPARE(early.error().diagnosticCode,QString("RETENTION_RATE_LIMIT"));QVERIFY(waitForOriginalGate(task.value()));
 task=reopened.value()->commitChunk(slow.projectId,u"rate-one-task",frozen,auth);QVERIFY(task);QCOMPARE(task.value()["record"].toObject()["payload"].toObject()["committedRows"],QJsonValue("2"));
 QVERIFY(reopened.value()->transition(slow.projectId,u"rate-one-task",u"cancel",version(task.value()),auth,"rate-one-cancel"));
 // A rate smaller than a same-nanosecond group must block rather than split
 // the timestamp or silently increase the chunk allowance.
 auto history=MySqlHistorySampleRepository::connect(config,{});QVERIFY(history);history::HistorySample sample;
 sample.identity={stream.projectId,"node-rate-history","instance-rate","revision-old","history-rate"};sample.sessionEpoch=1;sample.sequence=1;
 sample.point.pointId="point-rate-dense";sample.point.bindingId="binding-rate";sample.point.channelId="input";sample.point.sourceGeneration=1;sample.point.value=true;sample.point.receivedTime={1700000000,1};
 auto second=sample;second.sequence=2;QVERIFY(history.value()->appendBatch({sample,second}));
 const history::RetentionTarget dense{"history",stream.projectId,"point-rate-dense",{}, {}};
 QVERIFY(repo.value()->configure(dense,1,true,1,1,auth,"rate-dense-policy"));QVERIFY(repo.value()->create("rate-dense-task",dense,2,auth));
 task=repo.value()->transition(stream.projectId,u"rate-dense-task",u"start",1,auth,"rate-dense-start");QVERIFY(task);task=repo.value()->prepareChunk(stream.projectId,u"rate-dense-task",version(task.value()),auth);QVERIFY(task);
 QCOMPARE(task.value()["record"].toObject()["payload"].toObject()["blockedReason"],QJsonValue("RETENTION_SAME_TIME_BUDGET"));
 // Large, valid UTF-8 event values make the first prefix byte-limited. The
 // next prefix is larger in rows, but neither it nor a replay earns an early
 // interval from the smaller first deletion.
 const event::EventStreamId bytes{stream.projectId,"node-rate-bytes","stream-rate-bytes"};
 for(int first=1;first<=2000;first+=50){QJsonArray rows;for(int n=first;n<first+50;++n){auto e=eventObject(n);if(n<=1000)e["value"]=QJsonObject{{"kind","text"},{"value",QString(4096,QChar(0x4e2d))}};rows.append(e);}QVERIFY(inbox.value()->persist({bytes.projectId,bytes.nodeId,bytes.streamId,rows}));}
 QVERIFY(consumeAll(bytes));QVERIFY(age(bytes));const history::RetentionTarget byteTarget{"eventInputs",bytes.projectId,{},bytes.nodeId,bytes.streamId};
 QVERIFY(repo.value()->configure(byteTarget,1,true,1,1000,auth,"rate-bytes-policy"));QVERIFY(repo.value()->create("rate-bytes-task",byteTarget,2,auth));
 task=repo.value()->transition(bytes.projectId,u"rate-bytes-task",u"start",1,auth,"rate-bytes-start");QVERIFY(task);task=repo.value()->prepareChunk(bytes.projectId,u"rate-bytes-task",version(task.value()),auth);QVERIFY(task);
 const auto firstCount=candidateCount(task.value());QVERIFY(firstCount>0&&firstCount<1000);
 task=repo.value()->commitChunk(bytes.projectId,u"rate-bytes-task",chunkId(task.value()),auth);QVERIFY2(task,task?"":qPrintable(task.error().diagnosticCode));
 early=repo.value()->prepareChunk(bytes.projectId,u"rate-bytes-task",version(task.value()),auth);QVERIFY(!early);QCOMPARE(early.error().diagnosticCode,QString("RETENTION_RATE_LIMIT"));QVERIFY(waitForOriginalGate(task.value()));
 task=repo.value()->prepareChunk(bytes.projectId,u"rate-bytes-task",version(task.value()),auth);QVERIFY(task);QCOMPARE(candidateCount(task.value()),quint64(1000));QVERIFY(candidateCount(task.value())>firstCount);
 task=repo.value()->commitChunk(bytes.projectId,u"rate-bytes-task",chunkId(task.value()),auth);QVERIFY2(task,task?"":qPrintable(task.error().diagnosticCode));
 QVERIFY(repo.value()->transition(bytes.projectId,u"rate-bytes-task",u"cancel",version(task.value()),auth,"rate-bytes-cancel"));
}

void EventHistoryPersistenceTest::realMySqlRetentionCommitUnknownUsesOriginalChunk(){
 const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");const auto proxy=qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_RETENTION_PROXY_PORT");if(!database.startsWith("powercommscada_event_history_")||!proxy)QSKIP("Explicit disposable retention COMMIT proxy required");const bool committed=qEnvironmentVariable("POWERCOMMSCADA_TEST_RETENTION_COMMIT_MODE")==u"after_commit";const QString suffix=committed?"after":"before";MySqlProbeConfig direct;direct.host="127.0.0.1";direct.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));direct.databaseName=database;direct.username="root";
 const event::EventStreamId raw{stream.projectId,"fault-node-"+suffix,"fault-stream-"+suffix};auto inbox=MySqlEventInboxRepository::connect(direct,{});auto consumers=MySqlEventConsumerRepository::connect(direct,{});auto alarms=MySqlAlarmRecoveryRepository::connect(direct,{});auto repository=MySqlRetentionTaskRepository::connect(direct,{});QVERIFY(inbox);QVERIFY(consumers);QVERIFY(alarms);QVERIFY(repository);QVERIFY(inbox.value()->persist({raw.projectId,raw.nodeId,raw.streamId,{eventObject(1),eventObject(2)}}));auto page=consumers.value()->loadPage(u"history-events-v1",raw,100);QVERIFY(page);QVERIFY(consumers.value()->commit(page.value().checkpoint,3,QJsonDocument(QJsonObject{{"schemaVersion",1},{"points",QJsonArray{eventObject(2)}}}).toJson(QJsonDocument::Compact)));page=consumers.value()->loadPage(u"alarm-events-v1",raw,100);QVERIFY(page);auto candidate=alarm::AlarmEventRecovery::prepare(page.value(),[](QStringView,QStringView,QStringView){return persistence::DbResult<std::optional<QVector<alarm::AlarmRule>>>::success(std::nullopt);},{1700000001,0});QVERIFY(candidate);QVERIFY(alarms.value()->commit(candidate.value()));
 const auto connectionName="retention-fault-"+suffix;struct Connection{QString name;QSqlDatabase db;~Connection(){db.close();db={};QSqlDatabase::removeDatabase(name);}} fixture{connectionName,QSqlDatabase::addDatabase("QMYSQL",connectionName)};fixture.db.setHostName(direct.host);fixture.db.setPort(direct.port);fixture.db.setDatabaseName(database);QVERIFY(fixture.db.open("root",{}));QSqlQuery sql(fixture.db);sql.prepare("UPDATE event_inputs SET retention_received_at=UTC_TIMESTAMP(6)-INTERVAL 2 DAY WHERE project_id=? AND node_id=? AND stream_id=?");sql.addBindValue(raw.projectId);sql.addBindValue(raw.nodeId);sql.addBindValue(raw.streamId);QVERIFY(sql.exec());
 const history::RetentionTarget target{"eventInputs",raw.projectId,{},raw.nodeId,raw.streamId};const history::HistoryRetentionAuthorizer auth=[] {return history::HistoryRetentionAuthorization{"retention-admin","10000000-0000-4000-8000-000000000045",1,true};};QVERIFY(repository.value()->configure(target,1,true,1,1000,auth,"fault-policy-"+suffix));const QString taskId="fault-task-"+suffix;auto task=repository.value()->create(taskId,target,2,auth);QVERIFY(task);task=repository.value()->transition(raw.projectId,taskId,u"start",1,auth,"fault-start-"+suffix);QVERIFY(task);task=repository.value()->prepareChunk(raw.projectId,taskId,task.value()["record"].toObject()["rowVersion"].toString().toULongLong(),auth);QVERIFY(task);const auto chunk=task.value()["activeChunk"].toObject()["recordId"].toString();
 auto proxyConfig=direct;proxyConfig.port=quint16(proxy);auto proxied=MySqlRetentionTaskRepository::connect(proxyConfig,{});QVERIFY2(proxied,proxied?"":qPrintable(proxied.error().diagnosticCode));const auto unknown=proxied.value()->commitChunk(raw.projectId,taskId,chunk,auth);QVERIFY(!unknown);QCOMPARE(unknown.error().code,persistence::DbErrorCode::CommitResultUnknown);QCOMPARE(unknown.error().diagnosticCode,QString("RETENTION_COMMIT_UNKNOWN"));QVERIFY(!proxied.value()->task(raw.projectId,taskId));
 // A new independent locking read settles the original transaction. The same
 // task/chunk IDs are retained; a later source record cannot expand this chunk.
 auto fresh=MySqlRetentionTaskRepository::connect(direct,{});QVERIFY(fresh);task=fresh.value()->task(raw.projectId,taskId);QVERIFY(task);QCOMPARE(task.value()["record"].toObject()["payload"].toObject()["committedRows"].toString(),committed?QString("2"):QString("0"));QVERIFY(inbox.value()->persist({raw.projectId,raw.nodeId,raw.streamId,{eventObject(3)}}));
 if(!committed){task=fresh.value()->transition(raw.projectId,taskId,u"resume",task.value()["record"].toObject()["rowVersion"].toString().toULongLong(),auth,"fault-resume-"+suffix);QVERIFY(task);QCOMPARE(task.value()["record"].toObject()["payload"].toObject()["activeChunkId"].toString(),chunk);
     const auto early=fresh.value()->commitChunk(raw.projectId,taskId,chunk,auth);QVERIFY(!early);QCOMPARE(early.error().diagnosticCode,QString("RETENTION_RATE_LIMIT"));QTest::qWait(1100);
 }
 task=fresh.value()->commitChunk(raw.projectId,taskId,chunk,auth);QVERIFY2(task,task?"":qPrintable(task.error().diagnosticCode));QCOMPARE(task.value()["record"].toObject()["payload"].toObject()["committedRows"].toString(),QString("2"));auto tail=inbox.value()->read(raw.projectId,raw.nodeId,raw.streamId,2,100);QVERIFY(tail);QCOMPARE(tail.value().size(),1);QCOMPARE(tail.value().first().toObject()["sequence"].toString(),QString("3"));
}

void EventHistoryPersistenceTest::realMySqlProducerBatchEnqueueCommitUnknown(){producerBatchCommitUnknown(false);}
void EventHistoryPersistenceTest::realMySqlProducerBatchRetireCommitUnknown(){producerBatchCommitUnknown(true);}
void EventHistoryPersistenceTest::realMySqlProducerBarrierEnqueueCommitUnknown(){producerBatchCommitUnknown(false,true);}
void EventHistoryPersistenceTest::producerBatchCommitUnknown(bool retirement,bool withBarrier)
{
 const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
 const auto proxy=qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_RETENTION_PROXY_PORT");
 if(!database.startsWith("powercommscada_event_history_")||!proxy)QSKIP("Explicit disposable producer COMMIT proxy required");
 const bool committed=qEnvironmentVariable("POWERCOMMSCADA_TEST_RETENTION_COMMIT_MODE")==u"after_commit";
 const QString suffix=QString(retirement?"retire-":withBarrier?"barrier-enqueue-":"enqueue-")+(committed?"after":"before");
 MySqlProbeConfig direct;direct.host="127.0.0.1";direct.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));direct.databaseName=database;direct.username="root";
 auto repository=MySqlRetentionTaskRepository::connect(direct,{});QVERIFY(repository);
 const auto runId="batch-fault-"+suffix;auto begun=repository.value()->producerBegin(runId);QVERIFY(begun);
 const auto initial=begun.value()["payload"].toObject();QCOMPARE(initial["pendingCount"].toString(),QString("0"));
 auto start=initial["nextSequence"].toString().toULongLong();
 const auto now=qMax(QDateTime::currentSecsSinceEpoch()+3600,
     initial["minimumAcceptedAt"].toObject()["seconds"].toString().toLongLong()+2);
 QVector<QJsonObject> samples;QVector<history::HistorySample> historySamples;
 for(int i=0;i<32;++i){
  QJsonObject sample{{"schemaVersion",1},{"sourceKind","calculated"},{"projectId",stream.projectId},{"configRevision","revision-old"},
   {"pointId","batch-fault-point"},{"definitionSha256",QString(64,'a')},{"executionId","batch-fault-"+suffix},{"sequence",QString::number(i+1)},
   {"availability","current"},{"value",QJsonObject{{"kind","int64"},{"value",QString::number(i%2)}}},
   {"quality",QJsonObject{{"validity",i==15?"bad":"good"},{"freshness","fresh"},{"test",false},{"substituted",false},{"raw",QJsonValue::Null}}},
   {"sourceTime",QJsonValue::Null},{"calculatedAt",QJsonObject{{"seconds",QString::number(now)},{"nanos",17}}},
   {"dependencies",QJsonArray{"input"}},{"evidence",QJsonArray{}},{"errorCode",""}};
  samples.append(sample);history::HistorySample decoded;QVERIFY(history::HistorySampleCodec::fromCalculated(sample,&decoded));historySamples.append(decoded);
 }
 QString oldReceipt;QJsonValue minimumBefore=initial["minimumAcceptedAt"],protectionBefore=initial["protectedFrom"];
 if(withBarrier){
  auto old=samples.first();old["executionId"]="expired-before-"+suffix;
  old["calculatedAt"]=QJsonObject{{"seconds",QString::number(now-1)},{"nanos",17}};
  const auto accepted=repository.value()->producerEnqueue(runId,old);QVERIFY(accepted);oldReceipt=accepted.value()["recordId"].toString();
  QVERIFY(repository.value()->producerRetire(runId,oldReceipt,u"filtered"));++start;
 }
 QVector<MySqlRetentionTaskRepository::ProducerRetirement> retirements;
 if(retirement){
  auto accepted=repository.value()->producerEnqueueBatch(runId,samples);QVERIFY(accepted);
  for(const auto &input:accepted.value())retirements.append({input["recordId"].toString(),"committed",{}});
  auto history=MySqlHistorySampleRepository::connect(direct,{});QVERIFY(history);QVERIFY(history.value()->appendBatch(historySamples));
 }
 auto proxyConfig=direct;proxyConfig.port=quint16(proxy);
 auto proxied=MySqlRetentionTaskRepository::connect(proxyConfig,{});QVERIFY(proxied);
 if(retirement){const auto unknown=proxied.value()->producerRetireBatch(runId,retirements);QVERIFY(!unknown);QCOMPARE(unknown.error().code,persistence::DbErrorCode::CommitResultUnknown);}
 else{
  MySqlRetentionTaskRepository::ProducerAdmission admission{32,1000,true};
  const auto unknown=withBarrier?proxied.value()->producerBarrierAndEnqueueBatch(runId,{now,0},samples,&admission)
                                :proxied.value()->producerEnqueueBatch(runId,samples,&admission);
  QVERIFY(!unknown);QCOMPARE(unknown.error().code,persistence::DbErrorCode::CommitResultUnknown);
  QVERIFY(!admission.entirePendingBatch);QCOMPARE(admission.pendingCount,quint64(0));QCOMPARE(admission.pendingBytes,quint64(0));
 }
 QVERIFY(!proxied.value()->producerState(runId));
 auto fresh=MySqlRetentionTaskRepository::connect(direct,{});QVERIFY(fresh);
 auto state=fresh.value()->producerState(runId);QVERIFY(state);
 QCOMPARE(state.value()["payload"].toObject()["pendingCount"].toString(),retirement?(committed?QString("0"):QString("32")):(committed?QString("32"):QString("0")));
 if(withBarrier){
  QCOMPARE(state.value()["payload"].toObject()["minimumAcceptedAt"],committed?QJsonValue(QJsonObject{{"seconds",QString::number(now)},{"nanos",0}}):minimumBefore);
  QCOMPARE(state.value()["payload"].toObject()["protectedFrom"],protectionBefore);
  const auto old=fresh.value()->producerRetire(runId,oldReceipt,u"filtered");
  if(committed){QVERIFY(!old);QCOMPARE(old.error().diagnosticCode,QString("RETENTION_PRODUCER_RECEIPT_EXPIRED"));}
  else QVERIFY(old);
 }
 if(retirement){
  auto changed=retirements;changed[0].disposition="filtered";
  if(committed){QVERIFY(!fresh.value()->producerRetireBatch(runId,changed));}
  QVERIFY(fresh.value()->producerRetireBatch(runId,retirements));
  QVERIFY(fresh.value()->producerRetireBatch(runId,retirements));
 }else{
  const auto accepted=withBarrier?fresh.value()->producerBarrierAndEnqueueBatch(runId,{now,0},samples):fresh.value()->producerEnqueueBatch(runId,samples);QVERIFY(accepted);QCOMPARE(accepted.value().size(),32);
  const auto repeated=withBarrier?fresh.value()->producerBarrierAndEnqueueBatch(runId,{now,0},samples):fresh.value()->producerEnqueueBatch(runId,samples);QVERIFY(repeated);QCOMPARE(repeated.value(),accepted.value());
  for(int i=0;i<32;++i){QCOMPARE(accepted.value()[i]["payload"].toObject()["sequence"].toString(),QString::number(start+quint64(i)));
   QCOMPARE(accepted.value()[i]["payload"].toObject()["sample"].toObject(),samples[i]);retirements.append({accepted.value()[i]["recordId"].toString(),"committed",{}});}
  auto history=MySqlHistorySampleRepository::connect(direct,{});QVERIFY(history);QVERIFY(history.value()->appendBatch(historySamples));
  QVERIFY(fresh.value()->producerRetireBatch(runId,retirements));
 }
 state=fresh.value()->producerState(runId);QVERIFY(state);const auto payload=state.value()["payload"].toObject();
 QCOMPARE(payload["pendingCount"].toString(),QString("0"));QCOMPARE(payload["pendingBytes"].toString(),QString("0"));
 QCOMPARE(payload["nextSequence"].toString(),QString::number(start+32));QCOMPARE(payload["retiredThrough"].toString(),QString::number(start+31));
 const auto minimum=payload["minimumAcceptedAt"].toObject();
 QVERIFY(fresh.value()->producerAdvance(runId,{minimum["seconds"].toString().toLongLong(),quint32(minimum["nanos"].toInt())},true));
}

QTEST_GUILESS_MAIN(EventHistoryPersistenceTest)
#include "test_mysql_event_history.moc"
