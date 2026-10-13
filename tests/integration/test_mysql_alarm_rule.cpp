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
    void draftCasSourceReferencesImmutablePublication();
};
void MySqlAlarmRuleTest::draftCasSourceReferencesImmutablePublication()
{
    const auto database = qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    if (!database.startsWith("powercommscada_alarm_rule_")
        || qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION") != 1)
        QSKIP("A disposable alarm-rule MySQL database is required");
    MySqlProbeConfig config;
    config.host = "127.0.0.1"; config.port = quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));
    config.databaseName = database; config.username = "root";
    const auto migrations = loadMySqlMigrations(); QVERIFY(migrations);
    MySqlMigrationOptions options; options.connection = config;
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

}
QTEST_GUILESS_MAIN(MySqlAlarmRuleTest)
#include "test_mysql_alarm_rule.moc"
