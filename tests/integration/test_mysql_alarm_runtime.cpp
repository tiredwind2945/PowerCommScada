#include "powercommscada/alarm/AlarmRuntimeProcessor.h"
#include "powercommscada/alarm/AlarmRuleRecord.h"
#include "powercommscada/persistence/mysql/MySqlAlarmRuntimeRepository.h"
#include "powercommscada/persistence/mysql/MySqlMigrationRunner.h"
#include "powercommscada/persistence/mysql/MySqlMigrations.h"

#include <QSqlDatabase>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSqlError>
#include <QSqlQuery>
#include <QTest>
#include <future>
#include <limits>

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
    MySqlMigrationOptions options; options.connection=config; options.actor="alarm-runtime-test"; options.backupConfirmed=true;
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
    MySqlMigrationOptions options; options.connection=config; options.actor="alarm-history-test"; options.backupConfirmed=true;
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
QTEST_GUILESS_MAIN(MySqlAlarmRuntimeTest)
#include "test_mysql_alarm_runtime.moc"
