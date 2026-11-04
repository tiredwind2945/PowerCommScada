#include "powercommscada/alarm/AlarmRuleRecord.h"
#include "powercommscada/persistence/mysql/MySqlAlarmRecoveryRepository.h"
#include "powercommscada/persistence/mysql/MySqlEventConsumerRepository.h"
#include "powercommscada/persistence/mysql/MySqlEventInboxRepository.h"
#include "powercommscada/persistence/mysql/MySqlMigrationRunner.h"
#include "powercommscada/persistence/mysql/MySqlMigrations.h"
#include "powercommscada/project/AlarmRecoveryPackageCodec.h"
#include "powercommscada/project/EventConsumerCheckpointPackageCodec.h"

#include <QJsonDocument>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTest>
#include <future>

using namespace powercommscada;
using namespace persistence;
using namespace persistence::mysql;
namespace {
const event::EventStreamId source{QStringLiteral("recovery-project"),QStringLiteral("node-1"),QStringLiteral("stream-1")};
alarm::AlarmRule rule(QString revision = QStringLiteral("revision-old")) {
    alarm::AlarmRule r; r.projectId=source.projectId; r.nodeId=source.nodeId; r.ruleId="rule-1";
    r.ruleVersion=revision=="revision-old"?"version-old":"version-current"; r.configRevision=revision;
    r.pointId="point-1"; r.bindingId="binding-1"; r.channelId="channel-1";
    r.booleanValue=revision=="revision-old"; return r;
}
QJsonObject input(quint64 sequence,bool value,QString revision = QStringLiteral("revision-old")) {
    return {{"eventId",QStringLiteral("event-%1").arg(sequence)},{"eventKind","pointTransition"},{"pointId","point-1"},
        {"bindingId","binding-1"},{"channelId","channel-1"},{"sourceGeneration","7"},{"sequence",QString::number(sequence)},
        {"sourceEventId","设备原始事件"},{"sourceSequence",QString::number(sequence+1000)},{"effectiveConfigRevision",revision},
        {"origin","replay"},{"value",QJsonObject{{"kind","singlePoint"},{"value",value}}},
        {"quality",QJsonObject{{"validity","good"},{"freshness","fresh"},{"test",false},{"substituted",false},
            {"raw",QJsonObject{{"protocol","iec104"},{"bits","1234"}}}}},
        {"sourceTime",QJsonObject{{"seconds","-1"},{"nanos",123456789},{"precision","nanosecond"},{"trust","untrusted"}}},
        {"receivedTime",QJsonObject{{"seconds",QString::number(100+sequence)},{"nanos",987654321}}}};
}
alarm::AlarmEventRecovery::PolicyLoader catalog(bool intentionallyMissing = false) {
    return [intentionallyMissing](QStringView,QStringView revision,QStringView) {
        using R=DbResult<std::optional<QVector<alarm::AlarmRule>>>;
        if (intentionallyMissing || (revision != u"revision-old" && revision != u"revision-current")) return R::success(std::nullopt);
        return R::success(QVector<alarm::AlarmRule>{rule(revision.toString())});
    };
}
}
class MySqlAlarmRecoveryTest final : public QObject {
    Q_OBJECT
private slots:
    void atomicRecordsCheckpointOriginalRulesAndBackupReplay();
};
void MySqlAlarmRecoveryTest::atomicRecordsCheckpointOriginalRulesAndBackupReplay() {
    const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if (!database.startsWith("powercommscada_alarm_recovery_")
        || qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION") != 1)
        QSKIP("A disposable alarm-recovery MySQL database is required");
    MySqlProbeConfig config; config.host="127.0.0.1";
    config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));
    config.databaseName=database; config.username="root";
    const auto migrations=loadMySqlMigrations(); QVERIFY(migrations);
    MySqlMigrationOptions options; options.connection=config; options.actor="alarm-recovery-test"; options.backupConfirmed=true;
    const auto applied=MySqlMigrationRunner::apply(options,{},migrations.value());
    QVERIFY2(applied,applied?"":qPrintable(applied.error().diagnosticCode)); QCOMPARE(applied.value().versionAfter,migrations.value().constLast().logicalVersion);
    QVERIFY(MySqlMigrationRunner::apply(options,{},migrations.value()));
    const auto connectionName=QStringLiteral("alarm-recovery-fixture");
    {
        auto fixture=QSqlDatabase::addDatabase("QMYSQL",connectionName); fixture.setHostName(config.host);
        fixture.setPort(config.port); fixture.setDatabaseName(database); QVERIFY(fixture.open("root",{}));
        QSqlQuery sql(fixture);
        QVERIFY(sql.exec("INSERT INTO projects VALUES ('recovery-project','隔离告警回归','active','revision-current',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        for (const auto &revision : {QStringLiteral("revision-old"),QStringLiteral("revision-current")}) {
            QVERIFY(sql.prepare("INSERT INTO project_revisions (revision_id,project_id,based_on_revision_id,revision_number,revision_status,change_note,row_version,created_at,updated_at) VALUES (?,'recovery-project',NULL,?,'published','fixture',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
            sql.addBindValue(revision); sql.addBindValue(revision=="revision-old"?1:2); QVERIFY(sql.exec());
            auto condition=QJsonDocument::fromJson(alarm::encodeAlarmRule(rule(revision))).object();
            for (const auto *field : {"projectId","configRevision","ruleId","nodeId","ruleVersion","pointId","bindingId","channelId"}) condition.remove(field);
            QVERIFY(sql.prepare("INSERT INTO project_alarm_rules (revision_id,rule_id,node_id,rule_version,point_id,binding_id,channel_id,enabled,row_version,conditions_json) VALUES (?,'rule-1','node-1',?,'point-1','binding-1','channel-1',1,1,?)"));
            sql.addBindValue(revision); sql.addBindValue(rule(revision).ruleVersion);
            sql.addBindValue(QJsonDocument(condition).toJson(QJsonDocument::Compact)); QVERIFY(sql.exec());
        }
        auto inbox=MySqlEventInboxRepository::connect(config,{}); QVERIFY(inbox);
        QVERIFY(inbox.value()->persist({source.projectId,source.nodeId,source.streamId,
            {input(1,false),input(2,true),input(3,false),input(4,true,"revision-current"),
                input(5,false,"revision-current"),input(6,true,"revision-current"),input(7,false,"revision-missing")}}));
        auto consumer=MySqlEventConsumerRepository::connect(config,{}); QVERIFY(consumer);
        auto connected=MySqlAlarmRecoveryRepository::connect(config,{}); QVERIFY(connected); auto repository=connected.takeValue();
        auto page=consumer.value()->loadPage(u"alarm-events-v1",source,3); QVERIFY(page);
        QCOMPARE(page.value().checkpoint.nextSequence,quint64(1)); QCOMPARE(page.value().checkpoint.rowVersion,quint64(0));
        auto candidate=alarm::AlarmEventRecovery::prepare(page.value(),catalog(),{500,100}); QVERIFY(candidate);
        QCOMPARE(candidate.value().records.size(),3);
        const auto fakeMissing=alarm::AlarmEventRecovery::prepare(page.value(),catalog(true),{500,100}); QVERIFY(fakeMissing);
        QVERIFY(!repository->commit(fakeMissing.value())); // published original revision cannot be called missing
        auto omitted=candidate.value(); omitted.records.removeLast(); QVERIFY(!repository->commit(omitted));
        auto ahead=candidate.value(); ahead.nextSequence=9; ahead.processed=8; QVERIFY(!repository->commit(ahead));
        QVERIFY(!consumer.value()->commit(page.value().checkpoint,candidate.value().nextSequence,candidate.value().stateBytes));
        QVERIFY(sql.exec("CREATE TRIGGER alarm_recovery_fault BEFORE INSERT ON alarm_recovery_records FOR EACH ROW SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='injected fault'"));
        QVERIFY(!repository->commit(candidate.value()));
        auto selected=repository->query(source.projectId,u"point-1",100); QVERIFY(selected); QVERIFY(selected.value().isEmpty());
        page=consumer.value()->loadPage(u"alarm-events-v1",source,3); QVERIFY(page); QCOMPARE(page.value().checkpoint.nextSequence,quint64(1));
        QCOMPARE(page.value().checkpoint.rowVersion,quint64(0));
        QVERIFY(sql.exec("DROP TRIGGER alarm_recovery_fault"));
        // Live and recovery consumers may concurrently hold the immutable
        // revision/rule proofs. Recovery still locks its own checkpoint/rows.
        QVERIFY(fixture.transaction());
        QVERIFY(sql.exec("SELECT revision_id FROM project_revisions WHERE revision_id='revision-old' FOR SHARE"));sql.finish();
        QVERIFY(sql.exec("SELECT rule_id FROM project_alarm_rules WHERE revision_id='revision-old' AND rule_id='rule-1' FOR SHARE"));sql.finish();
        auto concurrent=std::async(std::launch::async,[&]{
            auto worker=MySqlAlarmRecoveryRepository::connect(config,{});
            return worker && bool(worker.value()->commit(candidate.value()));
        });
        const bool sharedProofCompleted=concurrent.wait_for(std::chrono::seconds(3))==std::future_status::ready;
        fixture.rollback();const bool concurrentCommitted=concurrent.get();
        QVERIFY(sharedProofCompleted);QVERIFY(concurrentCommitted);
        auto committed=repository->commit(candidate.value()); QVERIFY2(committed,committed?"":qPrintable(committed.error().diagnosticCode));
        QCOMPARE(committed.value().nextSequence,quint64(4)); QCOMPARE(committed.value().rowVersion,quint64(1));
        QVERIFY(repository->commit(candidate.value())); // exact retry has no duplicate rows
        selected=repository->query(source.projectId,u"point-1",100); QVERIFY(selected); QCOMPARE(selected.value().size(),3);
        const auto firstRows=selected.value();
        QCOMPARE(firstRows[1].record.rule->ruleVersion,QStringLiteral("version-old"));
        QCOMPARE(firstRows[1].record.transition,alarm::AlarmTransitionKind::Activated);
        QCOMPARE(firstRows[2].record.transition,alarm::AlarmTransitionKind::Recovered);
        QCOMPARE(firstRows[1].record.event,input(2,true)); QVERIFY(!firstRows[1].record.complete);
        const auto one=repository->query(source.projectId,u"point-1",1); QVERIFY(one); QCOMPARE(one.value().size(),1);
        const auto rest=repository->query(source.projectId,u"point-1",100,one.value().first().ordinal); QVERIFY(rest); QCOMPARE(rest.value().size(),2);
        const auto otherPoint=repository->query(source.projectId,u"point-2",100); QVERIFY(otherPoint); QVERIFY(otherPoint.value().isEmpty());
        const auto otherProject=repository->query(u"other-project",u"point-1",100); QVERIFY(otherProject); QVERIFY(otherProject.value().isEmpty());
        const auto recordBytes=project::AlarmRecoveryPackageCodec::encode(firstRows[1]); QVERIFY(!recordBytes.isEmpty());
        std::optional<alarm::AlarmRecoveryStoredRecord> restored;
        QVERIFY(project::AlarmRecoveryPackageCodec::decode(recordBytes,project::ProjectPackageImportMode::BackupRestore,&restored));
        QVERIFY(restored); QCOMPARE(restored->ordinal,firstRows[1].ordinal); QCOMPARE(restored->record.event,firstRows[1].record.event);
        QVERIFY(project::AlarmRecoveryPackageCodec::decode(recordBytes,project::ProjectPackageImportMode::ProjectImport,&restored)); QVERIFY(!restored);
        QVERIFY(project::AlarmRecoveryPackageCodec::decode(recordBytes,project::ProjectPackageImportMode::Clone,&restored)); QVERIFY(!restored);
        const auto checkpointBytes=project::EventConsumerCheckpointPackageCodec::encode(committed.value()); QVERIFY(!checkpointBytes.isEmpty());
        std::optional<event::EventConsumerCheckpoint> reset;
        QVERIFY(project::EventConsumerCheckpointPackageCodec::decode(checkpointBytes,project::ProjectPackageImportMode::BackupRestore,&reset));
        QVERIFY(reset); QCOMPARE(reset->nextSequence,quint64(1)); QCOMPARE(reset->rowVersion,quint64(0)); QVERIFY(reset->stateBytes.isEmpty());
        QVERIFY(sql.exec("DELETE FROM event_consumer_checkpoints WHERE consumer_id='alarm-events-v1'"));
        page=consumer.value()->loadPage(u"alarm-events-v1",source,3); QVERIFY(page);
        const auto replay=alarm::AlarmEventRecovery::prepare(page.value(),catalog(),{999,0}); QVERIFY(replay);
        QVERIFY(repository->commit(replay.value()));
        selected=repository->query(source.projectId,u"point-1",100); QVERIFY(selected); QCOMPARE(selected.value().size(),3);
        for (int i=0;i<3;++i) { QCOMPARE(selected.value()[i].ordinal,firstRows[i].ordinal); QCOMPARE(selected.value()[i].record.processedTime.seconds,qint64(500)); }
        repository.reset(); connected=MySqlAlarmRecoveryRepository::connect(config,{}); QVERIFY(connected); repository=connected.takeValue();
        page=consumer.value()->loadPage(u"alarm-events-v1",source,3); QVERIFY(page); QCOMPARE(page.value().checkpoint.nextSequence,quint64(4));
        const auto next=alarm::AlarmEventRecovery::prepare(page.value(),catalog(),{1000,0}); QVERIFY(next); QCOMPARE(next.value().records.size(),3);
        QVERIFY(sql.exec("CREATE TRIGGER alarm_checkpoint_fault BEFORE UPDATE ON event_consumer_checkpoints FOR EACH ROW SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='injected checkpoint fault'"));
        QVERIFY(!repository->commit(next.value()));
        selected=repository->query(source.projectId,u"point-1",100); QVERIFY(selected); QCOMPARE(selected.value().size(),3);
        page=consumer.value()->loadPage(u"alarm-events-v1",source,3); QVERIFY(page); QCOMPARE(page.value().checkpoint.nextSequence,quint64(4));
        QVERIFY(sql.exec("DROP TRIGGER alarm_checkpoint_fault"));
        QVERIFY(repository->commit(next.value()));
        selected=repository->query(source.projectId,u"point-1",100); QVERIFY(selected); QCOMPARE(selected.value().size(),6);
        QCOMPARE(selected.value()[4].record.rule->ruleVersion,QStringLiteral("version-current"));
        QCOMPARE(selected.value()[4].record.transition,alarm::AlarmTransitionKind::Activated);
        QCOMPARE(selected.value()[5].record.transition,alarm::AlarmTransitionKind::Recovered);
        page=consumer.value()->loadPage(u"alarm-events-v1",source,100); QVERIFY(page); QCOMPARE(page.value().events.size(),1);
        const auto missing=alarm::AlarmEventRecovery::prepare(page.value(),catalog(),{1001,0}); QVERIFY(missing);
        QVERIFY(repository->commit(missing.value()));
        selected=repository->query(source.projectId,u"point-1",100); QVERIFY(selected); QCOMPARE(selected.value().size(),7);
        QCOMPARE(selected.value().last().record.gapCode,alarm::AlarmRecoveryGapCode::RuleVersionMissing);
        QVERIFY(!selected.value().last().record.rule);
        const auto pending=consumer.value()->pendingStreams(u"alarm-events-v1",std::nullopt,10); QVERIFY(pending); QVERIFY(pending.value().isEmpty());
        QVERIFY(sql.exec("SELECT (SELECT COUNT(*) FROM alarm_runtime_states),(SELECT COUNT(*) FROM alarm_transitions)")); QVERIFY(sql.next());
        QCOMPARE(sql.value(0).toInt(),0); QCOMPARE(sql.value(1).toInt(),0); sql.finish();
        QVERIFY(sql.exec("UPDATE alarm_recovery_records SET config_revision='corrupt' WHERE record_id=(SELECT id FROM (SELECT record_id AS id FROM alarm_recovery_records ORDER BY ordinal LIMIT 1) x)"));
        const auto corrupt=repository->query(source.projectId,u"point-1",100); QVERIFY(!corrupt); QCOMPARE(corrupt.error().code,DbErrorCode::InvalidData);
        const auto wrongThread=std::async(std::launch::async,[&repository]{return repository->query(source.projectId,u"point-1",100);}).get();
        QVERIFY(!wrongThread); QCOMPARE(wrongThread.error().code,DbErrorCode::ThreadViolation);
        repository.reset(); fixture.close();
    }
    QSqlDatabase::removeDatabase(connectionName);
}
QTEST_GUILESS_MAIN(MySqlAlarmRecoveryTest)
#include "test_mysql_alarm_recovery.moc"
