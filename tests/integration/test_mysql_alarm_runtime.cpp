#include "powercommscada/alarm/AlarmRuntimeProcessor.h"
#include "powercommscada/alarm/AlarmRuleRecord.h"
#include "powercommscada/persistence/mysql/MySqlAlarmRuleRepository.h"
#include "powercommscada/project/CalculationConfiguration.h"
#include <QJsonArray>
#include "powercommscada/persistence/mysql/MySqlAlarmRuntimeRepository.h"
#include "powercommscada/persistence/mysql/MySqlPointCheckpointRepository.h"
#include "powercommscada/persistence/mysql/MySqlMigrationRunner.h"
#include "powercommscada/persistence/mysql/MySqlMigrations.h"

#include <QSqlDatabase>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSqlError>
#include <QSqlQuery>
#include <QTest>
#include <future>
#include <atomic>
#include <limits>
#include <vector>

using namespace powercommscada;
using namespace persistence;
using namespace persistence::mysql;
namespace {
alarm::AlarmRule rule()
{
    alarm::AlarmRule r; r.projectId="alarm-project"; r.nodeId="node-1"; r.ruleId="rule-1";
    r.ruleVersion="version-1"; r.configRevision="revision-1"; r.pointId="point-1";
    r.bindingId="binding-1"; r.channelId="channel-1"; return r;
}
realtime::PointState point(bool value,qint64 second=100)
{
    realtime::PointState p; p.pointId="point-1"; p.bindingId="binding-1"; p.channelId="channel-1";
    p.sourceGeneration=7; p.value=value; p.quality.validity=realtime::Validity::Good;
    p.quality.freshness=realtime::Freshness::Fresh; p.quality.raw=realtime::RawQuality{"iec104",0x1234};
    p.sourceTime=realtime::SourceInstant{{99,123456789},realtime::TimePrecision::Nanosecond,false};
    p.receivedTime={second,999}; return p;
}
realtime::PointPartitionSnapshot snapshot()
{
    realtime::PointPartitionSnapshot s; s.identity={"alarm-project","node-1","instance-1","revision-1","stream-1"};
    s.snapshotId="snapshot-1"; s.sessionEpoch=1; s.nextSequence=1;
    s.points.insert("point-1",point(false)); s.sourceGenerations.insert("binding-1",7); return s;
}
realtime::PointPartitionBatch batch(quint64 sequence,bool value,qint64 second)
{ return {snapshot().identity,1,{{sequence,point(value,second)}}}; }
}
class MySqlAlarmRuntimeTest final : public QObject {
    Q_OBJECT
private slots:
    void atomicStateTransitionCasAuditRestoreAndPublishedGuard();
    void retainedPointHistoryAcrossRevisionsAndBoundedScan();
    void calculatedSourcesHaveNullAcquisitionIdentityAndAtomicTransitions();
    void boundedGroupsAreAtomicExactAndFencePublication();
    void orderedSequenceReceiptBindsEveryIntermediateWrite();
    void explicitMissingCoveragePersistsWithoutSamplesAndRestoresStale();
};
void MySqlAlarmRuntimeTest::atomicStateTransitionCasAuditRestoreAndPublishedGuard()
{
    const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if(!database.startsWith("powercommscada_alarm_runtime_")
        ||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)
        QSKIP("A disposable alarm-runtime MySQL database is required");
    MySqlProbeConfig config; config.host="127.0.0.1";
    config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));
    config.databaseName=database; config.username="root";
    const auto migrations=loadMySqlMigrations(); QVERIFY(migrations);
    MySqlMigrationOptions options; options.connection=config;options.connection.connectOptions="MYSQL_OPT_CONNECT_TIMEOUT=5;MYSQL_OPT_READ_TIMEOUT=60;MYSQL_OPT_WRITE_TIMEOUT=5"; options.actor="alarm-runtime-test"; options.backupConfirmed=true;
    const auto applied=MySqlMigrationRunner::apply(options,{},migrations.value());
    QVERIFY2(applied,applied?"":qPrintable(applied.error().diagnosticCode)); QCOMPARE(applied.value().versionAfter,migrations.value().constLast().logicalVersion);
    QVERIFY(MySqlMigrationRunner::apply(options,{},migrations.value()));
    const auto connectionName=QStringLiteral("alarm-runtime-fixture");
    {
        auto fixture=QSqlDatabase::addDatabase("QMYSQL",connectionName); fixture.setHostName(config.host);
        fixture.setPort(config.port); fixture.setDatabaseName(database); QVERIFY(fixture.open("root",{}));
        QSqlQuery sql(fixture);
        QVERIFY2(sql.exec("INSERT INTO projects VALUES ('alarm-project','告警回归','active','revision-1',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"),qPrintable(sql.lastError().text()));
        QVERIFY(sql.exec("INSERT INTO project_revisions (revision_id,project_id,based_on_revision_id,revision_number,revision_status,change_note,row_version,created_at,updated_at) VALUES ('revision-1','alarm-project',NULL,1,'published','fixture',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        QVERIFY(sql.prepare("INSERT INTO project_alarm_rules (revision_id,rule_id,node_id,rule_version,point_id,binding_id,channel_id,enabled,row_version,conditions_json) VALUES (?,?,?,?,?,?,?,?,?,?)"));
        sql.addBindValue("revision-1"); sql.addBindValue("rule-1"); sql.addBindValue("node-1"); sql.addBindValue("version-1");
        sql.addBindValue("point-1"); sql.addBindValue("binding-1"); sql.addBindValue("channel-1"); sql.addBindValue(1);
        auto conditions=QJsonDocument::fromJson(alarm::encodeAlarmRule(rule())).object();
        for(const auto &field:{"projectId","configRevision","ruleId","nodeId","ruleVersion","pointId","bindingId","channelId"}) conditions.remove(field);
        sql.addBindValue(1); sql.addBindValue(QJsonDocument(conditions).toJson(QJsonDocument::Compact)); QVERIFY(sql.exec());
        auto connected=MySqlAlarmRuntimeRepository::connect(config,{}); QVERIFY(connected); auto repository=connected.takeValue();
        alarm::AlarmRuntimeProcessor::State state; alarm::AlarmRuntimeProcessor processor(*repository,state);
        QVERIFY(processor.processBoundary(snapshot(),{rule()}));
        auto saved=repository->findState(rule()); QVERIFY(saved); QVERIFY(saved.value());
        QCOMPARE(saved.value()->state.rowVersion,quint64(1)); QVERIFY(saved.value()->state.synchronized);
        const auto initialStates=repository->listStates(u"alarm-project",u"revision-1",256); QVERIFY(initialStates);
        QCOMPARE(initialStates.value().size(),1); QCOMPARE(initialStates.value().first().rule.ruleId,QStringLiteral("rule-1"));
        const auto afterFirst=repository->listStates(u"alarm-project",u"revision-1",256,u"rule-1"); QVERIFY(afterFirst);
        QVERIFY(afterFirst.value().isEmpty());
        auto events=repository->listTransitions(u"alarm-project",u"revision-1",u"rule-1",100); QVERIFY(events); QVERIFY(events.value().isEmpty());
        // An immutable-transition write fails after the state update. The
        // enclosing transaction must roll back the state and in-memory gate.
        QVERIFY(sql.exec("CREATE TRIGGER alarm_transition_fault BEFORE INSERT ON alarm_transitions FOR EACH ROW SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='injected fault'"));
        const auto failed=processor.processBatch(batch(1,true,101),{rule()},{200,123}); QVERIFY(!failed);
        QCOMPARE(state.machines.begin()->second->state().rowVersion,quint64(1));
        saved=repository->findState(rule()); QVERIFY(saved); QCOMPARE(saved.value()->state.rowVersion,quint64(1)); QVERIFY(!saved.value()->state.active);
        events=repository->listTransitions(u"alarm-project",u"revision-1",u"rule-1",100); QVERIFY(events); QVERIFY(events.value().isEmpty());
        QVERIFY(sql.exec("DROP TRIGGER alarm_transition_fault"));
        QVERIFY(sql.exec("CREATE TRIGGER alarm_shared_audit_fault BEFORE INSERT ON iam_administration_audit FOR EACH ROW SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='injected shared audit failure'"));
        QVERIFY(!processor.processBatch(batch(1,true,101),{rule()},{200,123}));
        QCOMPARE(state.machines.begin()->second->state().rowVersion,quint64(1));
        saved=repository->findState(rule()); QVERIFY(saved); QCOMPARE(saved.value()->state.rowVersion,quint64(1)); QVERIFY(!saved.value()->state.active);
        events=repository->listTransitions(u"alarm-project",u"revision-1",u"rule-1",100); QVERIFY(events); QVERIFY(events.value().isEmpty());
        QVERIFY(sql.exec("SELECT COUNT(*) FROM iam_administration_audit WHERE module_id='alarm'")); QVERIFY(sql.next()); QCOMPARE(sql.value(0).toInt(),0); sql.finish();
        QVERIFY(sql.exec("DROP TRIGGER alarm_shared_audit_fault"));
        QVERIFY(processor.processBatch(batch(1,true,101),{rule()},{200,123}));
        saved=repository->findState(rule()); QVERIFY(saved); QVERIFY(saved.value()->state.active); QCOMPARE(saved.value()->state.rowVersion,quint64(2));
        events=repository->listTransitions(u"alarm-project",u"revision-1",u"rule-1",100); QVERIFY(events); QCOMPARE(events.value().size(),1);
        const auto activated=events.value().first(); QVERIFY(activated.ordinal>0);
        QCOMPARE(activated.transition.point.sourceTime->instant.nanos,quint32(123456789));
        QCOMPARE(activated.transition.point.quality.raw->bits,quint64(0x1234));
        QVERIFY(repository->replaceState(*saved.value(),1,activated.transition)); // identical retry
        QVERIFY(!repository->replaceState(*saved.value(),0,activated.transition));
        auto altered=activated.transition; altered.processedTime.nanos=124;
        QVERIFY(!repository->replaceState(*saved.value(),1,altered));
        alarm::AlarmStateMachine mismatch(rule()); QVERIFY(mismatch.restoreStale(saved.value()->checkpointBytes));
        const alarm::AlarmInput mismatchedInput{snapshot().identity,1,"mismatched-boundary",alarm::AlarmInputOrigin::Live,point(false,101)};
        const auto mismatchedCandidate=mismatch.prepareBoundary(mismatchedInput);
        const alarm::AlarmRuntimeRecord mismatchedRecord{rule(),mismatchedCandidate.state,mismatch.checkpoint(mismatchedCandidate)};
        QVERIFY(alarm::validateAlarmRuntimeRecord(mismatchedRecord));
        const auto mismatchRejected=repository->replaceState(mismatchedRecord,2,activated.transition); QVERIFY(!mismatchRejected);
        QCOMPARE(mismatchRejected.error().diagnosticCode,QStringLiteral("ALARM_TRANSITION_STATE_MISMATCH"));
        // A separately valid active candidate and activation event must also
        // agree with the locked prior state: active -> active cannot activate.
        const alarm::AlarmInput redundantInput{snapshot().identity,2,"redundant-boundary",alarm::AlarmInputOrigin::Live,point(true,102)};
        const auto redundantCandidate=mismatch.prepareBoundary(redundantInput);
        const alarm::AlarmRuntimeRecord redundantRecord{rule(),redundantCandidate.state,mismatch.checkpoint(redundantCandidate)};
        auto redundant=activated.transition; redundant.transitionId="redundant-transition"; redundant.inputId="redundant-input";
        redundant.sequence=2; redundant.point=point(true,102);
        QVERIFY(alarm::validateAlarmRuntimeRecord(redundantRecord)); QVERIFY(alarm::validateAlarmTransition(rule(),redundant));
        const auto redundantRejected=repository->replaceState(redundantRecord,2,redundant); QVERIFY(!redundantRejected);
        QCOMPARE(redundantRejected.error().diagnosticCode,QStringLiteral("ALARM_TRANSITION_PRIOR_STATE_MISMATCH"));
        saved=repository->findState(rule()); QVERIFY(saved); QCOMPARE(saved.value()->state.rowVersion,quint64(2));
        alarm::AlarmAcknowledgement ack{saved.value()->state.occurrenceId,"operator-1","ack-1",{300,456}};
        ack.auditContext.requestId="alarm-ack-request";
        ack.auditContext.sessionId="83111e8b-98f2-4a0f-a3b4-453cb72ab7b2";
        ack.auditContext.sourceId="http.test"; ack.auditContext.authzVersion=7;
        QVERIFY(processor.acknowledge(rule(),ack,2,[]{return true;}));
        QVERIFY(processor.acknowledge(rule(),ack,2,[]{return true;}));
        QVERIFY(sql.exec("SELECT request_id,session_id,source_id,authz_version FROM iam_administration_audit WHERE action='alarm.ack'"));
        QVERIFY(sql.next()); QCOMPARE(sql.value(0).toString(),ack.auditContext.requestId);
        QCOMPARE(sql.value(1).toString(),ack.auditContext.sessionId); QCOMPARE(sql.value(2).toString(),ack.auditContext.sourceId);
        QCOMPARE(sql.value(3).toULongLong(),ack.auditContext.authzVersion); QVERIFY(!sql.next()); sql.finish();
        events=repository->listTransitions(u"alarm-project",u"revision-1",u"rule-1",100,activated.ordinal); QVERIFY(events);
        QCOMPARE(events.value().size(),1); QCOMPARE(events.value().first().transition.kind,alarm::AlarmTransitionKind::Acknowledged);
        QCOMPARE(events.value().first().transition.operatorId,QStringLiteral("operator-1"));
        saved=repository->findState(rule());QVERIFY(saved);
        alarm::AlarmAcknowledgement shelving{saved.value()->state.occurrenceId,"operator-1","shelf-1",{350,0}};
        shelving.shelving=alarm::AlarmShelving{rule().ruleId,"shelf-1","operator-1",QStringLiteral("现场检修\n核验"),{350,0},{1250,0},ack.auditContext,true};
        QVERIFY(sql.exec("CREATE TRIGGER alarm_shelving_audit_fault BEFORE INSERT ON iam_administration_audit FOR EACH ROW SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='injected shelving audit failure'"));
        QVERIFY(!processor.acknowledge(rule(),shelving,saved.value()->state.rowVersion,[]{return true;}));
        const auto afterAuditFailure=repository->findState(rule());QVERIFY(afterAuditFailure);
        QCOMPARE(afterAuditFailure.value()->state.rowVersion,saved.value()->state.rowVersion);
        QVERIFY(!afterAuditFailure.value()->state.shelving);
        QVERIFY(sql.exec("DROP TRIGGER alarm_shelving_audit_fault"));
        const auto shelved=processor.acknowledge(rule(),shelving,saved.value()->state.rowVersion,[]{return true;});QVERIFY(shelved);
        QVERIFY(shelved.value().state.active);QVERIFY(shelved.value().state.acknowledged);QVERIFY(shelved.value().state.shelving);
        QVERIFY(processor.acknowledge(rule(),shelving,saved.value()->state.rowVersion,[]{return true;}));
        QVERIFY(sql.exec("SELECT COUNT(*) FROM iam_administration_audit WHERE action='alarm.shelve'"));QVERIFY(sql.next());QCOMPARE(sql.value(0).toInt(),1);sql.finish();
        repository.reset(); connected=MySqlAlarmRuntimeRepository::connect(config,{}); QVERIFY(connected); repository=connected.takeValue();
        alarm::AlarmRuntimeProcessor::State restarted; alarm::AlarmRuntimeProcessor restart(*repository,restarted);
        QVERIFY(!restart.processBatch(batch(2,false,102),{rule()},{400,0}));
        QVERIFY(restarted.machines.begin()->second->state().shelving);
        QCOMPARE(restarted.machines.begin()->second->state().shelving->operationId,QStringLiteral("shelf-1"));
        QVERIFY(restarted.machines.begin()->second->state().shelving->ruleScope);
        QVERIFY(restarted.machines.begin()->second->state().acknowledged); QVERIFY(!restarted.machines.begin()->second->state().synchronized);
        auto boundary=snapshot(); boundary.nextSequence=2; boundary.points["point-1"]=point(true,102);
        QVERIFY(restart.processBoundary(boundary,{rule()}));
        QVERIFY(restart.processBatch(batch(2,false,103),{rule()},{401,0}));
        saved=repository->findState(rule()); QVERIFY(saved); QVERIFY(!saved.value()->state.active); QVERIFY(saved.value()->state.acknowledged);
        const auto beforeVersion=saved.value()->state.rowVersion;
        QVERIFY(sql.exec("UPDATE project_alarm_rules SET enabled=0 WHERE revision_id='revision-1' AND rule_id='rule-1'"));
        QVERIFY(!restart.processBatch(batch(3,true,104),{rule()},{402,0}));
        saved=repository->findState(rule()); QVERIFY(saved); QCOMPARE(saved.value()->state.rowVersion,beforeVersion);
        QVERIFY(sql.exec("UPDATE project_alarm_rules SET enabled=1 WHERE revision_id='revision-1' AND rule_id='rule-1'"));
        QVERIFY(sql.exec("INSERT INTO project_revisions (revision_id,project_id,based_on_revision_id,revision_number,revision_status,change_note,row_version,created_at,updated_at) VALUES ('revision-2','alarm-project','revision-1',2,'published','new',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        QVERIFY(sql.exec("UPDATE projects SET active_revision_id='revision-2' WHERE project_id='alarm-project'"));
        QVERIFY(!restart.processBatch(batch(3,true,104),{rule()},{402,0}));
        saved=repository->findState(rule()); QVERIFY(saved); QCOMPARE(saved.value()->state.rowVersion,beforeVersion);
        QVERIFY(restart.markStale(u"alarm-project",u"node-1")); // retired revision's CAS conflicts are harmless
        const auto wrongThread=std::async(std::launch::async,[&repository]{return repository->findState(rule());}).get();
        QVERIFY(!wrongThread); QCOMPARE(wrongThread.error().code,DbErrorCode::ThreadViolation);
        repository.reset(); fixture.close();
    }
    QSqlDatabase::removeDatabase(connectionName);
}
void MySqlAlarmRuntimeTest::retainedPointHistoryAcrossRevisionsAndBoundedScan()
{
    const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if(!database.startsWith("powercommscada_alarm_runtime_")
        ||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)
        QSKIP("A disposable alarm-runtime MySQL database is required");
    MySqlProbeConfig config; config.host="127.0.0.1";
    config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));
    config.databaseName=database; config.username="root";
    const auto migrations=loadMySqlMigrations(); QVERIFY(migrations);
    MySqlMigrationOptions options; options.connection=config;options.connection.connectOptions="MYSQL_OPT_CONNECT_TIMEOUT=5;MYSQL_OPT_READ_TIMEOUT=60;MYSQL_OPT_WRITE_TIMEOUT=5"; options.actor="alarm-history-test"; options.backupConfirmed=true;
    const auto applied=MySqlMigrationRunner::apply(options,{},migrations.value());
    QVERIFY2(applied,applied?"":qPrintable(applied.error().diagnosticCode)); QCOMPARE(applied.value().versionAfter,migrations.value().constLast().logicalVersion);
    const auto connectionName=QStringLiteral("alarm-history-fixture");
    {
        auto fixture=QSqlDatabase::addDatabase("QMYSQL",connectionName); fixture.setHostName(config.host);
        fixture.setPort(config.port); fixture.setDatabaseName(database); QVERIFY(fixture.open("root",{}));
        QSqlQuery sql(fixture);
        QVERIFY2(sql.exec("INSERT INTO projects VALUES ('history-project','历史回归','active','history-revision-2',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6)),('history-other','其他工程','active','history-revision-other',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"),qPrintable(sql.lastError().text()));
        QVERIFY2(sql.exec("INSERT INTO project_revisions (revision_id,project_id,based_on_revision_id,revision_number,revision_status,change_note,row_version,created_at,updated_at) VALUES ('history-revision-1','history-project',NULL,1,'published','fixture',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6)),('history-revision-2','history-project','history-revision-1',2,'published','fixture',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6)),('history-revision-draft','history-project','history-revision-2',3,'draft','fixture',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6)),('history-revision-other','history-other',NULL,1,'published','fixture',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"),qPrintable(sql.lastError().text()));
        auto first=rule(); first.projectId="history-project"; first.configRevision="history-revision-1";
        auto second=first; second.configRevision="history-revision-2"; second.ruleVersion="version-2";
        auto otherPoint=first; otherPoint.ruleId="rule-other"; otherPoint.pointId="point-other";
        auto draft=first; draft.configRevision="history-revision-draft";
        auto otherProject=first; otherProject.projectId="history-other"; otherProject.configRevision="history-revision-other";
        const auto conditionsOf=[](const alarm::AlarmRule &item) {
            auto object=QJsonDocument::fromJson(alarm::encodeAlarmRule(item)).object();
            for(const auto &field:{"projectId","configRevision","ruleId","nodeId","ruleVersion","pointId","bindingId","channelId"}) object.remove(field);
            return QJsonDocument(object).toJson(QJsonDocument::Compact);
        };
        const auto appendRule=[&fixture,&conditionsOf](const alarm::AlarmRule &item) {
            QSqlQuery insert(fixture);
            insert.prepare("INSERT INTO project_alarm_rules (revision_id,rule_id,node_id,rule_version,point_id,binding_id,channel_id,enabled,row_version,conditions_json) VALUES (?,?,?,?,?,?,?,?,?,?)");
            insert.addBindValue(item.configRevision); insert.addBindValue(item.ruleId); insert.addBindValue(item.nodeId);
            insert.addBindValue(item.ruleVersion); insert.addBindValue(item.pointId); insert.addBindValue(item.bindingId);
            insert.addBindValue(item.channelId); insert.addBindValue(1); insert.addBindValue(1); insert.addBindValue(conditionsOf(item));
            return insert.exec();
        };
        for(const auto &item:{first,second,otherPoint,draft,otherProject}) QVERIFY(appendRule(item));
        const auto makeRecord=[](const alarm::AlarmRule &item,const QString &tag,
            alarm::AlarmTransitionKind kind,qint64 processed,qint64 received) {
            alarm::AlarmTransitionRecord record; record.rule=item; auto &event=record.transition;
            event.transitionId=tag; event.occurrenceId="occurrence-"+tag; event.inputId="input-"+tag;
            event.projectId=item.projectId; event.configRevision=item.configRevision; event.ruleId=item.ruleId;
            event.ruleVersion=item.ruleVersion; event.pointId=item.pointId; event.kind=kind; event.sequence=1;
            event.identity={item.projectId,item.nodeId,"instance-history",item.configRevision,"stream-history"};
            event.point=point(kind!=alarm::AlarmTransitionKind::Recovered,received); event.point.pointId=item.pointId;
            event.processedTime={processed,123};
            if(kind==alarm::AlarmTransitionKind::Acknowledged) event.operatorId="operator-history";
            return record;
        };
        const auto append=[&fixture](const alarm::AlarmTransitionRecord &record) {
            const auto bytes=alarm::encodeAlarmTransitionRecord(record);
            if(bytes.isEmpty()) return false;
            QSqlQuery insert(fixture);
            insert.prepare("INSERT INTO alarm_transitions (transition_id,project_id,config_revision,rule_id,transition_json) VALUES (?,?,?,?,?)");
            insert.addBindValue(record.transition.transitionId); insert.addBindValue(record.rule.projectId);
            insert.addBindValue(record.rule.configRevision); insert.addBindValue(record.rule.ruleId); insert.addBindValue(bytes);
            return insert.exec();
        };
        const auto activation=makeRecord(first,"history-activate-1",alarm::AlarmTransitionKind::Activated,200,101);
        QVERIFY(append(activation));
        QVERIFY(append(makeRecord(otherPoint,"history-other-point",alarm::AlarmTransitionKind::Activated,200,101)));
        QVERIFY(append(makeRecord(first,"history-ack-1",alarm::AlarmTransitionKind::Acknowledged,300,101)));
        QVERIFY(append(makeRecord(draft,"history-draft",alarm::AlarmTransitionKind::Activated,200,101)));
        QVERIFY(append(makeRecord(first,"history-recover-1",alarm::AlarmTransitionKind::Recovered,401,103)));
        QVERIFY(append(makeRecord(second,"history-activate-2",alarm::AlarmTransitionKind::Activated,200,102)));
        QVERIFY(append(makeRecord(otherProject,"history-other-project",alarm::AlarmTransitionKind::Activated,200,101)));
        QVERIFY(append(makeRecord(second,"history-ack-2",alarm::AlarmTransitionKind::Acknowledged,301,102)));
        // Historical reads retain the old published rule even if it is no
        // longer enabled in the active revision's runtime selection.
        QVERIFY(sql.exec("UPDATE project_alarm_rules SET enabled=0 WHERE revision_id='history-revision-1' AND rule_id='rule-1'"));
        auto connected=MySqlAlarmRuntimeRepository::connect(config,{}); QVERIFY(connected); auto repository=connected.takeValue();
        alarm::AlarmTransitionQuery query; query.projectId="history-project"; query.pointId="point-1";
        query.from={0,0}; query.through={1000,0};
        auto page=repository->queryTransitions(query); QVERIFY2(page,page?"":qPrintable(page.error().diagnosticCode));
        QCOMPARE(page.value().records.size(),5); QCOMPARE(page.value().scannedCount,5); QVERIFY(!page.value().nextAfterOrdinal);
        const auto baseRecords=page.value().records;
        QCOMPARE(baseRecords.first().rule.configRevision,first.configRevision);
        QCOMPARE(baseRecords.last().rule.configRevision,second.configRevision);
        QCOMPARE(baseRecords.first().transition.point.quality.raw->bits,quint64(0x1234));
        QCOMPARE(baseRecords.first().transition.point.sourceTime->instant.nanos,quint32(123456789));
        QCOMPARE(baseRecords[1].transition.operatorId,QStringLiteral("operator-history"));
        const auto baseThrough=page.value().scannedThroughOrdinal;
        auto filtered=query; filtered.configRevision=first.configRevision;
        page=repository->queryTransitions(filtered); QVERIFY(page); QCOMPARE(page.value().records.size(),3);
        filtered=query; filtered.ruleId="rule-other";
        page=repository->queryTransitions(filtered); QVERIFY(page); QCOMPARE(page.value().scannedCount,0); QVERIFY(page.value().records.isEmpty());
        filtered=query; filtered.kind=alarm::AlarmTransitionKind::Acknowledged;
        page=repository->queryTransitions(filtered); QVERIFY(page); QCOMPARE(page.value().records.size(),2); QCOMPARE(page.value().scannedCount,5);
        filtered=query; filtered.from={200,123}; filtered.through={200,124};
        page=repository->queryTransitions(filtered); QVERIFY(page); QCOMPARE(page.value().records.size(),2);
        filtered=query; filtered.from={300,0}; filtered.through={301,0};
        page=repository->queryTransitions(filtered); QVERIFY(page); QCOMPARE(page.value().records.size(),1);
        QCOMPARE(page.value().records.first().transition.kind,alarm::AlarmTransitionKind::Acknowledged);
        filtered.timeBasis=alarm::AlarmHistoryTimeBasis::Received;
        page=repository->queryTransitions(filtered); QVERIFY(page); QVERIFY(page.value().records.isEmpty());
        filtered.from={101,999}; filtered.through={102,0};
        page=repository->queryTransitions(filtered); QVERIFY(page); QCOMPARE(page.value().records.size(),2);
        // Equal timestamps use the immutable ordinal, including confirmation
        // whose retained input timestamp differs from its processing time.
        filtered=query; filtered.limit=1; QVector<quint64> ordinals;
        for(int index=0;index<5;++index) {
            page=repository->queryTransitions(filtered); QVERIFY(page); QCOMPARE(page.value().records.size(),1);
            ordinals.append(page.value().records.first().ordinal);
            if(index<4) { QVERIFY(page.value().nextAfterOrdinal); filtered.afterOrdinal=*page.value().nextAfterOrdinal; }
            else QVERIFY(!page.value().nextAfterOrdinal);
        }
        for(int index=0;index<ordinals.size();++index) QCOMPARE(ordinals[index],baseRecords[index].ordinal);
        auto invalid=query; invalid.afterOrdinal=std::numeric_limits<quint64>::max();
        auto rejected=repository->queryTransitions(invalid); QVERIFY(!rejected); QCOMPARE(rejected.error().code,DbErrorCode::InvalidData);
        const auto wrongThread=std::async(std::launch::async,[&repository,&query]{return repository->queryTransitions(query);}).get();
        QVERIFY(!wrongThread); QCOMPARE(wrongThread.error().code,DbErrorCode::ThreadViolation);
        // Sparse matches must return a continuation even when a bounded scan
        // contains no output. Intervening other-point records are not counted.
        for(int index=0;index<258;++index) {
            QVERIFY(append(makeRecord(first,QStringLiteral("history-scan-%1").arg(index),alarm::AlarmTransitionKind::Activated,2000,2000)));
            if(index==100) QVERIFY(append(makeRecord(otherPoint,"history-scan-other",alarm::AlarmTransitionKind::Activated,2000,2000)));
        }
        filtered=query; filtered.afterOrdinal=baseThrough;
        page=repository->queryTransitions(filtered); QVERIFY(page); QVERIFY(page.value().records.isEmpty());
        QCOMPARE(page.value().scannedCount,alarm::MaximumAlarmHistoryScanRows); QVERIFY(page.value().nextAfterOrdinal);
        QCOMPARE(*page.value().nextAfterOrdinal,page.value().scannedThroughOrdinal);
        filtered.afterOrdinal=*page.value().nextAfterOrdinal;
        page=repository->queryTransitions(filtered); QVERIFY(page); QCOMPARE(page.value().scannedCount,2);
        QVERIFY(page.value().records.isEmpty()); QVERIFY(!page.value().nextAfterOrdinal);
        // One database snapshot spans filtered empty pages and excludes a
        // concurrently committed matching event from the second connection.
        int checks=0; bool appended=false;
        auto snapshot=repository->exportTransitions(query,[&] {
            if (++checks==3) appended=append(makeRecord(first,"concurrent-export",alarm::AlarmTransitionKind::Activated,200,101));
            return true;
        });
        QVERIFY2(snapshot,snapshot?"":qPrintable(snapshot.error().diagnosticCode)); QVERIFY(appended);
        auto exported=alarm::encodeAlarmTransitionSnapshotJson(query,snapshot.value());
        QCOMPARE(exported.value("recordCount").toInt(),5);
        QCOMPARE(exported.value("scannedCount").toInt(),263);
        QCOMPARE(snapshot.value().pages.size(),2);
        QVERIFY(snapshot.value().pages.last().records.isEmpty());
        snapshot=repository->exportTransitions(query,[]{return true;}); QVERIFY(snapshot);
        QCOMPARE(alarm::encodeAlarmTransitionSnapshotJson(query,snapshot.value()).value("recordCount").toInt(),6);
        auto broad=query;broad.through={3000,0};
        snapshot=repository->exportTransitions(broad,[]{return true;});QVERIFY(snapshot);
        QCOMPARE(snapshot.value().pages.size(),3);
        QCOMPARE(alarm::encodeAlarmTransitionSnapshotJson(broad,snapshot.value()).value("recordCount").toInt(),264);
        checks=0;snapshot=repository->exportTransitions(query,[&]{return ++checks<3;});
        QVERIFY(!snapshot);QCOMPARE(snapshot.error().code,DbErrorCode::PermissionDenied);
        // Aborted export releases the transaction; a new export succeeds.
        QVERIFY(repository->exportTransitions(query,[]{return true;}));
        QVERIFY(!repository->exportTransitions(query,{}));
        // A self-consistent payload altered away from its original published
        // rule must fail closed; query cannot trust only JSON point IDs.
        auto forged=activation; forged.rule.booleanValue=false; forged.transition.point.value=false;
        const auto forgedBytes=alarm::encodeAlarmTransitionRecord(forged); QVERIFY(!forgedBytes.isEmpty());
        sql.prepare("UPDATE alarm_transitions SET transition_json=? WHERE transition_id=?");
        sql.addBindValue(forgedBytes); sql.addBindValue(activation.transition.transitionId); QVERIFY(sql.exec());
        rejected=repository->queryTransitions(query); QVERIFY(!rejected); QCOMPARE(rejected.error().code,DbErrorCode::InvalidData);
        snapshot=repository->exportTransitions(query,[]{return true;});QVERIFY(!snapshot);QCOMPARE(snapshot.error().code,DbErrorCode::InvalidData);
        sql.prepare("UPDATE alarm_transitions SET transition_json=? WHERE transition_id=?");
        sql.addBindValue(alarm::encodeAlarmTransitionRecord(activation)); sql.addBindValue(activation.transition.transitionId); QVERIFY(sql.exec());
        QVERIFY(sql.exec("SELECT (SELECT COUNT(*) FROM alarm_runtime_states),(SELECT COUNT(*) FROM alarm_transitions)")); QVERIFY(sql.next());
        const auto statesBefore=sql.value(0).toULongLong(),transitionsBefore=sql.value(1).toULongLong(); sql.finish();
        QVERIFY(repository->queryTransitions(query));
        QVERIFY(sql.exec("SELECT (SELECT COUNT(*) FROM alarm_runtime_states),(SELECT COUNT(*) FROM alarm_transitions)")); QVERIFY(sql.next());
        QCOMPARE(sql.value(0).toULongLong(),statesBefore); QCOMPARE(sql.value(1).toULongLong(),transitionsBefore); sql.finish();
        QVERIFY(sql.exec("SHOW INDEX FROM alarm_transitions WHERE Key_name='idx_alarm_transition_project_ordinal'"));
        int indexedColumns=0; while(sql.next()) ++indexedColumns; QCOMPARE(indexedColumns,4);
        repository.reset(); fixture.close();
    }
    QSqlDatabase::removeDatabase(connectionName);
}
void MySqlAlarmRuntimeTest::calculatedSourcesHaveNullAcquisitionIdentityAndAtomicTransitions()
{
    const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");if(!database.startsWith("powercommscada_alarm_runtime_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)QSKIP("A disposable alarm-runtime MySQL database is required");
    MySqlProbeConfig db;db.host="127.0.0.1";db.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));db.databaseName=database;db.username="root";
    const auto migrations=loadMySqlMigrations();QVERIFY(migrations);MySqlMigrationOptions options;options.connection=db;options.connection.connectOptions="MYSQL_OPT_CONNECT_TIMEOUT=5;MYSQL_OPT_READ_TIMEOUT=60;MYSQL_OPT_WRITE_TIMEOUT=5";options.actor="calculated-alarm-test";options.backupConfirmed=true;QVERIFY(MySqlMigrationRunner::apply(options,{},migrations.value()));
    const QString connectionName="calculated-alarm-fixture";
    {auto fixture=QSqlDatabase::addDatabase("QMYSQL",connectionName);fixture.setHostName(db.host);fixture.setPort(db.port);fixture.setDatabaseName(database);QVERIFY(fixture.open("root",{}));QSqlQuery sql(fixture);
        QVERIFY(sql.exec("INSERT INTO projects VALUES ('calculated-project','center alarms','pending_activation',NULL,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        QVERIFY(sql.exec("INSERT INTO project_revisions(revision_id,project_id,based_on_revision_id,revision_number,revision_status,change_note,row_version,created_at,updated_at) VALUES ('calculated-revision','calculated-project',NULL,1,'draft','fixture',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        project::CalculationConfiguration config;config.projectId="calculated-project";config.revisionId="calculated-revision";
        for(int i=0;i<3;++i){rules::CalculationDefinition d;d.pointId=QStringLiteral("central-%1").arg(i);d.valueType=i==0?rules::CalculationValueType::Boolean:i==1?rules::CalculationValueType::Int64:rules::CalculationValueType::Float64;d.maxSkewMillis=100;const auto input=QStringLiteral("input-%1").arg(i);d.inputs.append({input,"real-node",d.valueType,"",1000});d.expression={{"op","ref"},{"pointId",input}};config.definitions.append(d);
            for(const auto &point:{d.pointId,input}){sql.prepare("INSERT INTO logical_points(revision_id,point_id,point_type,point_name,unit,row_version,created_at,updated_at) VALUES ('calculated-revision',?,?,?,'',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))");sql.addBindValue(point);sql.addBindValue(i==0?"single_point":"analog");sql.addBindValue(point);QVERIFY(sql.exec());}}
        sql.prepare("INSERT INTO project_calculation_configs(revision_id,row_version,configuration_json) VALUES ('calculated-revision',1,?)");sql.addBindValue(project::encodeCalculationConfiguration(config));QVERIFY(sql.exec());
        const auto metadata=rules::Calculations::evaluate(config,{},0,{});auto ruleRepo=MySqlAlarmRuleRepository::connect(db,{});QVERIFY(ruleRepo);QVector<alarm::AlarmRule> rules;
        quint64 revisionVersion=1;
        for(int i=0;i<3;++i){alarm::AlarmRule r;r.projectId=config.projectId;r.configRevision=config.revisionId;r.ruleId=QStringLiteral("calculated-rule-%1").arg(i);r.ruleVersion="v1";r.pointId=config.definitions[i].pointId;r.severity="warning";r.guidance=QStringLiteral("");r.kind=i==0?alarm::AlarmConditionKind::BooleanEquals:i==1?alarm::AlarmConditionKind::IntegerHigh:alarm::AlarmConditionKind::AnalogHigh;r.threshold=i==1?9007199254740992.0:i==2?10.0:0.0;r.calculation=alarm::AlarmRule::CalculationSource{metadata[r.pointId].definitionSha256,{QStringLiteral("input-%1").arg(i)}};
            alarm::AlarmRuleRecord record{r,true,1};auto saved=ruleRepo.value()->saveDraft(record,0,revisionVersion);QVERIFY2(saved,saved?"":qPrintable(saved.error().diagnosticCode));revisionVersion=saved.value().revisionRowVersion;rules.append(r);
            auto invalid=record;invalid.rule.calculation->definitionSha256=QString(64,'0');auto rejected=ruleRepo.value()->saveDraft(invalid,1,revisionVersion);QVERIFY(!rejected);QCOMPARE(rejected.error().diagnosticCode,QStringLiteral("CALCULATED_ALARM_DEFINITION_CHANGED"));}
        QVERIFY(sql.exec("SELECT COUNT(*) FROM project_alarm_rules WHERE revision_id='calculated-revision' AND node_id IS NULL AND binding_id IS NULL AND channel_id IS NULL"));QVERIFY(sql.next());QCOMPARE(sql.value(0).toInt(),3);sql.finish();
        QVERIFY(sql.exec("UPDATE project_revisions SET revision_status='published' WHERE revision_id='calculated-revision'"));QVERIFY(sql.exec("UPDATE projects SET project_status='active',active_revision_id='calculated-revision' WHERE project_id='calculated-project'"));
        auto runtime=MySqlAlarmRuntimeRepository::connect(db,{});QVERIFY(runtime);
        const QJsonObject quality{{"validity","good"},{"freshness","fresh"},{"test",false},{"substituted",false},{"raw",QJsonValue::Null}};
        for(int i=0;i<rules.size();++i){const auto &r=rules[i];alarm::AlarmStateMachine machine(r);
            const auto observation=[&](quint64 sequence,bool active){QJsonObject value;if(i==0)value={{"kind","singlePoint"},{"value",active}};else if(i==1)value={{"kind","int64"},{"value",active?"9007199254740993":"9007199254740991"}};else value={{"kind","float64"},{"value",active?11.0:9.0}};
                return QJsonObject{{"schemaVersion",1},{"sourceKind","calculated"},{"projectId",r.projectId},{"configRevision",r.configRevision},{"pointId",r.pointId},{"definitionSha256",r.calculation->definitionSha256},{"executionId","center-execution"},{"sequence",QString::number(sequence)},{"availability","current"},{"value",value},{"quality",quality},{"sourceTime",QJsonValue::Null},{"calculatedAt",QJsonObject{{"seconds",QString::number(100+sequence)},{"nanos",99}}},{"dependencies",QJsonArray{r.calculation->dependencies[0]}},{"evidence",QJsonArray{}},{"errorCode",""}};};
            auto prepared=machine.prepareCalculated(observation(1,false),{200,0},true);alarm::AlarmRuntimeRecord candidate{r,prepared.state,machine.checkpoint(prepared)};QVERIFY(runtime.value()->replaceState(candidate,0,{}));QVERIFY(machine.commit(prepared));
            prepared=machine.prepareCalculated(observation(2,true),{201,0});QVERIFY(prepared.transition);candidate={r,prepared.state,machine.checkpoint(prepared)};
            auto refused=runtime.value()->replaceStateGuarded(candidate,1,prepared.transition,[]{return false;});QVERIFY(!refused);auto before=runtime.value()->findState(r);QVERIFY(before&&before.value());QCOMPARE(before.value()->state.rowVersion,quint64(1));QVERIFY(!before.value()->state.active);
            QVERIFY(runtime.value()->replaceStateGuarded(candidate,1,prepared.transition,[]{return true;}));QVERIFY(runtime.value()->replaceState(candidate,1,prepared.transition));QVERIFY(machine.commit(prepared));
            alarm::AlarmAcknowledgement ack{machine.state().occurrenceId,"operator","calculated-ack-"+QString::number(i),{202,0}};prepared=machine.prepareAcknowledgement(ack);candidate={r,prepared.state,machine.checkpoint(prepared)};QVERIFY(runtime.value()->replaceState(candidate,2,prepared.transition));QVERIFY(machine.commit(prepared));
            prepared=machine.prepareCalculated(observation(3,false),{203,0});QVERIFY(prepared.transition);candidate={r,prepared.state,machine.checkpoint(prepared)};QVERIFY(runtime.value()->replaceState(candidate,3,prepared.transition));QVERIFY(machine.commit(prepared));QVERIFY(machine.state().acknowledged);
            auto rows=runtime.value()->listTransitions(r.projectId,r.configRevision,r.ruleId,100);QVERIFY(rows);QCOMPARE(rows.value().size(),3);QVERIFY(rows.value()[0].transition.calculationEvidence);QVERIFY(rows.value()[0].transition.identity.nodeId.isEmpty());
            alarm::AlarmTransitionQuery query;query.projectId=r.projectId;query.pointId=r.pointId;query.from={100,0};query.through={300,0};query.limit=100;auto historical=runtime.value()->queryTransitions(query);QVERIFY2(historical,historical?"":qPrintable(historical.error().diagnosticCode));QCOMPARE(historical.value().records.size(),3);QVERIFY(runtime.value()->exportTransitions(query,[]{return true;}));
            auto stored=runtime.value()->findState(r);QVERIFY(stored&&stored.value());alarm::AlarmStateMachine restarted(r);QVERIFY(restarted.restoreStale(stored.value()->checkpointBytes));QVERIFY(!restarted.state().synchronized);
        }
        fixture.close();
    }QSqlDatabase::removeDatabase(connectionName);
}
void MySqlAlarmRuntimeTest::boundedGroupsAreAtomicExactAndFencePublication()
{
    const auto database = qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if (!database.startsWith("powercommscada_alarm_runtime_")
        || qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION") != 1)
        QSKIP("A disposable alarm-runtime MySQL database is required");
    MySqlProbeConfig config; config.host="127.0.0.1"; config.username="root"; config.databaseName=database;
    config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));
    config.connectOptions="MYSQL_OPT_CONNECT_TIMEOUT=5;MYSQL_OPT_READ_TIMEOUT=15;MYSQL_OPT_WRITE_TIMEOUT=5";
    const auto migrations=loadMySqlMigrations(); QVERIFY(migrations);
    MySqlMigrationOptions options; options.connection=config; options.actor="alarm-group-test"; options.backupConfirmed=true;
    QVERIFY(MySqlMigrationRunner::apply(options,{},migrations.value()));
    const QString name="alarm-group-fixture";
    {
        auto fixture=QSqlDatabase::addDatabase("QMYSQL",name); fixture.setHostName(config.host);
        fixture.setPort(config.port); fixture.setDatabaseName(database); QVERIFY(fixture.open("root",{}));
        QSqlQuery sql(fixture);
        QVERIFY(sql.exec("INSERT INTO projects VALUES ('alarm-group-project','group','active','alarm-group-revision',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        QVERIFY(sql.exec("INSERT INTO project_revisions (revision_id,project_id,based_on_revision_id,revision_number,revision_status,change_note,row_version,created_at,updated_at) VALUES ('alarm-group-revision','alarm-group-project',NULL,1,'published','fixture',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6)),('alarm-group-next','alarm-group-project','alarm-group-revision',2,'published','fixture',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        QVector<alarm::AlarmRule> rules;
        std::vector<std::unique_ptr<alarm::AlarmStateMachine>> machines;
        QVector<alarm::AlarmRuntimeWrite> baselines, activations;
        auto identity=snapshot().identity; identity.projectId="alarm-group-project"; identity.configRevision="alarm-group-revision";
        for (int index=0; index<32; ++index) {
            auto r=rule(); r.projectId=identity.projectId; r.configRevision=identity.configRevision;
            r.ruleId=QStringLiteral("group-rule-%1").arg(index); rules.append(r);
            auto conditions=QJsonDocument::fromJson(alarm::encodeAlarmRule(r)).object();
            for (const auto field:{"projectId","configRevision","ruleId","nodeId","ruleVersion","pointId","bindingId","channelId"}) conditions.remove(field);
            sql.prepare("INSERT INTO project_alarm_rules (revision_id,rule_id,node_id,rule_version,point_id,binding_id,channel_id,enabled,row_version,conditions_json) VALUES (?,?,?,?,?,?,?,1,1,?)");
            sql.addBindValue(r.configRevision); sql.addBindValue(r.ruleId); sql.addBindValue(r.nodeId); sql.addBindValue(r.ruleVersion);
            sql.addBindValue(r.pointId); sql.addBindValue(r.bindingId); sql.addBindValue(r.channelId);
            sql.addBindValue(QJsonDocument(conditions).toJson(QJsonDocument::Compact)); QVERIFY(sql.exec());
            auto machine=std::make_unique<alarm::AlarmStateMachine>(r);
            auto prepared=machine->prepareBoundary({identity,0,"group-boundary",alarm::AlarmInputOrigin::Live,point(false)});
            baselines.append({{r,prepared.state,machine->checkpoint(prepared)},prepared.expectedRowVersion,prepared.transition});
            QVERIFY(machine->commit(prepared));
            prepared=machine->prepareLive({identity,1,"group-activate",alarm::AlarmInputOrigin::Live,point(true,101)},{200,123});
            QVERIFY(prepared.transition);
            activations.append({{r,prepared.state,machine->checkpoint(prepared)},prepared.expectedRowVersion,prepared.transition});
            QVERIFY(machine->commit(prepared)); machines.push_back(std::move(machine));
        }
        auto connected=MySqlAlarmRuntimeRepository::connect(config,{}); QVERIFY(connected); auto repository=connected.takeValue();
        QCOMPARE(repository->maximumAtomicWrites(),qsizetype(32));
        QVERIFY(!repository->replaceStatesGuarded({}));
        QVector<alarm::AlarmRuntimeWrite> oversized(33,baselines.first());
        auto refused=repository->replaceStatesGuarded(oversized); QVERIFY(!refused);
        QCOMPARE(refused.error().diagnosticCode,QStringLiteral("ALARM_ATOMIC_GROUP_LIMIT"));
        refused=repository->replaceStatesGuarded({baselines[0],baselines[0]}); QVERIFY(!refused);
        QCOMPARE(refused.error().diagnosticCode,QStringLiteral("ALARM_ATOMIC_GROUP_DUPLICATE_RULE"));
        auto mixed=baselines; mixed[1].candidate.rule.projectId="another-project";
        QVERIFY(!repository->replaceStatesGuarded(mixed));
        QVERIFY(repository->replaceStatesGuarded(baselines));
        const auto versionsAre=[&](quint64 version) {
            for (const auto &r:rules) { auto saved=repository->findState(r); if (!saved || !saved.value() || saved.value()->state.rowVersion!=version) return false; }
            return true;
        };
        const auto count=[&](const QString &table) {
            QSqlQuery query(fixture);
            if (!query.exec("SELECT COUNT(*) FROM "+table+" WHERE project_id='alarm-group-project'") || !query.next()) return -1;
            return query.value(0).toInt();
        };
        // A shared revision lock cannot authorize the last rule on behalf
        // of the first. A rollback also ends that revision's proof.
        QVERIFY(sql.exec("UPDATE project_alarm_rules SET enabled=0 WHERE revision_id='alarm-group-revision' AND rule_id='group-rule-31'"));
        refused=repository->replaceStatesGuarded(activations); QVERIFY(!refused);
        QCOMPARE(refused.error().diagnosticCode,QStringLiteral("ALARM_PUBLISHED_RULE_CHANGED"));
        QVERIFY(versionsAre(1)); QCOMPARE(count("alarm_transitions"),0); QCOMPARE(count("iam_administration_audit"),0);
        QVERIFY(sql.exec("UPDATE project_alarm_rules SET enabled=1 WHERE revision_id='alarm-group-revision' AND rule_id='group-rule-31'"));
        QVERIFY(sql.exec("UPDATE project_revisions SET revision_status='draft' WHERE revision_id='alarm-group-revision'"));
        refused=repository->replaceStatesGuarded(activations); QVERIFY(!refused);
        QCOMPARE(refused.error().diagnosticCode,QStringLiteral("ALARM_REVISION_NOT_PUBLISHED"));
        QVERIFY(sql.exec("UPDATE project_revisions SET revision_status='published' WHERE revision_id='alarm-group-revision'"));
        QVERIFY(versionsAre(1)); QCOMPARE(count("alarm_transitions"),0); QCOMPARE(count("iam_administration_audit"),0);
        // The final audit failure rolls back the first state, transition and
        // shared audit together with every later candidate.
        QVERIFY(sql.exec("CREATE TRIGGER alarm_group_audit_fault BEFORE INSERT ON iam_administration_audit FOR EACH ROW BEGIN IF NEW.subject_id='group-rule-31' THEN SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='last group audit fails'; END IF; END"));
        QVERIFY(!repository->replaceStatesGuarded(activations));
        QVERIFY(versionsAre(1)); QCOMPARE(count("alarm_transitions"),0); QCOMPARE(count("iam_administration_audit"),0);
        QVERIFY(sql.exec("DROP TRIGGER alarm_group_audit_fault"));
        auto lateConflict=activations;
        auto next=machines.back()->prepareLive({identity,2,"premature-recovery",alarm::AlarmInputOrigin::Live,point(false,101)},{200,123});
        lateConflict.last()={{rules.last(),next.state,machines.back()->checkpoint(next)},next.expectedRowVersion,next.transition};
        refused=repository->replaceStatesGuarded(lateConflict); QVERIFY(!refused);
        QCOMPARE(refused.error().diagnosticCode,QStringLiteral("ALARM_STATE_VERSION_CONFLICT"));
        QVERIFY(versionsAre(1)); QCOMPARE(count("alarm_transitions"),0); QCOMPARE(count("iam_administration_audit"),0);
        int guardCalls=0;
        QVERIFY(!repository->replaceStatesGuarded(activations,[&] { return ++guardCalls<3; }));
        QVERIFY(versionsAre(1)); QCOMPARE(count("alarm_transitions"),0); QCOMPARE(count("iam_administration_audit"),0);
        QVERIFY(repository->replaceStatesGuarded(activations)); QVERIFY(versionsAre(2));
        QCOMPARE(count("alarm_transitions"),32); QCOMPARE(count("iam_administration_audit"),32);
        // A fresh connection verifies every complete state+transition receipt.
        // This test exercises exact retries, not loss of a real COMMIT reply.
        repository.reset(); connected=MySqlAlarmRuntimeRepository::connect(config,{}); QVERIFY(connected); repository=connected.takeValue();
        QVERIFY(repository->replaceStatesGuarded(activations));
        QCOMPARE(count("alarm_transitions"),32); QCOMPARE(count("iam_administration_audit"),32);
        auto altered=activations; altered[0].transition.reset();
        QVERIFY(!repository->replaceStatesGuarded(altered)); QVERIFY(versionsAre(2));
        altered=activations; altered[0].transition->processedTime.nanos++;
        QVERIFY(!repository->replaceStatesGuarded(altered));
        const auto originalEvent=alarm::encodeAlarmTransitionRecord({0,rules[0],*activations[0].transition});
        sql.prepare("UPDATE alarm_transitions SET transition_json=? WHERE transition_id=?");
        sql.addBindValue(originalEvent+' '); sql.addBindValue(activations[0].transition->transitionId); QVERIFY(sql.exec());
        QVERIFY(!repository->replaceStatesGuarded(activations));
        sql.prepare("UPDATE alarm_transitions SET transition_json=? WHERE transition_id=?");
        sql.addBindValue(originalEvent); sql.addBindValue(activations[0].transition->transitionId); QVERIFY(sql.exec());
        QVERIFY(repository->replaceStatesGuarded(activations));

        QVector<alarm::AlarmRuntimeWrite> recoveries;
        for (int index=0; index<32; ++index) {
            auto prepared=machines[index]->prepareLive({identity,2,"group-recover",alarm::AlarmInputOrigin::Live,point(false,101)},{200,123});
            QVERIFY(prepared.transition);
            recoveries.append({{rules[index],prepared.state,machines[index]->checkpoint(prepared)},prepared.expectedRowVersion,prepared.transition});
            QVERIFY(machines[index]->commit(prepared));
        }
        // Hold the group's first project shared lock while another connection
        // tries a publication UPDATE. An independent shared reader succeeds;
        // performance_schema must show the publisher waiting on projects.
        std::promise<void> entered, release; auto enteredFuture=entered.get_future(); auto released=release.get_future().share();
        auto writer=std::async(std::launch::async,[&,recoveries] {
            auto worker=MySqlAlarmRuntimeRepository::connect(config,{});
            if (!worker) { entered.set_value(); return false; }
            int checks=0;
            return bool(worker.value()->replaceStatesGuarded(recoveries,[&] {
                if (++checks==2) { entered.set_value(); released.wait(); }
                return true;
            }));
        });
        const bool writerEntered=enteredFuture.wait_for(std::chrono::seconds(5))==std::future_status::ready;
        auto sharedReader=std::async(std::launch::async,[&] {
            const QString connection="alarm-group-shared-reader"; bool ok=false;
            { auto db=QSqlDatabase::addDatabase("QMYSQL",connection); db.setHostName(config.host); db.setPort(config.port); db.setDatabaseName(database);
              if (db.open("root",{})) { QSqlQuery query(db); query.exec("SET SESSION innodb_lock_wait_timeout=2");
                  ok=db.transaction() && query.exec("SELECT active_revision_id FROM projects WHERE project_id='alarm-group-project' FOR SHARE") && query.next();
                  query.finish();
                  ok=ok && query.exec("SELECT revision_status FROM project_revisions WHERE revision_id='alarm-group-revision' FOR SHARE") && query.next();
                  query.finish();
                  ok=ok && query.exec("SELECT enabled FROM project_alarm_rules WHERE revision_id='alarm-group-revision' AND rule_id='group-rule-0' FOR SHARE") && query.next();
                  query.finish(); db.rollback(); } db.close(); }
            QSqlDatabase::removeDatabase(connection); return ok;
        });
        const bool sharedSucceeded=sharedReader.get();
        std::promise<quint64> publisherId; auto publisherReady=publisherId.get_future();
        auto publisher=std::async(std::launch::async,[&] {
            const QString connection="alarm-group-publisher"; bool ok=false;
            { auto db=QSqlDatabase::addDatabase("QMYSQL",connection); db.setHostName(config.host); db.setPort(config.port); db.setDatabaseName(database);
              if (db.open("root",{})) { QSqlQuery query(db); query.exec("SET SESSION innodb_lock_wait_timeout=10");
                  quint64 id=0; if (query.exec("SELECT CONNECTION_ID()") && query.next()) id=query.value(0).toULongLong(); query.finish(); publisherId.set_value(id);
                  ok=query.exec("UPDATE projects SET active_revision_id='alarm-group-next',row_version=row_version+1 WHERE project_id='alarm-group-project'");
              } else publisherId.set_value(0); db.close(); }
            QSqlDatabase::removeDatabase(connection); return ok;
        });
        quint64 connectionId=0;
        if (publisherReady.wait_for(std::chrono::seconds(5))==std::future_status::ready) connectionId=publisherReady.get();
        bool publicationWaiting=false;
        for (int attempt=0; attempt<200 && connectionId; ++attempt) {
            sql.prepare("SELECT COUNT(*) FROM performance_schema.data_lock_waits w JOIN performance_schema.data_locks l ON l.ENGINE=w.ENGINE AND l.ENGINE_LOCK_ID=w.REQUESTING_ENGINE_LOCK_ID JOIN performance_schema.threads t ON t.THREAD_ID=w.REQUESTING_THREAD_ID WHERE t.PROCESSLIST_ID=? AND l.OBJECT_NAME='projects' AND l.LOCK_TYPE='RECORD'");
            sql.addBindValue(connectionId);
            if (sql.exec() && sql.next() && sql.value(0).toInt()>0) { publicationWaiting=true; sql.finish(); break; }
            sql.finish(); QTest::qWait(5);
        }
        const bool stillBlocked=publisher.wait_for(std::chrono::milliseconds(0))==std::future_status::timeout;
        // Always unblock and join workers before any assertion can return.
        release.set_value(); const bool writerCommitted=writer.get(); const bool publisherCommitted=publisher.get();
        QVERIFY(writerEntered); QVERIFY(sharedSucceeded); QVERIFY(publicationWaiting); QVERIFY(stillBlocked);
        QVERIFY(writerCommitted); QVERIFY(publisherCommitted); QVERIFY(versionsAre(3));
        QCOMPARE(count("alarm_transitions"),64); QCOMPARE(count("iam_administration_audit"),64);
        refused=repository->replaceStatesGuarded(recoveries); QVERIFY(!refused);
        QCOMPARE(refused.error().diagnosticCode,QStringLiteral("ALARM_ACTIVE_REVISION_CHANGED"));
        QVERIFY(versionsAre(3)); QCOMPARE(count("alarm_transitions"),64);
        // A set assembled from separately applied writes is not an atomic
        // retry: neither old/new nor new/old order may fill in the remainder.
        QVERIFY(sql.exec("UPDATE projects SET active_revision_id='alarm-group-revision' WHERE project_id='alarm-group-project'"));
        QVector<alarm::AlarmRuntimeWrite> further;
        for (int index=0; index<32; ++index) {
            auto prepared=machines[index]->prepareLive({identity,3,"group-next-activate",alarm::AlarmInputOrigin::Live,point(true,101)},{200,123});
            further.append({{rules[index],prepared.state,machines[index]->checkpoint(prepared)},prepared.expectedRowVersion,prepared.transition});
        }
        QVERIFY(repository->replaceStatesGuarded({further.first()}));
        refused=repository->replaceStatesGuarded(further); QVERIFY(!refused);
        QCOMPARE(refused.error().diagnosticCode,QStringLiteral("ALARM_ATOMIC_GROUP_PARTIALLY_APPLIED"));
        std::swap(further[0],further[1]);
        refused=repository->replaceStatesGuarded(further); QVERIFY(!refused);
        QCOMPARE(refused.error().diagnosticCode,QStringLiteral("ALARM_ATOMIC_GROUP_PARTIALLY_APPLIED"));
        for (int index=0; index<32; ++index) {
            auto saved=repository->findState(rules[index]); QVERIFY(saved && saved.value());
            QCOMPARE(saved.value()->state.rowVersion,quint64(index==0?4:3));
        }
        QCOMPARE(count("alarm_transitions"),65); QCOMPARE(count("iam_administration_audit"),65);
        fixture.close();
    }
    QSqlDatabase::removeDatabase(name);
}
void MySqlAlarmRuntimeTest::orderedSequenceReceiptBindsEveryIntermediateWrite()
{
    const auto database=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if(!database.startsWith("powercommscada_alarm_runtime_")||qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)QSKIP("Disposable MySQL required");
    MySqlProbeConfig config;config.host="127.0.0.1";config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));config.databaseName=database;config.username="root";
    const auto migrations=loadMySqlMigrations();QVERIFY(migrations);MySqlMigrationOptions options;options.connection=config;options.actor="alarm-sequence-test";options.backupConfirmed=true;QVERIFY(MySqlMigrationRunner::apply(options,{},migrations.value()));
    const QString name="alarm-sequence-fixture";
    {
        auto db=QSqlDatabase::addDatabase("QMYSQL",name);db.setHostName(config.host);db.setPort(config.port);db.setDatabaseName(database);QVERIFY(db.open("root",{}));QSqlQuery sql(db);
        QVERIFY(sql.exec("INSERT INTO projects VALUES('sequence-project','sequence','active','sequence-revision',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        QVERIFY(sql.exec("INSERT INTO project_revisions(revision_id,project_id,based_on_revision_id,revision_number,revision_status,change_note,row_version,created_at,updated_at) VALUES('sequence-revision','sequence-project',NULL,1,'published','test',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        auto r=rule();r.projectId="sequence-project";r.configRevision="sequence-revision";r.ruleId="sequence-rule";
        auto condition=QJsonDocument::fromJson(alarm::encodeAlarmRule(r)).object();
        for(const auto key:{"projectId","configRevision","ruleId","nodeId","ruleVersion","pointId","bindingId","channelId"})condition.remove(key);
        sql.prepare("INSERT INTO project_alarm_rules(revision_id,rule_id,node_id,rule_version,point_id,binding_id,channel_id,enabled,row_version,conditions_json) VALUES('sequence-revision','sequence-rule','node-1','version-1','point-1','binding-1','channel-1',1,1,?)");sql.addBindValue(QJsonDocument(condition).toJson(QJsonDocument::Compact));QVERIFY(sql.exec());
        auto connected=MySqlAlarmRuntimeRepository::connect(config,{});QVERIFY(connected);auto repository=connected.takeValue();
        alarm::AlarmStateMachine machine(r);auto identity=snapshot().identity;identity.projectId=r.projectId;identity.configRevision=r.configRevision;
        auto initial=machine.prepareBoundary({identity,0,"sequence-boundary",alarm::AlarmInputOrigin::Live,point(false)});
        QVERIFY(repository->replaceState({r,initial.state,machine.checkpoint(initial)},initial.expectedRowVersion,{}));QVERIFY(machine.commit(initial));
        QVector<alarm::AlarmRuntimeWrite> chain;
        for(quint64 i=1;i<=32;++i){auto prepared=machine.prepareLive({identity,i,"sequence-input-"+QString::number(i),alarm::AlarmInputOrigin::Live,point(i%2!=0,100+i)},{200,123});QVERIFY(prepared.transition);
            chain.append({{r,prepared.state,machine.checkpoint(prepared)},prepared.expectedRowVersion,prepared.transition});QVERIFY(machine.commit(prepared));}
        const auto count=[&]{QSqlQuery q(db);return q.exec("SELECT COUNT(*) FROM alarm_transitions WHERE project_id='sequence-project'")&&q.next()?q.value(0).toInt():-1;};
        const auto version=[&]{auto s=repository->findState(r);return s&&s.value()?s.value()->state.rowVersion:quint64(0);};
        QVERIFY(sql.exec(QString("CREATE TRIGGER sequence_fault BEFORE INSERT ON alarm_transitions FOR EACH ROW BEGIN IF NEW.transition_id='%1' THEN SIGNAL SQLSTATE '45000' SET MESSAGE_TEXT='sequence tail fault'; END IF; END").arg(chain[16].transition->transitionId)));
        QVERIFY(!repository->replaceSequenceGuarded(chain));QCOMPARE(version(),quint64(1));QCOMPARE(count(),0);QVERIFY(sql.exec("DROP TRIGGER sequence_fault"));
        int checks=0;QVERIFY(!repository->replaceSequenceGuarded(chain,[&]{return ++checks<10;}));QCOMPARE(version(),quint64(1));QCOMPARE(count(),0);
        auto oversized=chain;oversized.append(chain.last());QVERIFY(!repository->replaceSequenceGuarded(oversized));
        auto discontinuous=chain;discontinuous[4].expectedRowVersion=1;QVERIFY(!repository->replaceSequenceGuarded(discontinuous));
        QElapsedTimer elapsed;elapsed.start();
        QVERIFY(repository->replaceSequenceGuarded(chain));qInfo("32 ordered alarm writes committed in %lld ms",qlonglong(elapsed.elapsed()));QCOMPARE(version(),quint64(33));QCOMPARE(count(),32);
        repository.reset();connected=MySqlAlarmRuntimeRepository::connect(config,{});QVERIFY(connected);repository=connected.takeValue();
        QVERIFY(repository->replaceSequenceGuarded(chain));QCOMPARE(count(),32); // Reconnect exact receipt read-back.
        QVERIFY(!repository->replaceState(chain.last().candidate,chain.last().expectedRowVersion,chain.last().transition)); // The last row alone is not the chain receipt.
        auto altered=chain;altered[8].transition.reset();QVERIFY(!repository->replaceSequenceGuarded(altered));
        altered=chain;altered[8].transition->processedTime.seconds+=1;QVERIFY(!repository->replaceSequenceGuarded(altered));
        const auto bytes=alarm::encodeAlarmTransitionRecord({0,r,*chain[8].transition});
        sql.prepare("UPDATE alarm_transitions SET transition_json=? WHERE transition_id=?");sql.addBindValue(bytes+' ');sql.addBindValue(chain[8].transition->transitionId);QVERIFY(sql.exec());
        QVERIFY(!repository->replaceSequenceGuarded(chain));
        sql.prepare("UPDATE alarm_transitions SET transition_json=? WHERE transition_id=?");sql.addBindValue(bytes);sql.addBindValue(chain[8].transition->transitionId);QVERIFY(sql.exec());QVERIFY(repository->replaceSequenceGuarded(chain));
        const auto next=machine.prepareLive({identity,33,"sequence-next",alarm::AlarmInputOrigin::Live,point(true,133)},{200,123});QVERIFY(next.transition);
        // A publication proof may briefly hold the project row. Keep this
        // below the transport consumer budget, but past a 5s socket read timeout.
        QVERIFY(db.transaction());QVERIFY(sql.exec("SELECT project_id FROM projects WHERE project_id='sequence-project' FOR UPDATE"));QVERIFY(sql.next());sql.finish();
        const alarm::AlarmRuntimeWrite pending{{r,next.state,machine.checkpoint(next)},next.expectedRowVersion,next.transition};
        auto pendingWrite=std::async(std::launch::async,[config,pending]{
            auto limited=config;limited.connectOptions="MYSQL_OPT_CONNECT_TIMEOUT=5;MYSQL_OPT_READ_TIMEOUT=5;MYSQL_OPT_WRITE_TIMEOUT=5";
            auto worker=MySqlAlarmRuntimeRepository::connect(limited,{});
            return worker?worker.value()->replaceStatesGuarded({pending}):DbResult<void>::failure(worker.error());
        });
        QTest::qWait(6000);QVERIFY(db.rollback());
        const auto afterContention=pendingWrite.get();
        if(!afterContention)qWarning()<<"Publication contention"<<afterContention.error().diagnosticCode<<"retryable"<<afterContention.error().retryable;
        QVERIFY2(afterContention,qPrintable(afterContention?QString{}:afterContention.error().diagnosticCode));
        QVERIFY(repository->replaceState({r,next.state,machine.checkpoint(next)},next.expectedRowVersion,next.transition));QCOMPARE(count(),33);QCOMPARE(version(),quint64(34));
        QVERIFY(!repository->replaceSequenceGuarded(chain)); // A later committed head cannot prove the old chain.
        QVERIFY(machine.commit(next));QVector<alarm::AlarmRuntimeWrite> following;
        for(quint64 i=34;i<=35;++i){auto candidate=machine.prepareLive({identity,i,"contended-input-"+QString::number(i),alarm::AlarmInputOrigin::Live,point(i%2!=0,100+i)},{200,123});
            QVERIFY(candidate.transition);following.append({{r,candidate.state,machine.checkpoint(candidate)},candidate.expectedRowVersion,candidate.transition});QVERIFY(machine.commit(candidate));}
        const auto holdPublication=[&]{return db.transaction()&&sql.exec("SELECT project_id FROM projects WHERE project_id='sequence-project' FOR UPDATE")&&sql.next();};
        std::atomic<bool> authorized{true};QVERIFY(holdPublication());sql.finish();
        auto revoked=std::async(std::launch::async,[&]{auto worker=MySqlAlarmRuntimeRepository::connect(config,{});return worker?worker.value()->replaceSequenceGuarded(following,[&]{return authorized.load();}):DbResult<void>::failure(worker.error());});
        QTest::qWait(2500);authorized=false;QVERIFY(db.rollback());
        const auto rejected=revoked.get();QVERIFY(!rejected);QCOMPARE(rejected.error().diagnosticCode,QStringLiteral("ALARM_EVIDENCE_EXPIRED"));QCOMPARE(count(),33);QCOMPARE(version(),quint64(34));
        QVERIFY(holdPublication());sql.finish();
        auto sequenceWrite=std::async(std::launch::async,[&]{auto worker=MySqlAlarmRuntimeRepository::connect(config,{});return worker?worker.value()->replaceSequenceGuarded(following):DbResult<void>::failure(worker.error());});
        QTest::qWait(6000);QVERIFY(db.rollback());const auto sequenceResult=sequenceWrite.get();
        QVERIFY2(sequenceResult,qPrintable(sequenceResult?QString{}:sequenceResult.error().diagnosticCode));QCOMPARE(count(),35);QCOMPARE(version(),quint64(36));
        QVERIFY(repository->replaceSequenceGuarded(following));QCOMPARE(count(),35);
        const auto exhausted=machine.prepareLive({identity,36,"bounded-lock-wait",alarm::AlarmInputOrigin::Live,point(false,136)},{200,123});QVERIFY(exhausted.transition);
        const alarm::AlarmRuntimeWrite exhaustedWrite{{r,exhausted.state,machine.checkpoint(exhausted)},exhausted.expectedRowVersion,exhausted.transition};
        QVERIFY(holdPublication());sql.finish();
        auto bounded=std::async(std::launch::async,[&]{auto worker=MySqlAlarmRuntimeRepository::connect(config,{});return worker?worker.value()->replaceStatesGuarded({exhaustedWrite}):DbResult<void>::failure(worker.error());});
        const bool boundedFinished=bounded.wait_for(std::chrono::seconds(15))==std::future_status::ready;
        QVERIFY(db.rollback());const auto exhaustedResult=bounded.get();QVERIFY(boundedFinished);QVERIFY(!exhaustedResult);
        QCOMPARE(exhaustedResult.error().diagnosticCode,QStringLiteral("QMYSQL:1205"));QCOMPARE(count(),35);QCOMPARE(version(),quint64(36));
        db.close();
    }
    QSqlDatabase::removeDatabase(name);
}
void MySqlAlarmRuntimeTest::explicitMissingCoveragePersistsWithoutSamplesAndRestoresStale()
{
    const auto database = qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if (!database.startsWith("powercommscada_alarm_runtime_")
        || qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION") != 1)
        QSKIP("A disposable alarm-runtime MySQL database is required");
    MySqlProbeConfig config; config.host="127.0.0.1"; config.username="root";
    config.port=quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT")); config.databaseName=database;
    const auto migrations=loadMySqlMigrations(); QVERIFY(migrations);
    MySqlMigrationOptions options; options.connection=config; options.actor="coverage-test"; options.backupConfirmed=true;
    QVERIFY(MySqlMigrationRunner::apply(options,{},migrations.value()));
    const auto connectionName=QStringLiteral("alarm-point-coverage-fixture");
    {
        auto fixture=QSqlDatabase::addDatabase("QMYSQL",connectionName); fixture.setHostName(config.host);
        fixture.setPort(config.port); fixture.setDatabaseName(database); QVERIFY(fixture.open("root",{}));
        QSqlQuery sql(fixture);
        QVERIFY(sql.exec("INSERT INTO projects VALUES ('coverage-project','范围隔离','active','coverage-revision',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        QVERIFY(sql.exec("INSERT INTO project_revisions (revision_id,project_id,based_on_revision_id,revision_number,revision_status,change_note,row_version,created_at,updated_at) VALUES ('coverage-revision','coverage-project',NULL,1,'published','fixture',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        auto r=rule(); r.projectId="coverage-project"; r.configRevision="coverage-revision";
        QVERIFY(sql.prepare("INSERT INTO project_alarm_rules (revision_id,rule_id,node_id,rule_version,point_id,binding_id,channel_id,enabled,row_version,conditions_json) VALUES (?,?,?,?,?,?,?,1,1,?)"));
        for (const auto &value : {r.configRevision,r.ruleId,r.nodeId,r.ruleVersion,r.pointId,r.bindingId,r.channelId}) sql.addBindValue(value);
        auto conditions=QJsonDocument::fromJson(alarm::encodeAlarmRule(r)).object();
        for(const auto *field:{"projectId","configRevision","ruleId","nodeId","ruleVersion","pointId","bindingId","channelId"})conditions.remove(field);
        sql.addBindValue(QJsonDocument(conditions).toJson(QJsonDocument::Compact)); QVERIFY(sql.exec()); sql.finish();
        auto initial=snapshot(); initial.identity.projectId=r.projectId; initial.identity.configRevision=r.configRevision;
        initial.points.clear(); initial.sourceGenerations.clear();
        const PowerComm::ForwardWire::PointCoverageBinding binding{r.pointId,r.bindingId,r.channelId,"iec104","singlePoint",1};
        initial.coverage=realtime::PointCoverageSnapshot{
            PowerComm::ForwardWire::pointCoverageCatalogDigest(r.projectId,r.configRevision,r.nodeId,{binding}),
            {{r.pointId,{binding,realtime::PointAvailability::MissingFirstValue,1}}}};
        auto connected=MySqlAlarmRuntimeRepository::connect(config,{}); QVERIFY(connected); auto runtime=connected.takeValue();
        alarm::AlarmRuntimeProcessor::State owner; alarm::AlarmRuntimeProcessor processor(*runtime,owner);
        const auto saved=processor.processBoundary(initial,{r}); QVERIFY2(saved,saved?"":qPrintable(saved.error().diagnosticCode));
        const auto state=runtime->findState(r); QVERIFY(state); QVERIFY(state.value());
        QVERIFY(state.value()->state.coverageEvidence); QVERIFY(!state.value()->state.lastPoint);
        QVERIFY(state.value()->state.indeterminate); QVERIFY(!state.value()->state.synchronized);
        alarm::AlarmStateMachine restart(r); QVERIFY(restart.restoreStale(state.value()->checkpointBytes));
        QVERIFY(!restart.state().lastPoint); QVERIFY(!restart.state().synchronized);
        auto checkpoints=MySqlPointCheckpointRepository::connect(config,{}); QVERIFY(checkpoints);
        realtime::PointCheckpoint checkpoint; QVERIFY(realtime::makePointCheckpoint(initial,&checkpoint));
        QVERIFY(checkpoints.value()->replace(checkpoint,std::nullopt));
        const auto stored=checkpoints.value()->load(r.projectId,r.nodeId); QVERIFY(stored); QVERIFY(stored.value());
        QCOMPARE(stored.value()->encodedSnapshot,checkpoint.encodedSnapshot);
        realtime::PointPartitionSnapshot restored; QVERIFY(realtime::validatePointCheckpoint(*stored.value(),&restored));
        QCOMPARE(restored.availability,realtime::PartitionAvailability::Stale);
        QVERIFY(restored.points.isEmpty()); QVERIFY(restored.sourceGenerations.isEmpty());
        QCOMPARE(restored.coverage->entries.size(),1);
        realtime::PointPartitionStore live; QVERIFY(live.installSnapshot(initial));
        QVERIFY(live.applyEvidence({initial.identity,1,initial.coverage->catalogDigest,
            {{1,realtime::PointEvidenceKind::Baseline,r.pointId,realtime::PointAvailability::Current,point(true,101)}}}));
        const auto recovered=processor.processCoverageBoundary(live.readView(),{r.pointId});
        QVERIFY2(recovered,recovered?"":qPrintable(recovered.error().diagnosticCode));
        const auto current=runtime->findState(r); QVERIFY(current); QVERIFY(current.value());
        QVERIFY(current.value()->state.synchronized); QVERIFY(current.value()->state.active);
        QVERIFY(!current.value()->state.coverageEvidence);
        const auto events=runtime->listTransitions(r.projectId,r.configRevision,r.ruleId,100,0);
        QVERIFY(events); QVERIFY(events.value().isEmpty());
        runtime.reset(); checkpoints.takeValue().reset(); fixture.close();
    }
    QSqlDatabase::removeDatabase(connectionName);
}

QTEST_GUILESS_MAIN(MySqlAlarmRuntimeTest)
#include "test_mysql_alarm_runtime.moc"
