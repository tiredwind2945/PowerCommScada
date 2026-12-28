#include "powercommscada/alarm/AlarmRuleRecord.h"
#include "powercommscada/alarm/AlarmRuntimeProcessor.h"
#include "powercommscada/persistence/mysql/MySqlAlarmRecoveryAnchorRepository.h"
#include "powercommscada/persistence/mysql/MySqlAlarmRecoveryRepository.h"
#include "powercommscada/persistence/mysql/MySqlAlarmRuntimeRepository.h"
#include "powercommscada/persistence/mysql/MySqlEventConsumerRepository.h"
#include "powercommscada/persistence/mysql/MySqlEventInboxRepository.h"
#include "powercommscada/persistence/mysql/MySqlMigrationRunner.h"
#include "powercommscada/persistence/mysql/MySqlMigrations.h"
#include "powercommscada/project/AlarmRecoveryAnchorPackageCodec.h"
#include "powercommscada/project/AlarmRecoveryCheckpointPackageCodec.h"
#include "powercommscada/project/Channel.h"
#include "powercommscada/project/LogicalPoint.h"
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QStringList>
#include <QTest>
#include <atomic>
#include <future>
#include <limits>
#include <vector>
using namespace powercommscada;
using namespace persistence;
using namespace persistence::mysql;
namespace {
alarm::AlarmRule rule() {
    alarm::AlarmRule r;r.projectId="anchor-project";r.nodeId="node-1";r.configRevision="revision-1";
    r.ruleId="rule-1";r.ruleVersion="version-1";r.pointId="point-1";r.bindingId="binding-1";r.channelId="channel-1";return r;
}
alarm::AlarmRecoveryAnchorRecord record(QString id="anchor-1") {
    alarm::AlarmRecoveryAnchorRecord r;auto &a=r.anchor;
    a.anchorId=id;a.identity={"anchor-project","node-1","instance-1","revision-1","point-stream-1"};
    a.sessionEpoch=1;a.snapshotId="snapshot-1";a.pointNextSequence=4;a.chunksSha256=QByteArray(32,'a');
    a.eventStreamId="event-stream-1";a.eventReplayFrom=1;a.eventNextSequence=3;a.captureId="capture-1";
    auto &s=r.snapshot;s.identity={a.identity.projectId,a.identity.nodeId,a.identity.instanceId,a.identity.configRevision,a.identity.streamId};
    s.snapshotId=a.snapshotId;s.sessionEpoch=a.sessionEpoch;s.nextSequence=a.pointNextSequence;
    realtime::PointState p;p.pointId="point-1";p.bindingId="binding-1";p.channelId="channel-1";p.sourceGeneration=7;p.value=false;
    p.quality={realtime::Validity::Good,realtime::Freshness::Fresh,false,false,realtime::RawQuality{"iec104",0x1234}};
    p.sourceTime=realtime::SourceInstant{{-1,123456789},realtime::TimePrecision::Nanosecond,false};p.receivedTime={100,987654321};
    s.points.insert(p.pointId,p);s.sourceGenerations.insert(p.bindingId,7);
    p.pointId="point-2";p.bindingId="binding-2";p.value=std::numeric_limits<quint64>::max()-2;
    s.points.insert(p.pointId,p);s.sourceGenerations.insert(p.bindingId,7);r.rules={rule()};return r;
}
QJsonObject sampleEvent(quint64 n,bool v) {
    return {{"eventId",QStringLiteral("event-%1").arg(n)},{"eventKind","pointTransition"},{"pointId","point-1"},
        {"bindingId","binding-1"},{"channelId","channel-1"},{"sourceGeneration","7"},{"sequence",QString::number(n)},
        {"sourceEventId",QJsonValue::Null},{"sourceSequence",QJsonValue::Null},{"effectiveConfigRevision","revision-1"},
        {"origin","replay"},{"value",QJsonObject{{"kind","singlePoint"},{"value",v}}},
        {"quality",QJsonObject{{"validity","good"},{"freshness","fresh"},{"test",false},{"substituted",false},{"raw",QJsonValue::Null}}},
        {"sourceTime",QJsonValue::Null},{"receivedTime",QJsonObject{{"seconds",QString::number(100+n)},{"nanos",0}}}};
}
alarm::AlarmRuntimeRecord boundaryRuntime(const alarm::AlarmRule &rule,const realtime::PointPartitionSnapshot &snapshot) {
    alarm::AlarmStateMachine machine(rule);
    const alarm::AlarmInput input{snapshot.identity,snapshot.nextSequence-1,"fixture-boundary",alarm::AlarmInputOrigin::Live,snapshot.points.value(rule.pointId)};
    if(!machine.commit(machine.prepareBoundary(input)))return {};
    return {rule,machine.state(),machine.checkpoint()};
}
}
class MySqlAlarmAnchorTest final:public QObject {
    Q_OBJECT
private slots:
    void atomicTrustedEvidencePointScopeWatermarksAndArchive();
    void largeTrustedSnapshotPersistsWithoutRules();
    void coverageArchiveChecksUnobservedPublishedBindings();
    void batchedCheckpointsRemainAtomic();
};
void MySqlAlarmAnchorTest::batchedCheckpointsRemainAtomic()
{
    const auto database = qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if (!database.startsWith("powercommscada_alarm_anchor_")
        || qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION") != 1)
        QSKIP("Disposable anchor database required");
    MySqlProbeConfig config;
    config.host = "127.0.0.1";
    config.port = quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));
    config.databaseName = database;
    config.username = "root";
    const auto name = QStringLiteral("batched-anchor-fixture");
    {
        auto db = QSqlDatabase::addDatabase("QMYSQL", name);
        db.setHostName(config.host);
        db.setPort(config.port);
        db.setDatabaseName(database);
        QVERIFY(db.open("root", {}));
        QSqlQuery sql(db);
        QVERIFY(db.transaction());
        QVERIFY(sql.exec("INSERT INTO projects VALUES('batch-project','batch','active','batch-revision',"
                         "1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        QVERIFY(sql.exec("INSERT INTO project_revisions(revision_id,project_id,revision_number,revision_status,"
                         "change_note,row_version,created_at,updated_at) VALUES('batch-revision','batch-project',"
                         "1,'published','fixture',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        auto candidate = record("batch-anchor");
        auto &s = candidate.snapshot;
        candidate.anchor.identity.projectId = s.identity.projectId = "batch-project";
        candidate.anchor.identity.configRevision = s.identity.configRevision = "batch-revision";
        s.points["point-2"].channelId = "channel-2";
        s.points["point-2"].value = false;
        project::Iec104ClientSettings settings;
        settings.remoteAddress = "127.0.0.1";
        settings.stationTimeZone = "UTC";
        for (const auto &p : s.points) {
            QVERIFY(sql.prepare("INSERT INTO project_channels(revision_id,channel_id,node_id,channel_role,"
                "protocol_id,enabled,row_version,created_at,updated_at,protocol_config) VALUES"
                "('batch-revision',?,'node-1','acquisition','iec104',1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),?)"));
            sql.addBindValue(p.channelId);
            sql.addBindValue(QString::fromUtf8(project::encodeIec104ClientSettings(settings)));
            QVERIFY(sql.exec());
            QVERIFY(sql.prepare("INSERT INTO logical_points(revision_id,point_id,point_type,point_name,unit,"
                "row_version,created_at,updated_at,iec104_inputs) VALUES('batch-revision',?,'single_point',?,"
                "'',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),?)"));
            sql.addBindValue(p.pointId);
            sql.addBindValue(p.pointId);
            sql.addBindValue(QString::fromUtf8(project::encodeIec104InputBindings({{p.bindingId,p.channelId,1,1,true}})));
            QVERIFY(sql.exec());
        }
        // Reverse input order and interleave two channels. The final rule falls
        // outside both the first read batch and the first four insert batches.
        candidate.rules.clear();
        for (int i = 129; i >= 1; --i) {
            const auto p = s.points.value(i % 2 ? "point-1" : "point-2");
            auto r = rule();
            r.projectId = s.identity.projectId;
            r.configRevision = s.identity.configRevision;
            r.ruleId = QStringLiteral("batch-%1").arg(i, 3, 10, QChar('0'));
            r.pointId = p.pointId;
            r.bindingId = p.bindingId;
            r.channelId = p.channelId;
            auto conditions = QJsonDocument::fromJson(alarm::encodeAlarmRule(r)).object();
            for (const auto *field : {"projectId","configRevision","ruleId","nodeId","ruleVersion","pointId","bindingId","channelId"})
                conditions.remove(field);
            QVERIFY(sql.prepare("INSERT INTO project_alarm_rules(revision_id,rule_id,node_id,rule_version,point_id,"
                "binding_id,channel_id,enabled,row_version,conditions_json) VALUES"
                "('batch-revision',?,'node-1','version-1',?,?,?,1,1,?)"));
            sql.addBindValue(r.ruleId);
            sql.addBindValue(r.pointId);
            sql.addBindValue(r.bindingId);
            sql.addBindValue(r.channelId);
            sql.addBindValue(QJsonDocument(conditions).toJson(QJsonDocument::Compact));
            QVERIFY(sql.exec());
            candidate.rules.append(r);
        }
        QVERIFY(db.commit());
        auto repo = MySqlAlarmRecoveryAnchorRepository::connect(config, {});
        auto runtime = MySqlAlarmRuntimeRepository::connect(config, {});
        QVERIFY(repo && runtime);
        alarm::AlarmRuntimeProcessor::State state;
        alarm::AlarmRuntimeProcessor processor(*runtime.value(), state);
        QVERIFY(processor.processBoundary(s, candidate.rules));
        const auto frozen = processor.captureBoundary(s, candidate.rules);
        QVERIFY(frozen);
        QCOMPARE(frozen.value().size(), 129);
        const auto append = [&] { return repo.value()->appendWithCheckpoints(candidate, frozen.value(), {401, 1}); };
        QVERIFY(sql.exec("UPDATE project_channels SET enabled=0 WHERE revision_id='batch-revision' AND channel_id='channel-2'"));
        const auto disabled = append();
        QVERIFY(!disabled);
        QCOMPARE(disabled.error().diagnosticCode, QStringLiteral("ALARM_ANCHOR_POINT_SOURCE_INVALID"));
        QVERIFY(sql.exec("UPDATE project_channels SET enabled=1 WHERE revision_id='batch-revision' AND channel_id='channel-2'"));
        QVERIFY(sql.exec("UPDATE alarm_runtime_states SET row_version=row_version+1 WHERE rule_id='batch-129'"));
        const auto changed = append();
        QVERIFY(!changed);
        QCOMPARE(changed.error().diagnosticCode, QStringLiteral("ALARM_RECOVERY_CHECKPOINT_RUNTIME_CHANGED"));
        QVERIFY(sql.exec("UPDATE alarm_runtime_states SET row_version=row_version-1 WHERE rule_id='batch-129'"));
        QVERIFY(sql.exec("CREATE TRIGGER batch_checkpoint_fault BEFORE INSERT ON alarm_recovery_checkpoints FOR EACH ROW "
                         "BEGIN IF NEW.rule_id='batch-129' THEN SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='late failure'; END IF; END"));
        QVERIFY(!append());
        QVERIFY(sql.exec("DROP TRIGGER batch_checkpoint_fault"));
        for (const auto *table : {"alarm_recovery_anchors", "alarm_recovery_anchor_points", "alarm_recovery_checkpoints"}) {
            QVERIFY(sql.exec(QStringLiteral("SELECT COUNT(*) FROM %1 WHERE project_id='batch-project'").arg(table)));
            QVERIFY(sql.next());
            QCOMPARE(sql.value(0).toInt(), 0);
            sql.finish();
        }
        const auto saved = append();
        QVERIFY2(saved, saved ? "" : qPrintable(saved.error().diagnosticCode));
        const auto retry = append();
        QVERIFY(retry);
        QCOMPARE(retry.value().ordinal, saved.value().ordinal);
        const auto rows = repo.value()->checkpoints(u"batch-project", u"point-1", saved.value().ordinal);
        QVERIFY(rows);
        QCOMPARE(rows.value().size(), 65);
        QCOMPARE(rows.value().last().runtime.rule.ruleId, QStringLiteral("batch-129"));
        const auto projection = repo.value()->find(u"batch-project", u"point-1", saved.value().ordinal);
        QVERIFY(projection && projection.value());
        QCOMPARE(projection.value()->pointRules.size(), 65);
        QCOMPARE(projection.value()->pointRules.first().ruleId, QStringLiteral("batch-129"));
        QCOMPARE(projection.value()->pointRules.last().ruleId, QStringLiteral("batch-001"));
        db.close();
    }
    QSqlDatabase::removeDatabase(name);
}
void MySqlAlarmAnchorTest::coverageArchiveChecksUnobservedPublishedBindings()
{
    const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if(!database.startsWith("powercommscada_alarm_anchor_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)QSKIP("Disposable anchor database required");
    MySqlProbeConfig config;config.host="127.0.0.1";config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));config.databaseName=database;config.username="root";
    const auto name=QStringLiteral("coverage-anchor-fixture");
    {
        auto fixture=QSqlDatabase::addDatabase("QMYSQL",name);fixture.setHostName(config.host);fixture.setPort(config.port);fixture.setDatabaseName(database);QVERIFY(fixture.open("root",{}));QSqlQuery sql(fixture);
        QVERIFY(sql.exec("INSERT INTO projects VALUES('coverage-project','coverage archive','active','coverage-revision',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        QVERIFY(sql.exec("INSERT INTO project_revisions(revision_id,project_id,revision_number,revision_status,change_note,row_version,created_at,updated_at) VALUES('coverage-revision','coverage-project',1,'published','fixture',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        project::Iec104ClientSettings settings;settings.remoteAddress="127.0.0.1";settings.stationTimeZone="UTC";
        sql.prepare("INSERT INTO project_channels(revision_id,channel_id,node_id,channel_role,protocol_id,enabled,row_version,created_at,updated_at,protocol_config) VALUES('coverage-revision','channel-1','node-1','acquisition','iec104',1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),?)");sql.addBindValue(QString::fromUtf8(project::encodeIec104ClientSettings(settings)));QVERIFY(sql.exec());
        for(int i=1;i<=2;++i){sql.prepare("INSERT INTO logical_points(revision_id,point_id,point_type,point_name,unit,row_version,created_at,updated_at,iec104_inputs) VALUES('coverage-revision',?,'single_point',?,'',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),?)");sql.addBindValue(QString("point-%1").arg(i));sql.addBindValue(QString("point %1").arg(i));sql.addBindValue(QString::fromUtf8(project::encodeIec104InputBindings({{QString("binding-%1").arg(i),"channel-1",quint32(i),1,true}})));QVERIFY(sql.exec());}
        auto candidate=record("coverage-anchor");candidate.rules.clear();candidate.anchor.identity.projectId="coverage-project";candidate.anchor.identity.configRevision="coverage-revision";
        auto &snapshot=candidate.snapshot;snapshot.identity.projectId="coverage-project";snapshot.identity.configRevision="coverage-revision";snapshot.points.remove("point-2");snapshot.sourceGenerations.remove("binding-2");
        QVector<PowerComm::ForwardWire::PointCoverageBinding> bindings{{"point-1","binding-1","channel-1","iec104","singlePoint",1},{"point-2","binding-2","channel-1","iec104","singlePoint",1}};
        snapshot.coverage=realtime::PointCoverageSnapshot{};auto &coverage=*snapshot.coverage;
        coverage.catalogDigest=PowerComm::ForwardWire::pointCoverageCatalogDigest(u"coverage-project",u"coverage-revision",u"node-1",bindings);
        for(const auto &binding:bindings)coverage.entries.insert(binding.pointId,{binding,binding.pointId==u"point-1"?realtime::PointAvailability::Current:realtime::PointAvailability::MissingFirstValue,0});candidate.anchor.catalogDigest=coverage.catalogDigest;
        auto connected=MySqlAlarmRecoveryAnchorRepository::connect(config,{});QVERIFY(connected);auto repository=connected.takeValue();
        auto forged=candidate;forged.snapshot.coverage->entries["point-2"].binding.bindingId="forged";bindings[1].bindingId="forged";forged.snapshot.coverage->catalogDigest=PowerComm::ForwardWire::pointCoverageCatalogDigest(u"coverage-project",u"coverage-revision",u"node-1",bindings);forged.anchor.catalogDigest=forged.snapshot.coverage->catalogDigest;
        const auto rejected=repository->appendWithCheckpoints(forged,{}, {100,0});QVERIFY(!rejected);QCOMPARE(rejected.error().diagnosticCode,QString("ALARM_ANCHOR_BINDING_INVALID"));
        QVERIFY(sql.exec("CREATE TRIGGER coverage_anchor_fail BEFORE INSERT ON alarm_recovery_anchor_points FOR EACH ROW SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='coverage rollback'"));QVERIFY(!repository->appendWithCheckpoints(candidate,{}, {100,0}));QVERIFY(sql.exec("DROP TRIGGER coverage_anchor_fail"));
        QVERIFY(sql.exec("SELECT COUNT(*) FROM alarm_recovery_anchors WHERE project_id='coverage-project'"));QVERIFY(sql.next());QCOMPARE(sql.value(0).toInt(),0);sql.finish();
        const auto saved=repository->appendWithCheckpoints(candidate,{}, {100,0});QVERIFY2(saved,saved?"":qPrintable(saved.error().diagnosticCode));const auto duplicate=repository->appendWithCheckpoints(candidate,{}, {100,0});QVERIFY(duplicate);QCOMPARE(duplicate.value().ordinal,saved.value().ordinal);
        QVERIFY(sql.exec("SELECT record_bytes FROM alarm_recovery_anchors WHERE anchor_id='coverage-anchor'"));QVERIFY(sql.next());alarm::AlarmRecoveryAnchorRecord restored;QVERIFY(alarm::decodeAlarmRecoveryAnchorRecord(sql.value(0).toByteArray(),&restored));sql.finish();QVERIFY(restored.snapshot.coverage);QCOMPARE(restored.snapshot.coverage->entries.size(),2);QCOMPARE(restored.snapshot.points.size(),1);QCOMPARE(restored.snapshot.availability,realtime::PartitionAvailability::Stale);
        const auto healthy=repository->find(u"coverage-project",u"point-1",saved.value().ordinal);QVERIFY(healthy&&healthy.value());const auto missing=repository->find(u"coverage-project",u"point-2",saved.value().ordinal);QVERIFY(missing&&!missing.value()); // No fabricated point can enter legacy replay.
        repository.reset();fixture.close();
    }
    QSqlDatabase::removeDatabase(name);
}
void MySqlAlarmAnchorTest::largeTrustedSnapshotPersistsWithoutRules()
{
    const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if(!database.startsWith("powercommscada_alarm_anchor_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)
        QSKIP("A disposable alarm-anchor MySQL database is required");
    MySqlProbeConfig config;config.host="127.0.0.1";config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));config.databaseName=database;config.username="root";
    const auto migrations=loadMySqlMigrations();QVERIFY(migrations);MySqlMigrationOptions options;options.connection=config;options.actor="large-anchor-test";options.backupConfirmed=true;
    QVERIFY(MySqlMigrationRunner::apply(options,{},migrations.value()));
    const QString connectionName="large-anchor-fixture";
    {
        auto fixture=QSqlDatabase::addDatabase("QMYSQL",connectionName);fixture.setHostName(config.host);fixture.setPort(config.port);fixture.setDatabaseName(database);QVERIFY(fixture.open("root",{}));QSqlQuery sql(fixture);
        QVERIFY(sql.exec("INSERT INTO projects VALUES('large-anchor-project','large boundary','active','large-anchor-revision',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        QVERIFY(sql.exec("INSERT INTO project_revisions(revision_id,project_id,revision_number,revision_status,change_note,row_version,created_at,updated_at) VALUES('large-anchor-revision','large-anchor-project',1,'published','fixture',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        project::Iec104ClientSettings settings;settings.remoteAddress="127.0.0.1";settings.stationTimeZone="UTC";
        sql.prepare("INSERT INTO project_channels(revision_id,channel_id,node_id,channel_role,protocol_id,enabled,row_version,created_at,updated_at,protocol_config) VALUES('large-anchor-revision','channel-1','node-1','acquisition','iec104',1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),?)");
        sql.addBindValue(QString::fromUtf8(project::encodeIec104ClientSettings(settings)));QVERIFY(sql.exec());
        alarm::AlarmRecoveryAnchorRecord candidate;auto &a=candidate.anchor;
        a.anchorId="large-anchor";a.identity={"large-anchor-project","node-1","instance-1","large-anchor-revision","large-point-stream"};
        a.sessionEpoch=1;a.snapshotId="large-snapshot";a.pointNextSequence=1;a.chunksSha256=QByteArray(32,'a');a.eventStreamId="large-event-stream";a.eventReplayFrom=a.eventNextSequence=1;a.captureId="large-capture";
        auto &s=candidate.snapshot;s.identity={a.identity.projectId,a.identity.nodeId,a.identity.instanceId,a.identity.configRevision,a.identity.streamId};s.snapshotId=a.snapshotId;s.sessionEpoch=a.sessionEpoch;s.nextSequence=1;
        for(int first=0;first<20000;first+=200){
            QStringList placeholders;QVector<QVariant> values;
            for(int i=first;i<first+200;++i){
                realtime::PointState p;p.pointId=QString("point-%1").arg(i,58,10,QChar('0'));p.bindingId=QString("binding-%1").arg(i,56,10,QChar('0'));p.channelId="channel-1";p.sourceGeneration=1;p.value=false;p.receivedTime={100,0};
                s.points.insert(p.pointId,p);s.sourceGenerations.insert(p.bindingId,1);
                placeholders.append("('large-anchor-revision',?,'single_point',?,'',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),?)");
                values.append(p.pointId);values.append(p.pointId);values.append(QString::fromUtf8(project::encodeIec104InputBindings({{p.bindingId,p.channelId,quint32(i+1),1,true}})));
            }
            sql.prepare("INSERT INTO logical_points(revision_id,point_id,point_type,point_name,unit,row_version,created_at,updated_at,iec104_inputs) VALUES"+placeholders.join(','));
            for(const auto &v:values)sql.addBindValue(v);QVERIFY2(sql.exec(),qPrintable(sql.lastError().text()));
        }
        QByteArray raw;QVERIFY(realtime::PointPartitionCheckpointCodec::encode(s,&raw));QVERIFY(raw.size()>alarm::MaximumAlarmAnchorSnapshotBytes);
        auto connected=MySqlAlarmRecoveryAnchorRepository::connect(config,{});QVERIFY(connected);auto repository=connected.takeValue();
        auto forged=candidate;const auto lastId=QString("point-%1").arg(19999,58,10,QChar('0'));auto &last=forged.snapshot.points[lastId];
        forged.snapshot.sourceGenerations.remove(last.bindingId);last.bindingId="unknown-binding";forged.snapshot.sourceGenerations.insert(last.bindingId,1);
        const auto rejected=repository->appendWithCheckpoints(forged,{}, {100,0});QVERIFY(!rejected);QCOMPARE(rejected.error().diagnosticCode,QString("ALARM_ANCHOR_BINDING_INVALID"));
        QVERIFY(sql.exec("CREATE TRIGGER large_anchor_late_fault BEFORE INSERT ON alarm_recovery_anchor_points FOR EACH ROW BEGIN SET @anchor_fault_rows=COALESCE(@anchor_fault_rows,0)+1; IF @anchor_fault_rows>256 THEN SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='injected later batch fault'; END IF; END"));
        QVERIFY(!repository->appendWithCheckpoints(candidate,{}, {100,0}));
        QVERIFY(sql.exec("SELECT (SELECT COUNT(*) FROM alarm_recovery_anchors WHERE project_id='large-anchor-project'),(SELECT COUNT(*) FROM alarm_recovery_anchor_points WHERE project_id='large-anchor-project')"));QVERIFY(sql.next());QCOMPARE(sql.value(0).toInt(),0);QCOMPARE(sql.value(1).toInt(),0);sql.finish();
        QVERIFY(sql.exec("DROP TRIGGER large_anchor_late_fault"));QElapsedTimer clock;clock.start();
        const auto persisted=repository->appendWithCheckpoints(candidate,{}, {100,0});QVERIFY2(persisted,persisted?"":qPrintable(persisted.error().diagnosticCode));
        qInfo()<<"large-anchor points"<<s.points.size()<<"rawBytes"<<raw.size()<<"persistMilliseconds"<<clock.elapsed();
        const auto duplicate=repository->appendWithCheckpoints(candidate,{}, {100,0});QVERIFY2(duplicate,duplicate?"":qPrintable(duplicate.error().diagnosticCode));QCOMPARE(duplicate.value().ordinal,persisted.value().ordinal);
        QVERIFY(sql.exec("SELECT record_bytes FROM alarm_recovery_anchors WHERE anchor_id='large-anchor'"));QVERIFY(sql.next());const auto bytes=sql.value(0).toByteArray();sql.finish();
        QCOMPARE(QJsonDocument::fromJson(bytes).object()["schemaVersion"],QJsonValue(2));alarm::AlarmRecoveryAnchorRecord restored;QVERIFY(alarm::decodeAlarmRecoveryAnchorRecord(bytes,&restored));QCOMPARE(restored.snapshot.points.size(),20000);QCOMPARE(restored.snapshot.availability,realtime::PartitionAvailability::Stale);
        QVERIFY(sql.exec("SELECT COUNT(*) FROM alarm_recovery_anchor_points WHERE anchor_ordinal="+QString::number(persisted.value().ordinal)));QVERIFY(sql.next());QCOMPARE(sql.value(0).toInt(),20000);sql.finish();
        const auto target=repository->find(u"large-anchor-project",s.points.cbegin()->pointId,persisted.value().ordinal);QVERIFY(target);QVERIFY(target.value());QCOMPARE(target.value()->point.pointId,s.points.cbegin()->pointId);
        repository.reset();fixture.close();
    }
    QSqlDatabase::removeDatabase(connectionName);
}
void MySqlAlarmAnchorTest::atomicTrustedEvidencePointScopeWatermarksAndArchive() {
    const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if(!database.startsWith("powercommscada_alarm_anchor_") || qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)
        QSKIP("A disposable alarm-anchor MySQL database is required");
    MySqlProbeConfig config;config.host="127.0.0.1";config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));
    config.databaseName=database;config.username="root";
    const auto migrations=loadMySqlMigrations();QVERIFY(migrations);
    MySqlMigrationOptions options;options.connection=config;options.actor="alarm-anchor-test";options.backupConfirmed=true;
    const auto applied=MySqlMigrationRunner::apply(options,{},migrations.value());
    QVERIFY2(applied,applied?"":qPrintable(applied.error().diagnosticCode));QCOMPARE(applied.value().versionAfter,migrations.value().constLast().logicalVersion);
    QVERIFY(MySqlMigrationRunner::apply(options,{},migrations.value()));
    const auto connectionName=QStringLiteral("alarm-anchor-fixture");
    {
        auto fixture=QSqlDatabase::addDatabase("QMYSQL",connectionName);fixture.setHostName(config.host);fixture.setPort(config.port);fixture.setDatabaseName(database);
        QVERIFY(fixture.open("root",{}));QSqlQuery sql(fixture);
        QVERIFY2(sql.exec("INSERT INTO projects VALUES ('anchor-project','恢复边界回归','active','revision-1',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"),qPrintable(sql.lastError().text()));
        QVERIFY2(sql.exec("INSERT INTO project_revisions (revision_id,project_id,based_on_revision_id,revision_number,revision_status,change_note,row_version,created_at,updated_at) VALUES ('revision-1','anchor-project',NULL,1,'published','fixture',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"),qPrintable(sql.lastError().text()));
        QVERIFY2(sql.exec("INSERT INTO project_revisions (revision_id,project_id,based_on_revision_id,revision_number,revision_status,change_note,row_version,created_at,updated_at) VALUES ('revision-2','anchor-project','revision-1',2,'published','replacement',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"),qPrintable(sql.lastError().text()));
        project::Iec104ClientSettings settings;settings.remoteAddress="127.0.0.1";settings.stationTimeZone="Asia/Shanghai";
        QVERIFY(sql.prepare("INSERT INTO project_channels (revision_id,channel_id,node_id,channel_role,protocol_id,enabled,row_version,created_at,updated_at,protocol_config) VALUES ('revision-1','channel-1','node-1','acquisition','iec104',1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),?)"));
        sql.addBindValue(QString::fromUtf8(project::encodeIec104ClientSettings(settings)));QVERIFY2(sql.exec(),qPrintable(sql.lastError().text()));
        for(int i=1;i<=2;++i) {
            QVERIFY(sql.prepare("INSERT INTO logical_points (revision_id,point_id,point_type,point_name,unit,row_version,created_at,updated_at,iec104_inputs) VALUES ('revision-1',?,?,?,'',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),?)"));
            sql.addBindValue(QStringLiteral("point-%1").arg(i));sql.addBindValue(i==1?"single_point":"counter");sql.addBindValue(QStringLiteral("点%1").arg(i));
            sql.addBindValue(QString::fromUtf8(project::encodeIec104InputBindings({{QStringLiteral("binding-%1").arg(i),"channel-1",quint32(i),quint8(i==1?1:15),true}})));QVERIFY2(sql.exec(),qPrintable(sql.lastError().text()));
        }
        auto condition=QJsonDocument::fromJson(alarm::encodeAlarmRule(rule())).object();
        for(const auto *f:{"projectId","configRevision","ruleId","nodeId","ruleVersion","pointId","bindingId","channelId"})condition.remove(f);
        QVERIFY(sql.prepare("INSERT INTO project_alarm_rules (revision_id,rule_id,node_id,rule_version,point_id,binding_id,channel_id,enabled,row_version,conditions_json) VALUES ('revision-1','rule-1','node-1','version-1','point-1','binding-1','channel-1',1,1,?)"));
        sql.addBindValue(QJsonDocument(condition).toJson(QJsonDocument::Compact));QVERIFY2(sql.exec(),qPrintable(sql.lastError().text()));
        auto connected=MySqlAlarmRecoveryAnchorRepository::connect(config,{});QVERIFY(connected);auto repository=connected.takeValue();auto candidate=record();
        QVERIFY(alarm::validateAlarmRecoveryAnchorRecord(candidate));
        auto forged=candidate;auto p=forged.snapshot.points.take("point-2");p.pointId="unknown-point";forged.snapshot.points.insert(p.pointId,p);
        QVERIFY(alarm::validateAlarmRecoveryAnchorRecord(forged));QVERIFY(!repository->append(forged));
        forged=candidate;forged.snapshot.points["point-2"].bindingId="unknown-binding";forged.snapshot.sourceGenerations.remove("binding-2");forged.snapshot.sourceGenerations.insert("unknown-binding",7);
        QVERIFY(alarm::validateAlarmRecoveryAnchorRecord(forged));QVERIFY(!repository->append(forged));
        forged=candidate;forged.rules[0].booleanValue=false;QVERIFY(alarm::validateAlarmRecoveryAnchorRecord(forged));QVERIFY(!repository->append(forged));
        forged=candidate;forged.rules.clear();QVERIFY(!repository->append(forged));
        QVERIFY2(sql.exec("UPDATE projects SET active_revision_id='revision-2' WHERE project_id='anchor-project'"),qPrintable(sql.lastError().text()));QVERIFY(!repository->append(candidate));
        QVERIFY2(sql.exec("UPDATE projects SET active_revision_id='revision-1' WHERE project_id='anchor-project'"),qPrintable(sql.lastError().text()));
        QVERIFY2(sql.exec("UPDATE project_revisions SET revision_status='draft' WHERE revision_id='revision-1'"),qPrintable(sql.lastError().text()));QVERIFY(!repository->append(candidate));
        QVERIFY2(sql.exec("UPDATE project_revisions SET revision_status='published' WHERE revision_id='revision-1'"),qPrintable(sql.lastError().text()));
        QVERIFY2(sql.exec("CREATE TRIGGER anchor_point_fault BEFORE INSERT ON alarm_recovery_anchor_points FOR EACH ROW SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='injected point fault'"),qPrintable(sql.lastError().text()));
        QVERIFY(!repository->append(candidate));
        QVERIFY2(sql.exec("SELECT (SELECT COUNT(*) FROM alarm_recovery_anchors),(SELECT COUNT(*) FROM alarm_recovery_anchor_points),(SELECT COUNT(*) FROM event_input_streams)"),qPrintable(sql.lastError().text()));
        QVERIFY(sql.next());QCOMPARE(sql.value(0).toInt(),0);QCOMPARE(sql.value(1).toInt(),0);QCOMPARE(sql.value(2).toInt(),0);sql.finish();
        QVERIFY2(sql.exec("DROP TRIGGER anchor_point_fault"),qPrintable(sql.lastError().text()));
        QVERIFY2(sql.exec("CREATE TRIGGER anchor_stream_fault BEFORE INSERT ON event_input_streams FOR EACH ROW SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='injected stream fault'"),qPrintable(sql.lastError().text()));
        QVERIFY(!repository->append(candidate));QVERIFY2(sql.exec("SELECT COUNT(*) FROM alarm_recovery_anchors"),qPrintable(sql.lastError().text()));QVERIFY(sql.next());QCOMPARE(sql.value(0).toInt(),0);sql.finish();
        QVERIFY2(sql.exec("DROP TRIGGER anchor_stream_fault"),qPrintable(sql.lastError().text()));
        // Pause the anchor after it has locked the active project, before it
        // can process the published catalog. A publication must still be
        // excluded, but an unrelated calculated-history FK check must pass.
        QVERIFY(fixture.transaction());
        QVERIFY(sql.exec("SELECT revision_id FROM project_revisions WHERE revision_id='revision-1' FOR UPDATE"));
        QVERIFY(sql.next());
        sql.finish();
        auto writing = std::async(std::launch::async, [config, candidate] {
            auto peer = MySqlAlarmRecoveryAnchorRepository::connect(config, {});
            return peer && bool(peer.value()->append(candidate));
        });
        const auto waitingOnRevision = [&] {
            if (!sql.exec("SELECT 1 FROM performance_schema.data_locks WHERE OBJECT_SCHEMA=DATABASE() "
                          "AND OBJECT_NAME='project_revisions' AND LOCK_STATUS='WAITING' LIMIT 1"))
                return false;
            const bool found = sql.next();
            sql.finish();
            return found;
        };
        QTRY_VERIFY_WITH_TIMEOUT(waitingOnRevision(), 2500);
        // Use a third connection, independent of the deliberate revision lock.
        const auto probeName = QStringLiteral("anchor-history-probe");
        bool inserted = false;
        {
            auto probe = QSqlDatabase::cloneDatabase(fixture, probeName);
            QVERIFY(probe.open("root", {}));
            QSqlQuery history(probe);
            QVERIFY(history.exec("SET SESSION innodb_lock_wait_timeout=1"));
            QVERIFY(probe.transaction());
            QVERIFY(!history.exec("SELECT project_id FROM projects WHERE project_id='anchor-project' FOR UPDATE NOWAIT"));
            QCOMPARE(history.lastError().nativeErrorCode(), QStringLiteral("3572"));
            // This row exercises the real FK and is rolled back unconditionally.
            QElapsedTimer fk;
            fk.start();
            inserted = history.exec("INSERT INTO calculated_history_samples "
                "(project_id,point_id,execution_id,sequence,config_revision,definition_sha256,"
                "calculated_seconds,calculated_nanos,sample_bytes) VALUES "
                "('anchor-project','test-output','test-execution',1,'revision-1',REPEAT('a',64),101,0,REPEAT('x',64))");
            qInfo() << "calculated history during anchor: ms" << fk.elapsed()
                    << "mysql" << history.lastError().nativeErrorCode();
            QVERIFY(probe.rollback());
        }
        QSqlDatabase::removeDatabase(probeName);
        QVERIFY(fixture.rollback());
        QVERIFY(writing.get());
        QVERIFY(inserted);
        const auto persisted=repository->append(candidate);QVERIFY2(persisted,persisted?"":qPrintable(persisted.error().diagnosticCode));QVERIFY(persisted.value().ordinal>0);
        QCOMPARE(persisted.value().snapshot.availability,realtime::PartitionAvailability::Stale);
        const auto retry=repository->append(candidate);QVERIFY(retry);QCOMPARE(retry.value().ordinal,persisted.value().ordinal);
        forged=candidate;forged.anchor.captureId="changed-capture";QVERIFY(!repository->append(forged));
        forged=candidate;forged.snapshot.points["point-2"].value=quint64(1);QVERIFY(!repository->append(forged));
        auto rows=repository->query(u"anchor-project",u"point-1",100);QVERIFY(rows);QCOMPARE(rows.value().size(),1);
        QCOMPARE(rows.value()[0].receivedNextSequence,quint64(1));QCOMPARE(rows.value()[0].consumerNextSequence,quint64(1));
        QCOMPARE(rows.value()[0].inputStatus,alarm::AlarmAnchorInputStatus::Pending);QCOMPARE(rows.value()[0].pointRules.size(),1);
        QCOMPARE(rows.value()[0].point.sourceTime->instant.nanos,quint32(123456789));QCOMPARE(rows.value()[0].point.quality.raw->bits,quint64(0x1234));
        const auto counter=repository->query(u"anchor-project",u"point-2",100);QVERIFY(counter);QCOMPARE(counter.value().size(),1);QVERIFY(counter.value()[0].pointRules.isEmpty());
        QCOMPARE(std::get<quint64>(counter.value()[0].point.value),std::numeric_limits<quint64>::max()-2);
        const auto publicCounter=alarm::encodeAlarmRecoveryAnchorViewJson(counter.value()[0]);QVERIFY(!publicCounter.isEmpty());
        QVERIFY(!QJsonDocument(publicCounter).toJson().contains("point-1"));QVERIFY(!QJsonDocument(publicCounter).toJson().contains("rule-1"));
        const auto other=repository->query(u"anchor-project",u"absent-point",100);QVERIFY(other);QVERIFY(other.value().isEmpty());
        const auto otherProject=repository->query(u"other-project",u"point-1",100);QVERIFY(otherProject);QVERIFY(otherProject.value().isEmpty());
        auto second=record("anchor-2");QVERIFY(repository->append(second));
        const auto first=repository->query(u"anchor-project",u"point-1",1);QVERIFY(first);QCOMPARE(first.value().size(),1);
        const auto rest=repository->query(u"anchor-project",u"point-1",100,first.value()[0].ordinal);QVERIFY(rest);QCOMPARE(rest.value().size(),1);
        auto gap=record("anchor-gap");gap.anchor.eventStreamId="event-gap";gap.anchor.eventReplayFrom=5;gap.anchor.eventNextSequence=8;QVERIFY(repository->append(gap));
        const auto gaps=repository->query(u"anchor-project",u"point-1",100,rest.value()[0].ordinal);QVERIFY(gaps);QCOMPARE(gaps.value().size(),1);
        QCOMPARE(gaps.value()[0].inputStatus,alarm::AlarmAnchorInputStatus::Gap);QCOMPARE(gaps.value()[0].receivedNextSequence,quint64(1));
        auto inbox=MySqlEventInboxRepository::connect(config,{});QVERIFY(inbox);
        const event::EventStreamId source{"anchor-project","node-1","event-stream-1"};
        QVERIFY(inbox.value()->persist({source.projectId,source.nodeId,source.streamId,{sampleEvent(1,false),sampleEvent(2,true)}}));
        rows=repository->query(u"anchor-project",u"point-1",100);QVERIFY(rows);QCOMPARE(rows.value()[0].inputStatus,alarm::AlarmAnchorInputStatus::Covered);
        QCOMPARE(rows.value()[0].receivedNextSequence,quint64(3));QCOMPARE(rows.value()[0].consumerNextSequence,quint64(1));
        auto consumer=MySqlEventConsumerRepository::connect(config,{});QVERIFY(consumer);auto recovery=MySqlAlarmRecoveryRepository::connect(config,{});QVERIFY(recovery);
        const auto page=consumer.value()->loadPage(u"alarm-events-v1",source,100);QVERIFY(page);
        const auto rebuilt=alarm::AlarmEventRecovery::prepare(page.value(),[](QStringView,QStringView,QStringView) {
            return DbResult<std::optional<QVector<alarm::AlarmRule>>>::success(QVector<alarm::AlarmRule>{rule()});},{200,0});QVERIFY(rebuilt);
        QVERIFY(recovery.value()->commit(rebuilt.value()));rows=repository->query(u"anchor-project",u"point-1",100);QVERIFY(rows);
        QCOMPARE(rows.value()[0].consumerNextSequence,quint64(3));
        const auto package=project::AlarmRecoveryAnchorPackageCodec::encode(persisted.value());QVERIFY(!package.isEmpty());
        std::optional<alarm::AlarmRecoveryAnchorRecord> restored;
        QVERIFY(project::AlarmRecoveryAnchorPackageCodec::decode(package,project::ProjectPackageImportMode::BackupRestore,&restored));QVERIFY(restored);
        QCOMPARE(restored->snapshot.availability,realtime::PartitionAvailability::Stale);QVERIFY(!repository->append(*restored));
        QCOMPARE(std::get<quint64>(restored->snapshot.points["point-2"].value),std::numeric_limits<quint64>::max()-2);
        QVERIFY(project::AlarmRecoveryAnchorPackageCodec::decode(package,project::ProjectPackageImportMode::ProjectImport,&restored));QVERIFY(!restored);
        QVERIFY(project::AlarmRecoveryAnchorPackageCodec::decode(package,project::ProjectPackageImportMode::Clone,&restored));QVERIFY(!restored);
        repository.reset();connected=MySqlAlarmRecoveryAnchorRepository::connect(config,{});QVERIFY(connected);repository=connected.takeValue();
        rows=repository->query(u"anchor-project",u"point-1",100);QVERIFY(rows);QCOMPARE(rows.value().size(),3);QCOMPARE(rows.value()[0].consumerNextSequence,quint64(3));
        QVERIFY2(sql.exec("SELECT (SELECT COUNT(*) FROM alarm_runtime_states),(SELECT COUNT(*) FROM alarm_transitions)"),qPrintable(sql.lastError().text()));QVERIFY(sql.next());QCOMPARE(sql.value(0).toInt(),0);QCOMPARE(sql.value(1).toInt(),0);sql.finish();
        // A paired read uses the start snapshot as the endpoint at sequence 3,
        // then reads only [3,5). Different TLS instances and point streams are
        // accepted while the capture, revision and ownership remain identical.
        const auto pairedStart=repository->append(record("paired-start"));QVERIFY(pairedStart);
        auto endRecord=record("paired-end");endRecord.anchor.identity.instanceId="instance-reconnected";
        endRecord.anchor.identity.streamId="point-stream-reconnected";endRecord.anchor.sessionEpoch=2;
        endRecord.anchor.snapshotId="snapshot-reconnected";endRecord.anchor.pointNextSequence=6;
        endRecord.anchor.eventReplayFrom=3;endRecord.anchor.eventNextSequence=5;endRecord.anchor.chunksSha256=QByteArray(32,'b');
        endRecord.snapshot.identity.instanceId=endRecord.anchor.identity.instanceId;endRecord.snapshot.identity.streamId=endRecord.anchor.identity.streamId;
        endRecord.snapshot.sessionEpoch=2;endRecord.snapshot.snapshotId=endRecord.anchor.snapshotId;endRecord.snapshot.nextSequence=6;
        const auto pairedEnd=repository->append(endRecord);QVERIFY(pairedEnd);
        const auto startView=repository->find(u"anchor-project",u"point-1",pairedStart.value().ordinal);QVERIFY(startView);QVERIFY(startView.value());
        const auto endView=repository->find(u"anchor-project",u"point-1",pairedEnd.value().ordinal);QVERIFY(endView);QVERIFY(endView.value());
        QCOMPARE(startView.value()->ordinal,pairedStart.value().ordinal);QCOMPARE(endView.value()->pointRules.size(),1);
        const auto wrongScope=repository->find(u"other-project",u"point-1",pairedStart.value().ordinal);QVERIFY(wrongScope);QVERIFY(!wrongScope.value());
        const auto absentScope=repository->find(u"anchor-project",u"absent-point",pairedStart.value().ordinal);QVERIFY(absentScope);QVERIFY(!absentScope.value());
        const auto absentOrdinal=repository->find(u"anchor-project",u"point-1",std::numeric_limits<quint64>::max()-1);QVERIFY(absentOrdinal);QVERIFY(!absentOrdinal.value());
        QVERIFY(!repository->find(u"anchor-project",u"point-1",0));
        const auto initiallyMissing=repository->replayInputs(*startView.value(),*endView.value());QVERIFY(initiallyMissing);QVERIFY(initiallyMissing.value().isEmpty());
        QVERIFY(inbox.value()->persist({source.projectId,source.nodeId,source.streamId,{sampleEvent(3,true),sampleEvent(4,false)}}));
        const auto replay=repository->replayInputs(*startView.value(),*endView.value());QVERIFY2(replay,replay?"":qPrintable(replay.error().diagnosticCode));
        QCOMPARE(replay.value().size(),2);QCOMPARE(replay.value()[0].toObject(),sampleEvent(3,true));QCOMPARE(replay.value()[1].toObject(),sampleEvent(4,false));
        const auto repeatedReplay=repository->replayInputs(*startView.value(),*endView.value());QVERIFY(repeatedReplay);QCOMPARE(repeatedReplay.value(),replay.value());
        const auto counterView=repository->find(u"anchor-project",u"point-2",pairedEnd.value().ordinal);QVERIFY(counterView);QVERIFY(counterView.value());
        const auto crossPointPair=repository->replayInputs(*startView.value(),*counterView.value());QVERIFY(!crossPointPair);QCOMPARE(crossPointPair.error().code,DbErrorCode::Conflict);
        const auto reversedPair=repository->replayInputs(*endView.value(),*startView.value());QVERIFY(!reversedPair);QCOMPARE(reversedPair.error().code,DbErrorCode::Conflict);
        auto differentCapture=endRecord;differentCapture.anchor.anchorId="paired-other-capture";differentCapture.anchor.captureId="capture-other";
        const auto differentCaptureStored=repository->append(differentCapture);QVERIFY(differentCaptureStored);
        const auto differentCaptureView=repository->find(u"anchor-project",u"point-1",differentCaptureStored.value().ordinal);QVERIFY(differentCaptureView);QVERIFY(differentCaptureView.value());
        const auto captureConflict=repository->replayInputs(*startView.value(),*differentCaptureView.value());QVERIFY(!captureConflict);QCOMPARE(captureConflict.error().code,DbErrorCode::Conflict);
        auto malformedView=*endView.value();malformedView.receivedNextSequence=0;
        const auto malformedPair=repository->replayInputs(*startView.value(),malformedView);QVERIFY(!malformedPair);QCOMPARE(malformedPair.error().code,DbErrorCode::InvalidData);
        auto alteredView=*startView.value();alteredView.point.value=true;QVERIFY(alarm::validateAlarmRecoveryAnchorView(alteredView));
        const auto alteredEvidence=repository->replayInputs(alteredView,*endView.value());QVERIFY(!alteredEvidence);QCOMPARE(alteredEvidence.error().code,DbErrorCode::Conflict);
        auto otherStart=*startView.value(),otherEnd=*endView.value();
        otherStart.anchor.identity.projectId="other-project";otherEnd.anchor.identity.projectId="other-project";
        for(auto &r:otherStart.pointRules)r.projectId="other-project";for(auto &r:otherEnd.pointRules)r.projectId="other-project";
        QVERIFY(alarm::validateAlarmRecoveryAnchorView(otherStart));QVERIFY(alarm::validateAlarmRecoveryAnchorView(otherEnd));
        const auto forgedProject=repository->replayInputs(otherStart,otherEnd);QVERIFY(!forgedProject);QCOMPARE(forgedProject.error().code,DbErrorCode::NotFound);
        auto changedGeneration=endRecord;changedGeneration.anchor.anchorId="paired-generation";
        changedGeneration.snapshot.points["point-1"].sourceGeneration=8;changedGeneration.snapshot.sourceGenerations["binding-1"]=8;
        const auto generationStored=repository->append(changedGeneration);QVERIFY(generationStored);
        const auto generationView=repository->find(u"anchor-project",u"point-1",generationStored.value().ordinal);QVERIFY(generationView);QVERIFY(generationView.value());
        QVERIFY(repository->replayInputs(*startView.value(),*generationView.value())); // pure core reports SourceChanged
        auto large=endRecord;large.anchor.anchorId="paired-too-wide";large.anchor.eventNextSequence=1004;
        const auto largeStored=repository->append(large);QVERIFY(largeStored);
        const auto largeView=repository->find(u"anchor-project",u"point-1",largeStored.value().ordinal);QVERIFY(largeView);QVERIFY(largeView.value());
        const auto tooWide=repository->replayInputs(*startView.value(),*largeView.value());QVERIFY(!tooWide);QCOMPARE(tooWide.error().code,DbErrorCode::CapacityExceeded);
        QVERIFY2(sql.exec("DELETE FROM event_inputs WHERE project_id='anchor-project' AND node_id='node-1' AND stream_id='event-stream-1' AND sequence=3"),qPrintable(sql.lastError().text()));
        const auto missingMiddle=repository->replayInputs(*startView.value(),*endView.value());QVERIFY(missingMiddle);QCOMPARE(missingMiddle.value().size(),1);
        QCOMPARE(missingMiddle.value()[0].toObject().value("sequence").toString(),QStringLiteral("4")); // no invented predecessor
        QVERIFY(sql.prepare("INSERT INTO event_inputs (project_id,node_id,stream_id,sequence,event_id,event_bytes) VALUES ('anchor-project','node-1','event-stream-1',3,'event-3',?)"));
        sql.addBindValue(QJsonDocument(sampleEvent(3,true)).toJson(QJsonDocument::Compact));QVERIFY2(sql.exec(),qPrintable(sql.lastError().text()));
        const auto unchanged=consumer.value()->loadPage(u"alarm-events-v1",source,100);QVERIFY(unchanged);
        QCOMPARE(unchanged.value().checkpoint.nextSequence,quint64(3));QCOMPARE(unchanged.value().checkpoint.rowVersion,quint64(1));
        QCOMPARE(unchanged.value().checkpoint.stateBytes,rebuilt.value().stateBytes);QCOMPARE(unchanged.value().events.size(),2);
        // Valid private device-event payloads may exceed the aggregate replay
        // byte budget even though each ingress batch remains under 1 MiB.
        auto bytesStart=record("paired-bytes-start");bytesStart.anchor.eventStreamId="event-bytes";bytesStart.anchor.eventNextSequence=1;
        const auto bytesStartStored=repository->append(bytesStart);QVERIFY(bytesStartStored);
        auto bytesEnd=bytesStart;bytesEnd.anchor.anchorId="paired-bytes-end";bytesEnd.anchor.eventNextSequence=701;
        const auto bytesEndStored=repository->append(bytesEnd);QVERIFY(bytesEndStored);
        for(quint64 firstSequence=1;firstSequence<=700;firstSequence+=50) {
            QJsonArray events;for(quint64 n=firstSequence;n<firstSequence+50;++n) {
                auto raw=sampleEvent(n,false);raw["eventId"]=QStringLiteral("byte-event-%1").arg(n);raw["eventKind"]="deviceEvent";
                raw["pointId"]=QJsonValue::Null;raw["bindingId"]=QJsonValue::Null;
                raw["value"]=QJsonObject{{"kind","text"},{"value",QString(4096,QChar(0x4e2d))}};events.append(raw);
            }
            const auto accepted=inbox.value()->persist({source.projectId,source.nodeId,"event-bytes",events});
            QVERIFY2(accepted,accepted?"":qPrintable(accepted.error().diagnosticCode));
        }
        const auto bytesStartView=repository->find(u"anchor-project",u"point-1",bytesStartStored.value().ordinal);QVERIFY(bytesStartView);QVERIFY(bytesStartView.value());
        const auto bytesEndView=repository->find(u"anchor-project",u"point-1",bytesEndStored.value().ordinal);QVERIFY(bytesEndView);QVERIFY(bytesEndView.value());
        const auto tooManyBytes=repository->replayInputs(*bytesStartView.value(),*bytesEndView.value());QVERIFY(!tooManyBytes);QCOMPARE(tooManyBytes.error().code,DbErrorCode::CapacityExceeded);
        QVERIFY2(sql.exec("SELECT (SELECT COUNT(*) FROM event_consumer_checkpoints),(SELECT COUNT(*) FROM alarm_runtime_states),(SELECT COUNT(*) FROM alarm_transitions)"),qPrintable(sql.lastError().text()));
        QVERIFY(sql.next());QCOMPARE(sql.value(0).toInt(),1);QCOMPARE(sql.value(1).toInt(),0);QCOMPARE(sql.value(2).toInt(),0);sql.finish();
        // The main fixture driver was registered before this phase and is
        // removed after all workers join. Each worker creates, queries and
        // destroys both production repositories on the same owning thread.
        constexpr int WorkerCount=8,CyclesPerWorker=30;
        std::atomic<int> completedCycles{0};std::promise<void> startGate;
        const auto gate=startGate.get_future().share();std::vector<std::future<QString>> workers;
        const quint64 evidenceOrdinal=pairedStart.value().ordinal;
        for(int worker=0;worker<WorkerCount;++worker) {
            workers.push_back(std::async(std::launch::async,[config,source,evidenceOrdinal,gate,&completedCycles] {
                gate.wait();
                for(int cycle=0;cycle<CyclesPerWorker;++cycle) {
                    auto anchors=MySqlAlarmRecoveryAnchorRepository::connect(config,{});
                    if(!anchors)return QStringLiteral("anchor-connect:%1").arg(anchors.error().diagnosticCode);
                    auto inputs=MySqlEventConsumerRepository::connect(config,{});
                    if(!inputs)return QStringLiteral("consumer-connect:%1").arg(inputs.error().diagnosticCode);
                    const auto evidence=anchors.value()->find(source.projectId,u"point-1",evidenceOrdinal);
                    if(!evidence)return QStringLiteral("anchor-read:%1").arg(evidence.error().diagnosticCode);
                    if(!evidence.value()||evidence.value()->ordinal!=evidenceOrdinal)return QStringLiteral("anchor-read:missing-evidence");
                    const auto inputPage=inputs.value()->loadPage(u"alarm-events-v1",source,100);
                    if(!inputPage)return QStringLiteral("consumer-read:%1").arg(inputPage.error().diagnosticCode);
                    if(inputPage.value().checkpoint.nextSequence!=3||inputPage.value().checkpoint.rowVersion!=1
                        ||inputPage.value().events.size()!=2)return QStringLiteral("consumer-read:position-changed");
                    ++completedCycles;
                }
                return QString{};
            }));
        }
        startGate.set_value();QStringList failures;
        for(auto &worker:workers){const auto result=worker.get();if(!result.isEmpty())failures.append(result);}
        QVERIFY2(failures.isEmpty(),qPrintable(failures.join(QLatin1Char(';'))));
        QCOMPARE(completedCycles.load(),WorkerCount*CyclesPerWorker);
        const auto afterConcurrentReads=consumer.value()->loadPage(u"alarm-events-v1",source,100);QVERIFY(afterConcurrentReads);
        QCOMPARE(afterConcurrentReads.value().checkpoint.nextSequence,quint64(3));QCOMPARE(afterConcurrentReads.value().checkpoint.rowVersion,quint64(1));
        QCOMPARE(afterConcurrentReads.value().checkpoint.stateBytes,rebuilt.value().stateBytes);
        // A v24 anchor captures exact committed state. One point is active and
        // acknowledged; the other preserves a pending quality alarm and its
        // original received-time delay seed. No state is sampled after insert.
        auto pendingRule=rule();pendingRule.ruleId="rule-pending";pendingRule.ruleVersion="pending-version";
        pendingRule.pointId="point-2";pendingRule.bindingId="binding-2";pendingRule.kind=alarm::AlarmConditionKind::QualityAbnormal;
        pendingRule.activationDelayMillis=500;
        auto pendingCondition=QJsonDocument::fromJson(alarm::encodeAlarmRule(pendingRule)).object();
        for(const auto *field:{"projectId","configRevision","ruleId","nodeId","ruleVersion","pointId","bindingId","channelId"})pendingCondition.remove(field);
        QVERIFY(sql.prepare("INSERT INTO project_alarm_rules (revision_id,rule_id,node_id,rule_version,point_id,binding_id,channel_id,enabled,row_version,conditions_json) VALUES ('revision-1','rule-pending','node-1','pending-version','point-2','binding-2','channel-1',1,1,?)"));
        sql.addBindValue(QJsonDocument(pendingCondition).toJson(QJsonDocument::Compact));QVERIFY2(sql.exec(),qPrintable(sql.lastError().text()));
        auto frozenAnchor=record("checkpoint-anchor");frozenAnchor.rules={rule(),pendingRule};
        frozenAnchor.snapshot.points["point-1"].value=true;frozenAnchor.snapshot.points["point-2"].quality.validity=realtime::Validity::Bad;
        const QVector<alarm::AlarmRuntimeRecord> notCommitted{boundaryRuntime(rule(),frozenAnchor.snapshot),boundaryRuntime(pendingRule,frozenAnchor.snapshot)};
        const auto missingRuntime=repository->appendWithCheckpoints(frozenAnchor,notCommitted,{400,1});
        QVERIFY(!missingRuntime);QCOMPARE(missingRuntime.error().code,DbErrorCode::Conflict);
        auto runtimeRepository=MySqlAlarmRuntimeRepository::connect(config,{});QVERIFY(runtimeRepository);
        alarm::AlarmRuntimeProcessor::State machineState;alarm::AlarmRuntimeProcessor processor(*runtimeRepository.value(),machineState);
        const auto boundaryCommitted=processor.processBoundary(frozenAnchor.snapshot,frozenAnchor.rules);QVERIFY(boundaryCommitted);QCOMPARE(boundaryCommitted.value(),qsizetype(2));
        const auto activeState=runtimeRepository.value()->findState(rule());QVERIFY(activeState);QVERIFY(activeState.value());QVERIFY(activeState.value()->state.active);
        const auto ack=processor.acknowledge(rule(),{activeState.value()->state.occurrenceId,"operator-test","checkpoint-ack",{400,2}},activeState.value()->state.rowVersion,[]{return true;});
        QVERIFY2(ack,ack?"":qPrintable(ack.error().diagnosticCode));QVERIFY(ack.value().state.acknowledged);
        const auto capture=processor.captureBoundary(frozenAnchor.snapshot,frozenAnchor.rules);QVERIFY(capture);QCOMPARE(capture.value().size(),2);
        const auto captured=capture.value();const auto durableBefore=runtimeRepository.value()->listStates(u"anchor-project",u"revision-1",256);QVERIFY(durableBefore);
        QVector<QByteArray> beforeBytes;for(const auto &state:durableBefore.value())beforeBytes.append(alarm::encodeAlarmRuntimeRecord(state));
        const auto transitionsBefore=runtimeRepository.value()->listTransitions(u"anchor-project",u"revision-1",u"rule-1",100);QVERIFY(transitionsBefore);QCOMPARE(transitionsBefore.value().size(),1);
        auto missingCapture=captured;missingCapture.removeLast();QVERIFY(!repository->appendWithCheckpoints(frozenAnchor,missingCapture,{400,3}));
        auto excessive=captured;while(excessive.size()<=alarm::MaximumAlarmRecoveryCheckpoints)excessive.append(captured.first());
        const auto overCapacity=repository->appendWithCheckpoints(frozenAnchor,excessive,{400,3});QVERIFY(!overCapacity);QCOMPARE(overCapacity.error().code,DbErrorCode::InvalidData);
        auto missingRuleAnchor=frozenAnchor;missingRuleAnchor.rules={rule()};
        QVector<alarm::AlarmRuntimeRecord> onlyFirst;for(const auto &state:captured)if(state.rule.ruleId=="rule-1")onlyFirst.append(state);
        const auto missingRule=repository->appendWithCheckpoints(missingRuleAnchor,onlyFirst,{400,3});QVERIFY(!missingRule);QCOMPARE(missingRule.error().code,DbErrorCode::Conflict);
        auto wrongCursorSnapshot=frozenAnchor.snapshot;wrongCursorSnapshot.nextSequence--;
        auto badStates=captured;for(auto &state:badStates)if(state.rule.ruleId=="rule-pending")state=boundaryRuntime(pendingRule,wrongCursorSnapshot);
        const auto wrongCursor=repository->appendWithCheckpoints(frozenAnchor,badStates,{400,3});QVERIFY(!wrongCursor);QCOMPARE(wrongCursor.error().code,DbErrorCode::InvalidData);
        auto wrongRawSnapshot=frozenAnchor.snapshot;wrongRawSnapshot.points["point-2"].quality.raw->bits++;
        badStates=captured;for(auto &state:badStates)if(state.rule.ruleId=="rule-pending")state=boundaryRuntime(pendingRule,wrongRawSnapshot);
        const auto wrongRaw=repository->appendWithCheckpoints(frozenAnchor,badStates,{400,3});QVERIFY(!wrongRaw);QCOMPARE(wrongRaw.error().code,DbErrorCode::InvalidData);
        QVERIFY2(sql.exec("UPDATE alarm_runtime_states SET row_version=row_version+1 WHERE rule_id='rule-pending'"),qPrintable(sql.lastError().text()));
        const auto changedVersion=repository->appendWithCheckpoints(frozenAnchor,captured,{400,3});QVERIFY(!changedVersion);QCOMPARE(changedVersion.error().code,DbErrorCode::Conflict);
        QVERIFY2(sql.exec("UPDATE alarm_runtime_states SET row_version=row_version-1 WHERE rule_id='rule-pending'"),qPrintable(sql.lastError().text()));
        QVERIFY(sql.prepare("UPDATE alarm_runtime_states SET state_json=? WHERE rule_id='rule-pending'"));
        sql.addBindValue(alarm::encodeAlarmRuntimeRecord(boundaryRuntime(pendingRule,wrongRawSnapshot)));QVERIFY2(sql.exec(),qPrintable(sql.lastError().text()));
        const auto changedCheckpoint=repository->appendWithCheckpoints(frozenAnchor,captured,{400,3});QVERIFY(!changedCheckpoint);QCOMPARE(changedCheckpoint.error().code,DbErrorCode::Conflict);
        for(const auto &state:captured)if(state.rule.ruleId=="rule-pending") {
            QVERIFY(sql.prepare("UPDATE alarm_runtime_states SET state_json=? WHERE rule_id='rule-pending'"));
            sql.addBindValue(alarm::encodeAlarmRuntimeRecord(state));QVERIFY2(sql.exec(),qPrintable(sql.lastError().text()));
        }
        QVERIFY2(sql.exec("UPDATE projects SET active_revision_id='revision-2' WHERE project_id='anchor-project'"),qPrintable(sql.lastError().text()));
        const auto changedRevision=repository->appendWithCheckpoints(frozenAnchor,captured,{400,3});QVERIFY(!changedRevision);QCOMPARE(changedRevision.error().code,DbErrorCode::Conflict);
        QVERIFY2(sql.exec("UPDATE projects SET active_revision_id='revision-1' WHERE project_id='anchor-project'"),qPrintable(sql.lastError().text()));
        QVERIFY2(sql.exec("CREATE TRIGGER checkpoint_fault BEFORE INSERT ON alarm_recovery_checkpoints FOR EACH ROW SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='injected checkpoint fault'"),qPrintable(sql.lastError().text()));
        QVERIFY(!repository->appendWithCheckpoints(frozenAnchor,captured,{400,3}));
        QVERIFY2(sql.exec("SELECT (SELECT COUNT(*) FROM alarm_recovery_anchors WHERE anchor_id='checkpoint-anchor'),(SELECT COUNT(*) FROM alarm_recovery_checkpoints),(SELECT COUNT(*) FROM alarm_recovery_anchor_points p JOIN alarm_recovery_anchors a ON a.ordinal=p.anchor_ordinal WHERE a.anchor_id='checkpoint-anchor')"),qPrintable(sql.lastError().text()));
        QVERIFY(sql.next());QCOMPARE(sql.value(0).toInt(),0);QCOMPARE(sql.value(1).toInt(),0);QCOMPARE(sql.value(2).toInt(),0);sql.finish();
        QVERIFY2(sql.exec("DROP TRIGGER checkpoint_fault"),qPrintable(sql.lastError().text()));
        const auto checkpointStored=repository->appendWithCheckpoints(frozenAnchor,captured,{400,3});
        QVERIFY2(checkpointStored,checkpointStored?"":qPrintable(checkpointStored.error().diagnosticCode));
        const auto checkpointRetry=repository->appendWithCheckpoints(frozenAnchor,captured,{900,4});QVERIFY(checkpointRetry);QCOMPARE(checkpointRetry.value().ordinal,checkpointStored.value().ordinal);
        const auto ackEvidence=repository->checkpoints(u"anchor-project",u"point-1",checkpointStored.value().ordinal);QVERIFY(ackEvidence);QCOMPARE(ackEvidence.value().size(),1);
        const auto pendingEvidence=repository->checkpoints(u"anchor-project",u"point-2",checkpointStored.value().ordinal);QVERIFY(pendingEvidence);QCOMPARE(pendingEvidence.value().size(),1);
        const auto &ackRecord=ackEvidence.value().first(),&pendingRecord=pendingEvidence.value().first();
        QVERIFY(ackRecord.runtime.state.acknowledged);QCOMPARE(ackRecord.runtime.state.acknowledgedBy,QStringLiteral("operator-test"));
        QCOMPARE(ackRecord.runtime.state.acknowledgementId,QStringLiteral("checkpoint-ack"));QCOMPARE(ackRecord.capturedTime.seconds,qint64(400));QCOMPARE(ackRecord.capturedTime.nanos,quint32(3));
        QVERIFY(pendingRecord.runtime.state.pendingActive);QVERIFY(*pendingRecord.runtime.state.pendingActive);QVERIFY(pendingRecord.runtime.state.pendingSince);
        QCOMPARE(pendingRecord.runtime.state.pendingSince->seconds,qint64(100));QCOMPARE(pendingRecord.runtime.state.pendingSince->nanos,quint32(987654321));
        QCOMPARE(pendingRecord.runtime.state.lastSequence,quint64(3));QCOMPARE(pendingRecord.runtime.state.lastPoint->quality.raw->bits,quint64(0x1234));
        QCOMPARE(std::get<quint64>(pendingRecord.runtime.state.lastPoint->value),std::numeric_limits<quint64>::max()-2);
        const auto scopedView=repository->find(u"anchor-project",u"point-2",checkpointStored.value().ordinal);QVERIFY(scopedView);QVERIFY(scopedView.value());
        QVERIFY(alarm::validateAlarmRecoveryCheckpointRecord(pendingRecord,*scopedView.value()));
        const auto absentCheckpoints=repository->checkpoints(u"anchor-project",u"absent-point",checkpointStored.value().ordinal);QVERIFY(absentCheckpoints);QVERIFY(absentCheckpoints.value().isEmpty());
        const auto otherCheckpoints=repository->checkpoints(u"other-project",u"point-1",checkpointStored.value().ordinal);QVERIFY(otherCheckpoints);QVERIFY(otherCheckpoints.value().isEmpty());
        const auto oldCheckpoints=repository->checkpoints(u"anchor-project",u"point-1",persisted.value().ordinal);QVERIFY(oldCheckpoints);QVERIFY(oldCheckpoints.value().isEmpty());
        QVERIFY2(sql.exec("UPDATE projects SET active_revision_id='revision-2' WHERE project_id='anchor-project'"),qPrintable(sql.lastError().text()));
        const auto historicalRead=repository->checkpoints(u"anchor-project",u"point-1",checkpointStored.value().ordinal);QVERIFY(historicalRead);QCOMPARE(historicalRead.value().size(),1);
        QVERIFY2(sql.exec("UPDATE projects SET active_revision_id='revision-1' WHERE project_id='anchor-project'"),qPrintable(sql.lastError().text()));
        auto oldModeAnchor=frozenAnchor;oldModeAnchor.anchor.anchorId="checkpoint-legacy";
        const auto oldModeStored=repository->append(oldModeAnchor);QVERIFY(oldModeStored);
        const auto refusedBackfill=repository->appendWithCheckpoints(oldModeAnchor,captured,{400,3});QVERIFY(!refusedBackfill);QCOMPARE(refusedBackfill.error().code,DbErrorCode::Conflict);
        const auto legacyMissing=repository->checkpoints(u"anchor-project",u"point-1",oldModeStored.value().ordinal);QVERIFY(legacyMissing);QVERIFY(legacyMissing.value().isEmpty());
        for(const auto &evidence:{ackRecord,pendingRecord}) {
            const auto backup=project::AlarmRecoveryCheckpointPackageCodec::encode(evidence);QVERIFY(!backup.isEmpty());
            std::optional<alarm::AlarmRecoveryCheckpointRecord> decoded;
            QVERIFY(project::AlarmRecoveryCheckpointPackageCodec::decode(backup,project::ProjectPackageImportMode::BackupRestore,&decoded));QVERIFY(decoded);
            QCOMPARE(alarm::encodeAlarmRecoveryCheckpointRecord(*decoded),alarm::encodeAlarmRecoveryCheckpointRecord(evidence));
            QVERIFY(project::AlarmRecoveryCheckpointPackageCodec::decode(backup,project::ProjectPackageImportMode::ProjectImport,&decoded));QVERIFY(!decoded);
            QVERIFY(project::AlarmRecoveryCheckpointPackageCodec::decode(backup,project::ProjectPackageImportMode::Clone,&decoded));QVERIFY(!decoded);
        }
        QVERIFY2(sql.exec("UPDATE alarm_recovery_checkpoints SET record_sha256=UNHEX(REPEAT('00',32)) WHERE point_id='point-1'"),qPrintable(sql.lastError().text()));
        const auto corruptCheckpoint=repository->checkpoints(u"anchor-project",u"point-1",checkpointStored.value().ordinal);QVERIFY(!corruptCheckpoint);QCOMPARE(corruptCheckpoint.error().code,DbErrorCode::InvalidData);
        const auto otherPointUnaffected=repository->checkpoints(u"anchor-project",u"point-2",checkpointStored.value().ordinal);QVERIFY(otherPointUnaffected);QCOMPARE(otherPointUnaffected.value().size(),1);
        QVERIFY(sql.prepare("UPDATE alarm_recovery_checkpoints SET record_sha256=? WHERE checkpoint_id=?"));
        sql.addBindValue(QCryptographicHash::hash(alarm::encodeAlarmRecoveryCheckpointRecord(ackRecord),QCryptographicHash::Sha256));sql.addBindValue(ackRecord.checkpointId);QVERIFY2(sql.exec(),qPrintable(sql.lastError().text()));
        const auto durableAfter=runtimeRepository.value()->listStates(u"anchor-project",u"revision-1",256);QVERIFY(durableAfter);QVector<QByteArray> afterBytes;
        for(const auto &state:durableAfter.value())afterBytes.append(alarm::encodeAlarmRuntimeRecord(state));QCOMPARE(afterBytes,beforeBytes);
        const auto transitionsAfter=runtimeRepository.value()->listTransitions(u"anchor-project",u"revision-1",u"rule-1",100);QVERIFY(transitionsAfter);QCOMPARE(transitionsAfter.value().size(),transitionsBefore.value().size());
        const auto consumerAfterArchive=consumer.value()->loadPage(u"alarm-events-v1",source,100);QVERIFY(consumerAfterArchive);
        QCOMPARE(consumerAfterArchive.value().checkpoint.nextSequence,quint64(3));QCOMPARE(consumerAfterArchive.value().checkpoint.rowVersion,quint64(1));
        QCOMPARE(consumerAfterArchive.value().checkpoint.stateBytes,rebuilt.value().stateBytes);
        QVERIFY2(sql.exec("UPDATE alarm_recovery_anchor_points SET rules_json='[]' WHERE point_id='point-1'"),qPrintable(sql.lastError().text()));
        const auto corrupt=repository->query(u"anchor-project",u"point-1",100);QVERIFY(!corrupt);QCOMPARE(corrupt.error().code,DbErrorCode::InvalidData);
        const auto corruptExact=repository->find(u"anchor-project",u"point-1",pairedStart.value().ordinal);QVERIFY(!corruptExact);QCOMPARE(corruptExact.error().code,DbErrorCode::InvalidData);
        const auto corruptPair=repository->replayInputs(*startView.value(),*endView.value());QVERIFY(!corruptPair);QCOMPARE(corruptPair.error().code,DbErrorCode::InvalidData);
        const auto wrongThread=std::async(std::launch::async,[&repository]{return repository->query(u"anchor-project",u"point-1",100);}).get();
        QVERIFY(!wrongThread);QCOMPARE(wrongThread.error().code,DbErrorCode::ThreadViolation);repository.reset();fixture.close();
    }
    QSqlDatabase::removeDatabase(connectionName);
}
QTEST_GUILESS_MAIN(MySqlAlarmAnchorTest)
#include "test_mysql_alarm_anchor.moc"
