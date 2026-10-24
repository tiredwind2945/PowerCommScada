#include "../../server/persistence/adapters/mysql/src/AlarmMmsSourcePrivate.h"
#include "powercommscada/persistence/mysql/MySqlAlarmRuleRepository.h"
#include "powercommscada/persistence/mysql/MySqlChannelRepository.h"
#include "powercommscada/persistence/mysql/MySqlLogicalPointRepository.h"
#include "powercommscada/persistence/mysql/MySqlProjectRepository.h"
#include "powercommscada/persistence/mysql/MySqlProjectRevisionRepository.h"
#include "powercommscada/persistence/mysql/MySqlMigrations.h"
#include "powercommscada/persistence/mysql/MySqlMigrationRunner.h"

#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTest>

using namespace powercommscada;
using namespace persistence;
using namespace persistence::mysql;

class MySqlAlarmRuleTest final : public QObject
{
    Q_OBJECT
private slots:
    void mmsSourceKindFiltering();
    void draftCasSourceReferencesImmutablePublicationInheritanceAndRestart();
};
void MySqlAlarmRuleTest::mmsSourceKindFiltering()
{
    alarm::AlarmRule rule; rule.bindingId="b";rule.channelId="c";
    integration::forward_::PublishedInputBinding input;
    input.bindingId="b";input.channelId="c";input.enabled=true;input.sourceProtocol="iec61850";input.valueKind="singlePoint";
    QVERIFY(alarm_mms_private::matches(rule,input));
    rule.kind=alarm::AlarmConditionKind::HeartbeatTimeout;QVERIFY(!alarm_mms_private::matches(rule,input));
    rule.kind=alarm::AlarmConditionKind::AnalogHigh;QVERIFY(!alarm_mms_private::matches(rule,input));
    input.valueKind="float64";QVERIFY(alarm_mms_private::matches(rule,input));
    rule.kind=alarm::AlarmConditionKind::Compound;rule.conditions={{alarm::AlarmConditionKind::AnalogLow,10,1},{alarm::AlarmConditionKind::AnalogHigh,30,1}};
    QVERIFY(alarm_mms_private::matches(rule,input));
    input.valueKind="int64";QVERIFY(!alarm_mms_private::matches(rule,input));
    rule.conditions={{alarm::AlarmConditionKind::IntegerLow,10,1},{alarm::AlarmConditionKind::IntegerHigh,30,1}};
    QVERIFY(alarm_mms_private::matches(rule,input));
    for (auto kind : {alarm::AlarmConditionKind::IntegerHigh, alarm::AlarmConditionKind::IntegerLow}) {
        rule.kind=kind; QVERIFY(alarm_mms_private::matches(rule,input));
        input.valueKind="float64"; QVERIFY(!alarm_mms_private::matches(rule,input));
        input.valueKind="singlePoint"; QVERIFY(!alarm_mms_private::matches(rule,input));
        input.valueKind="int64";
    }
    rule.kind=alarm::AlarmConditionKind::QualityAbnormal;QVERIFY(alarm_mms_private::matches(rule,input));
    for (const auto *unsupported : {"uint64", "doublePoint", "decimal", "enumeration"}) {
        input.valueKind=unsupported;QVERIFY(!alarm_mms_private::matches(rule,input));
    }
    input.valueKind="float64";QVERIFY(alarm_mms_private::matches(rule,input));
    input.enabled=false;QVERIFY(!alarm_mms_private::matches(rule,input));input.enabled=true;
    input.sourceProtocol="iec104";QVERIFY(!alarm_mms_private::matches(rule,input));input.sourceProtocol="iec61850";
    input.bindingId="other";QVERIFY(!alarm_mms_private::matches(rule,input));
}
void MySqlAlarmRuleTest::draftCasSourceReferencesImmutablePublicationInheritanceAndRestart()
{
    const auto database = qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if (!database.startsWith("powercommscada_alarm_rule_")
        || qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION") != 1)
        QSKIP("A disposable alarm-rule MySQL database is required");
    MySqlProbeConfig config;
    config.host = "127.0.0.1"; config.port = quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));
    config.databaseName = database; config.username = "root";
    const auto migrations = loadMySqlMigrations(); QVERIFY(migrations);
    MySqlMigrationOptions options; options.connection = config;options.connection.connectOptions="MYSQL_OPT_CONNECT_TIMEOUT=5;MYSQL_OPT_READ_TIMEOUT=60;MYSQL_OPT_WRITE_TIMEOUT=5";
    options.actor = "alarm-rule-test"; options.backupConfirmed = true;
    const auto applied = MySqlMigrationRunner::apply(options, {}, migrations.value());
    QVERIFY2(applied, applied ? "" : qPrintable(applied.error().diagnosticCode));
    QVERIFY(MySqlMigrationRunner::apply(options, {}, migrations.value()));
    auto projects = MySqlProjectRepository::connect(config, {}); QVERIFY(projects);
    project::Project p; p.projectId = "alarm-project"; p.name = "告警规则回归"; p.status = project::ProjectStatus::PendingActivation;
    QVERIFY(projects.value()->create(p));
    auto revisions = MySqlProjectRevisionRepository::connect(config, {}); QVERIFY(revisions);
    project::ProjectRevision draft; draft.projectId = p.projectId; draft.revisionId = "draft-1";
    QVERIFY(revisions.value()->createDraft(draft, 1, 0));
    auto channels = MySqlChannelRepository::connect(config, {}); QVERIFY(channels);
    project::Channel c; c.projectId = p.projectId; c.revisionId = draft.revisionId;
    c.channelId = "input-1"; c.nodeId = "node-1"; c.protocolId = "iec104"; c.enabled = true;
    project::Iec104ClientSettings settings; settings.remoteAddress = "127.0.0.1"; c.iec104Client = settings;
    const auto createdChannel = channels.value()->createInDraft(c, 1); QVERIFY(createdChannel);
    auto points = MySqlLogicalPointRepository::connect(config, {}); QVERIFY(points);
    project::LogicalPoint point; point.projectId = p.projectId; point.revisionId = draft.revisionId;
    point.pointId = "point-1"; point.name = "断路器状态"; point.iec104Inputs = {{"binding-1", c.channelId, 100, 1, true}};
    const auto createdPoint = points.value()->createInDraft(point, 2); QVERIFY(createdPoint);
    point = createdPoint.value(); c = createdChannel.value();
    auto connected = MySqlAlarmRuleRepository::connect(config, {}); QVERIFY(connected); auto repository = connected.takeValue();
    alarm::AlarmRuleRecord record; record.rule.projectId = p.projectId; record.rule.configRevision = draft.revisionId;
    record.rule.nodeId = c.nodeId; record.rule.ruleId = "status-1"; record.rule.ruleVersion = "v1";
    record.rule.pointId = point.pointId; record.rule.bindingId = "binding-1"; record.rule.channelId = c.channelId;
    auto saved = repository->saveDraft(record, 0, 3);
    QVERIFY2(saved, saved ? "" : qPrintable(saved.error().diagnosticCode));
    QCOMPARE(saved.value().record.rowVersion, quint64(1)); QCOMPARE(saved.value().revisionRowVersion, quint64(4));
    auto conflict = repository->saveDraft(record, 0, 4); QVERIFY(!conflict); QCOMPARE(conflict.error().code, DbErrorCode::Conflict);
    record.rule.ruleVersion = "v2"; record.rule.booleanValue = false;
    saved = repository->saveDraft(record, 1, 4); QVERIFY(saved);
    QCOMPARE(saved.value().record.rowVersion, quint64(2)); QCOMPARE(saved.value().revisionRowVersion, quint64(5));
    conflict = repository->saveDraft(record, 1, 5); QVERIFY(!conflict); QCOMPARE(conflict.error().code, DbErrorCode::Conflict);
    conflict = repository->saveDraft(record, 2, 4); QVERIFY(!conflict); QCOMPARE(conflict.error().code, DbErrorCode::Conflict);
    for (int index = 0; index < 4; ++index) {
        auto invalid = record;
        if (index == 0) invalid.rule.bindingId = "missing-binding";
        if (index == 1) invalid.rule.nodeId = "other-node";
        if (index == 2) invalid.rule.channelId = "missing-channel";
        if (index == 3) invalid.rule.kind = alarm::AlarmConditionKind::AnalogHigh;
        const auto rejected = repository->saveDraft(invalid, 2, 5); QVERIFY(!rejected);
        QCOMPARE(rejected.error().diagnosticCode, QStringLiteral("ALARM_RULE_SOURCE_INVALID"));
    }
    auto detached = point; detached.iec104Inputs.clear();
    const auto pointRejected = points.value()->updateInDraft(detached, 5, 1);
    QVERIFY(!pointRejected); QCOMPARE(pointRejected.error().diagnosticCode, QStringLiteral("DRAFT_POINT_ALARM_REFERENCED"));
    auto stopped = c; stopped.enabled = false;
    const auto channelRejected = channels.value()->updateInDraft(stopped, 5, 1);
    QVERIFY(!channelRejected); QCOMPARE(channelRejected.error().diagnosticCode, QStringLiteral("DRAFT_CHANNEL_ALARM_REFERENCED"));
    point.name = "点名修改保持规则引用"; QVERIFY(points.value()->updateInDraft(point, 5, 1));
    const auto hidden = repository->find(u"other-project", draft.revisionId, record.rule.ruleId); QVERIFY(hidden); QVERIFY(!hidden.value());
    const auto read = repository->find(p.projectId, draft.revisionId, record.rule.ruleId); QVERIFY(read && read.value());
    QCOMPARE(alarm::alarmRuleFingerprint(read.value()->rule), alarm::alarmRuleFingerprint(record.rule));
    QCOMPARE(read.value()->rowVersion, quint64(2));
    const auto fixtureName = QStringLiteral("alarm-rule-published-fixture");
    {
        auto fixture = QSqlDatabase::addDatabase(QStringLiteral("QMYSQL"), fixtureName);
        fixture.setHostName(config.host); fixture.setPort(config.port); fixture.setDatabaseName(database);
        QVERIFY(fixture.open(config.username, {})); QSqlQuery query(fixture);
        // Repository invariants only; this is not a device/publication acceptance.
        QVERIFY(query.exec("UPDATE project_revisions SET revision_status='published' WHERE revision_id='draft-1'"));
        QVERIFY(query.exec("UPDATE projects SET active_revision_id='draft-1',project_status='active' WHERE project_id='alarm-project'"));
        query.finish(); fixture.close();
    }
    QSqlDatabase::removeDatabase(fixtureName);
    conflict = repository->saveDraft(record, 2, 6); QVERIFY(!conflict); QCOMPARE(conflict.error().code, DbErrorCode::Conflict);
    project::ProjectRevision next; next.projectId = p.projectId; next.revisionId = "draft-2"; next.basedOnRevisionId = draft.revisionId;
    QVERIFY(revisions.value()->createDraft(next, 2, 6));
    const auto inherited = repository->find(p.projectId, next.revisionId, record.rule.ruleId); QVERIFY(inherited && inherited.value());
    QCOMPARE(inherited.value()->rowVersion, quint64(1)); QCOMPARE(inherited.value()->rule.configRevision, next.revisionId);
    QCOMPARE(inherited.value()->rule.ruleVersion, record.rule.ruleVersion); QCOMPARE(inherited.value()->rule.booleanValue, false);
    record.rule.configRevision = next.revisionId; record.rule.booleanValue = true;
    saved = repository->saveDraft(record, 1, 1); QVERIFY(saved);
    repository.reset(); connected = MySqlAlarmRuleRepository::connect(config, {}); QVERIFY(connected); repository = connected.takeValue();
    const auto restored = repository->find(p.projectId, next.revisionId, record.rule.ruleId); QVERIFY(restored && restored.value());
    QCOMPARE(alarm::alarmRuleFingerprint(restored.value()->rule), alarm::alarmRuleFingerprint(record.rule));
    QCOMPARE(restored.value()->rowVersion, quint64(2));
    const auto published = repository->find(p.projectId, draft.revisionId, record.rule.ruleId); QVERIFY(published && published.value());
    QCOMPARE(published.value()->rule.booleanValue, false);
    // Imported definitions are disabled and unassigned. Engineers can assign
    // the channel first, retain its exact source binding, then enable the rule.
    record.enabled = false; record.rule.nodeId = "unassigned";
    saved = repository->saveDraft(record, 2, 2); QVERIFY(saved);
    auto relocated = c; relocated.revisionId = next.revisionId; relocated.nodeId = "node-2";
    QVERIFY(channels.value()->updateInDraft(relocated, 3, 1));
    auto inheritedPoint = point; inheritedPoint.revisionId = next.revisionId;
    inheritedPoint.name = "待分配告警仍可修改点名";
    QVERIFY(points.value()->updateInDraft(inheritedPoint, 4, 1));
    record.enabled = true; record.rule.nodeId = relocated.nodeId;
    saved = repository->saveDraft(record, 3, 5); QVERIFY(saved);
    quint64 revisionVersion = 6;
    for (int index = 1; index < alarm::MaximumRevisionAlarmRules; ++index) {
        auto added = record; added.rule.ruleId = QStringLiteral("rule-%1").arg(index);
        saved = repository->saveDraft(added, 0, revisionVersion); QVERIFY(saved); revisionVersion = saved.value().revisionRowVersion;
    }
    auto overflow = record; overflow.rule.ruleId = "over-limit";
    const auto rejected = repository->saveDraft(overflow, 0, revisionVersion); QVERIFY(!rejected);
    QCOMPARE(rejected.error().code, DbErrorCode::CapacityExceeded);
    const auto full = repository->list(p.projectId, next.revisionId); QVERIFY(full);
    QCOMPARE(full.value().size(), alarm::MaximumRevisionAlarmRules);
    // Independent integer project: no changes to the legacy rule fixtures.
    auto integerProject = p; integerProject.projectId = "integer-project";
    QVERIFY(projects.value()->create(integerProject));
    project::ProjectRevision integerDraft; integerDraft.projectId = integerProject.projectId; integerDraft.revisionId = "integer-draft";
    QVERIFY(revisions.value()->createDraft(integerDraft, 1, 0));
    auto integerChannel = c; integerChannel.projectId = integerProject.projectId; integerChannel.revisionId = integerDraft.revisionId;
    QVERIFY(channels.value()->createInDraft(integerChannel, 1));
    auto integerPoint = point; integerPoint.projectId = integerProject.projectId; integerPoint.revisionId = integerDraft.revisionId;
    integerPoint.type = project::LogicalPointType::Analog; integerPoint.iec104Inputs[0].typeId = 11;
    QVERIFY(points.value()->createInDraft(integerPoint, 2));
    auto integerRecord = record; integerRecord.rule.projectId = integerProject.projectId; integerRecord.rule.configRevision = integerDraft.revisionId;
    integerRecord.rule.nodeId = c.nodeId; integerRecord.rule.kind = alarm::AlarmConditionKind::IntegerHigh;
    integerRecord.rule.severity = "critical"; integerRecord.rule.guidance = QStringLiteral("核对现场状态\n<img src=x onerror=alert(1)>");
    integerRecord.rule.threshold = 40; integerRecord.rule.hysteresis = 2;
    auto integerSaved = repository->saveDraft(integerRecord, 0, 3); QVERIFY(integerSaved);
    repository.reset(); connected = MySqlAlarmRuleRepository::connect(config, {}); QVERIFY(connected); repository = connected.takeValue();
    const auto integerRead = repository->find(integerProject.projectId, integerDraft.revisionId, integerRecord.rule.ruleId);
    QVERIFY(integerRead && integerRead.value());
    QCOMPARE(alarm::alarmRuleFingerprint(integerRead.value()->rule), alarm::alarmRuleFingerprint(integerRecord.rule));
    // A float source cannot silently replace a referenced integer input.
    integerPoint.iec104Inputs[0].typeId = 13;
    const auto wrongSource = points.value()->updateInDraft(integerPoint, 4, 1);
    QVERIFY(!wrongSource); QCOMPARE(wrongSource.error().diagnosticCode, QStringLiteral("DRAFT_POINT_ALARM_REFERENCED"));
    auto floatPoint = integerPoint; floatPoint.pointId = "float-point"; floatPoint.iec104Inputs[0].bindingId = "float-binding"; floatPoint.iec104Inputs[0].ioa = 101;
    QVERIFY(points.value()->createInDraft(floatPoint, 4));
    integerRecord.rule.ruleId = "wrong-integer"; integerRecord.rule.pointId = floatPoint.pointId; integerRecord.rule.bindingId = "float-binding";
    const auto wrongRule = repository->saveDraft(integerRecord, 0, 5);
    QVERIFY(!wrongRule); QCOMPARE(wrongRule.error().diagnosticCode, QStringLiteral("ALARM_RULE_SOURCE_INVALID"));

    // Explicit heartbeat source: persisted v4 definition and reference guard.
    auto heartbeatPoint=point;heartbeatPoint.projectId=integerProject.projectId;heartbeatPoint.revisionId=integerDraft.revisionId;
    heartbeatPoint.pointId="heartbeat-point";heartbeatPoint.type=project::LogicalPointType::SinglePoint;
    heartbeatPoint.iec104Inputs[0].bindingId="heartbeat-binding";heartbeatPoint.iec104Inputs[0].ioa=102;heartbeatPoint.iec104Inputs[0].typeId=1;
    QVERIFY(points.value()->createInDraft(heartbeatPoint,5));
    auto heartbeatRecord=record;auto &heart=heartbeatRecord.rule;
    heart.projectId=integerProject.projectId;heart.configRevision=integerDraft.revisionId;heart.nodeId=c.nodeId;
    heart.ruleId="heartbeat";heart.pointId=heartbeatPoint.pointId;heart.bindingId="heartbeat-binding";
    heart.kind=alarm::AlarmConditionKind::HeartbeatTimeout;heart.threshold=0;heart.hysteresis=0;
    heart.activationDelayMillis=1000;heart.recoveryDelayMillis=0;heart.severity="warning";
    auto heartSaved=repository->saveDraft(heartbeatRecord,0,6);QVERIFY(heartSaved);
    auto heartRead=repository->find(heart.projectId,heart.configRevision,heart.ruleId);QVERIFY(heartRead && heartRead.value());
    QCOMPARE(alarm::alarmRuleFingerprint(heartRead.value()->rule),alarm::alarmRuleFingerprint(heart));
    heartbeatPoint.name="Heartbeat renamed";QVERIFY(points.value()->updateInDraft(heartbeatPoint,7,1));
    heartbeatPoint.type=project::LogicalPointType::Analog;heartbeatPoint.iec104Inputs[0].typeId=13;
    const auto incompatible=points.value()->updateInDraft(heartbeatPoint,8,2);QVERIFY(!incompatible);
    QCOMPARE(incompatible.error().diagnosticCode,QStringLiteral("DRAFT_POINT_ALARM_REFERENCED"));

    auto compoundRecord=integerRecord;compoundRecord.rule.ruleId="compound-integer";
    compoundRecord.rule.pointId=integerPoint.pointId;compoundRecord.rule.bindingId=integerPoint.iec104Inputs[0].bindingId;
    compoundRecord.rule.kind=alarm::AlarmConditionKind::Compound;compoundRecord.rule.threshold=0;compoundRecord.rule.hysteresis=0;
    compoundRecord.rule.combination=alarm::AlarmCombination::Any;
    compoundRecord.rule.conditions={{alarm::AlarmConditionKind::IntegerLow,10,1},{alarm::AlarmConditionKind::IntegerHigh,30,1}};
    auto compoundSaved=repository->saveDraft(compoundRecord,0,8);QVERIFY(compoundSaved);
    auto compoundRead=repository->find(compoundRecord.rule.projectId,compoundRecord.rule.configRevision,compoundRecord.rule.ruleId);QVERIFY(compoundRead && compoundRead.value());
    QCOMPARE(alarm::alarmRuleFingerprint(compoundRead.value()->rule),alarm::alarmRuleFingerprint(compoundRecord.rule));
    compoundRecord.rule.ruleId="compound-float";compoundRecord.rule.conditions={{alarm::AlarmConditionKind::AnalogLow,10,1},{alarm::AlarmConditionKind::AnalogHigh,30,1}};
    auto incompatibleRule=repository->saveDraft(compoundRecord,0,9);QVERIFY(!incompatibleRule);QCOMPARE(incompatibleRule.error().diagnosticCode,QStringLiteral("ALARM_RULE_SOURCE_INVALID"));
    compoundRecord.rule.pointId=floatPoint.pointId;compoundRecord.rule.bindingId=floatPoint.iec104Inputs[0].bindingId;
    QVERIFY(repository->saveDraft(compoundRecord,0,9));
    floatPoint.iec104Inputs[0].typeId=11;const auto floatChanged=points.value()->updateInDraft(floatPoint,10,1);
    QVERIFY(!floatChanged);QCOMPARE(floatChanged.error().diagnosticCode,QStringLiteral("DRAFT_POINT_ALARM_REFERENCED"));
    auto connectionRecord=heartbeatRecord;connectionRecord.rule.ruleId="node-connection";
    connectionRecord.rule.kind=alarm::AlarmConditionKind::NodeConnectionLost;
    auto connectionSaved=repository->saveDraft(connectionRecord,0,10);QVERIFY(connectionSaved);
    auto connectionRead=repository->find(connectionRecord.rule.projectId,connectionRecord.rule.configRevision,connectionRecord.rule.ruleId);
    QVERIFY(connectionRead&&connectionRead.value());QCOMPARE(alarm::alarmRuleFingerprint(connectionRead.value()->rule),alarm::alarmRuleFingerprint(connectionRecord.rule));
    connectionRecord.rule.ruleId="wrong-node-connection";connectionRecord.rule.nodeId="other-node";
    auto invalidConnection=repository->saveDraft(connectionRecord,0,11);QVERIFY(!invalidConnection);QCOMPARE(invalidConnection.error().diagnosticCode,QStringLiteral("ALARM_RULE_SOURCE_INVALID"));

    // A v7 target references the existing float rule in the same draft.
    auto gated=compoundRecord;gated.rule.ruleId="gated-float";
    gated.rule.inhibition=alarm::AlarmInhibition{compoundRecord.rule.ruleId,compoundRecord.rule.pointId,compoundRecord.rule.bindingId,compoundRecord.rule.channelId};
    auto gateSaved=repository->saveDraft(gated,0,11);QVERIFY2(gateSaved,gateSaved?"":qPrintable(gateSaved.error().diagnosticCode));
    auto gateRead=repository->find(gated.rule.projectId,gated.rule.configRevision,gated.rule.ruleId);QVERIFY(gateRead&&gateRead.value());
    QCOMPARE(alarm::alarmRuleFingerprint(gateRead.value()->rule),alarm::alarmRuleFingerprint(gated.rule));
    auto disabled=compoundRecord;disabled.enabled=false;
    auto refused=repository->saveDraft(disabled,1,12);QVERIFY(!refused);QCOMPARE(refused.error().diagnosticCode,QString("ALARM_INHIBITION_INVALID"));
    auto dangling=gated;dangling.rule.ruleId="dangling";dangling.rule.inhibition->ruleId="absent";
    refused=repository->saveDraft(dangling,0,12);QVERIFY(!refused);QCOMPARE(refused.error().diagnosticCode,QString("ALARM_INHIBITION_INVALID"));
    gated.rule.inhibition.reset();QVERIFY(repository->saveDraft(gated,1,12));
    QVERIFY(repository->saveDraft(disabled,1,13));
    disabled.enabled=true;auto sourceEnabled=repository->saveDraft(disabled,2,14);QVERIFY(sourceEnabled);
    auto sourceInteger=repository->find(integerProject.projectId,integerDraft.revisionId,u"compound-integer");QVERIFY(sourceInteger&&sourceInteger.value());
    auto cross=sourceInteger.value().value();cross.rule.ruleId="cross-point";cross.rule.kind=alarm::AlarmConditionKind::CrossPoint;cross.rule.conditions.clear();cross.rule.threshold=0;cross.rule.hysteresis=0;cross.rule.activationDelayMillis=0;cross.rule.recoveryDelayMillis=0;
    const auto &left=sourceInteger.value()->rule;const auto &right=disabled.rule;
    cross.rule.inputs={{left.ruleId,left.pointId,left.bindingId,left.channelId},{right.ruleId,right.pointId,right.bindingId,right.channelId}};
    auto crossSaved=repository->saveDraft(cross,0,15);QVERIFY2(crossSaved,crossSaved?"":qPrintable(crossSaved.error().diagnosticCode));
    auto crossRead=repository->find(cross.rule.projectId,cross.rule.configRevision,cross.rule.ruleId);QVERIFY(crossRead&&crossRead.value());QCOMPARE(alarm::alarmRuleFingerprint(crossRead.value()->rule),alarm::alarmRuleFingerprint(cross.rule));
    disabled.enabled=false;QVERIFY(!repository->saveDraft(disabled,3,16));
    auto channelRecord=heartbeatRecord;channelRecord.rule.ruleId="channel-loss";
    channelRecord.rule.kind=alarm::AlarmConditionKind::ChannelConnectionLost;
    auto channelSaved=repository->saveDraft(channelRecord,0,16);QVERIFY2(channelSaved,channelSaved?"":qPrintable(channelSaved.error().diagnosticCode));
    const auto channelRead=repository->find(channelRecord.rule.projectId,channelRecord.rule.configRevision,channelRecord.rule.ruleId);
    QVERIFY(channelRead&&channelRead.value());QCOMPARE(alarm::alarmRuleFingerprint(channelRead.value()->rule),alarm::alarmRuleFingerprint(channelRecord.rule));
    channelRecord.rule.ruleId="wrong-channel-loss";channelRecord.rule.channelId="other-channel";
    const auto channelDenied=repository->saveDraft(channelRecord,0,17);QVERIFY(!channelDenied);QCOMPARE(channelDenied.error().diagnosticCode,QString("ALARM_RULE_SOURCE_INVALID"));

}
QTEST_GUILESS_MAIN(MySqlAlarmRuleTest)
#include "test_mysql_alarm_rule.moc"
