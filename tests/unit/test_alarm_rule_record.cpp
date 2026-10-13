#include "powercommscada/alarm/AlarmRuleRecord.h"
#include "powercommscada/project/AlarmRulePackageCodec.h"
#include "powercommscada/project/ChannelPackageCodec.h"
#include "powercommscada/project/LogicalPointPackageCodec.h"
#include "powercommscada/project/ProjectRevisionPackageCodec.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>

using namespace powercommscada;
namespace {
alarm::AlarmRuleRecord record()
{
    alarm::AlarmRuleRecord result;
    auto &rule = result.rule;
    rule.projectId = "project-1"; rule.nodeId = "node-1"; rule.ruleId = "high-1";
    rule.ruleVersion = "v1"; rule.configRevision = "published-1"; rule.pointId = "point-1";
    rule.bindingId = "binding-1"; rule.channelId = "channel-1";
    rule.kind = alarm::AlarmConditionKind::AnalogHigh; rule.threshold = 12.5; rule.hysteresis = 0.25;
    rule.activationDelayMillis = 250; rule.recoveryDelayMillis = 1000;
    result.rowVersion = 7;
    return result;
}
QByteArray bytes(const QJsonObject &object) { return QJsonDocument(object).toJson(QJsonDocument::Compact); }
}
class AlarmRuleRecordTest final : public QObject
{
    Q_OBJECT
private slots:
    void codecPreservesExactRuleFingerprint();
    void rejectsUnknownMalformedAndAmbiguousFields();
    void packageBackupPreservesDefinitionAndCloneRewritesAllReferences();
    void importsRequireEngineeringReassignmentAndTemplatesAreRejected();
    void participantCoversAllEngineeringPackageModes();
};
void AlarmRuleRecordTest::codecPreservesExactRuleFingerprint()
{
    const auto source = record(); QVERIFY(alarm::validateAlarmRuleRecord(source));
    for (auto kind : {alarm::AlarmConditionKind::BooleanEquals, alarm::AlarmConditionKind::DoublePointEquals,
            alarm::AlarmConditionKind::AnalogHigh, alarm::AlarmConditionKind::AnalogLow, alarm::AlarmConditionKind::QualityAbnormal}) {
        auto rule = source.rule; rule.kind = kind;
        if (kind != alarm::AlarmConditionKind::AnalogHigh && kind != alarm::AlarmConditionKind::AnalogLow) rule.threshold = rule.hysteresis = 0;
        alarm::AlarmRule restored; QString error;
        QVERIFY2(alarm::decodeAlarmRule(alarm::encodeAlarmRule(rule), &restored, &error), qPrintable(error));
        QCOMPARE(alarm::alarmRuleFingerprint(restored), alarm::alarmRuleFingerprint(rule));
    }
}
void AlarmRuleRecordTest::rejectsUnknownMalformedAndAmbiguousFields()
{
    const auto object = QJsonDocument::fromJson(alarm::encodeAlarmRule(record().rule)).object();
    alarm::AlarmRule output;
    for (const auto &entry : {std::pair{"schemaVersion", QJsonValue(2)}, std::pair{"activationDelayMillis", QJsonValue(1.5)},
            std::pair{"recoveryDelayMillis", QJsonValue(86400001)}, std::pair{"booleanValue", QJsonValue("true")},
            std::pair{"doublePointValue", QJsonValue("indeterminate")}, std::pair{"threshold", QJsonValue("12.5")},
            std::pair{"hysteresis", QJsonValue(-1)}, std::pair{"kind", QJsonValue("unknown")},
            std::pair{"projectId", QJsonValue("invalid/id")}}) {
        auto invalid = object; invalid[entry.first] = entry.second;
        QVERIFY(!alarm::decodeAlarmRule(bytes(invalid), &output));
    }
    auto invalid = object; invalid["unexpected"] = true;
    QVERIFY(!alarm::decodeAlarmRule(bytes(invalid), &output));
    invalid = object; invalid.remove("booleanValue");
    QVERIFY(!alarm::decodeAlarmRule(bytes(invalid), &output));
    QVERIFY(!alarm::decodeAlarmRule(QByteArray(alarm::MaximumAlarmRuleBytes + 1, ' '), &output));
    QVERIFY(!alarm::decodeAlarmRule(bytes(object), nullptr));
    auto assigned = record(); assigned.rule.nodeId = "unassigned";
    QVERIFY(!alarm::validateAlarmRuleRecord(assigned)); assigned.enabled = false;
    QVERIFY(alarm::validateAlarmRuleRecord(assigned)); assigned.rowVersion = 0;
    QVERIFY(!alarm::validateAlarmRuleRecord(assigned));
}
void AlarmRuleRecordTest::packageBackupPreservesDefinitionAndCloneRewritesAllReferences()
{
    const auto source = record();
    const auto encoded = project::AlarmRulePackageCodec::encode(source, project::PackageCoverage::FullBackup);
    alarm::AlarmRuleRecord restored;
    QVERIFY(project::AlarmRulePackageCodec::decode(encoded, project::ProjectPackageImportMode::BackupRestore, {}, &restored));
    QCOMPARE(restored.rowVersion, source.rowVersion); QVERIFY(restored.enabled);
    QCOMPARE(alarm::alarmRuleFingerprint(restored.rule), alarm::alarmRuleFingerprint(source.rule));
    project::ReferenceRewriteMap rewrites;
    QVERIFY(!project::AlarmRulePackageCodec::decode(encoded, project::ProjectPackageImportMode::Clone, rewrites, &restored));
    for (const auto &entry : {std::pair{u"project", u"project-1"}, std::pair{u"projectRevision", u"published-1"},
            std::pair{u"logicalPoint", u"point-1"}, std::pair{u"sourceBinding", u"binding-1"},
            std::pair{u"channel", u"channel-1"}, std::pair{u"alarmRule", u"high-1"}})
        QVERIFY(rewrites.add(entry.first, entry.second, QString::fromUtf16(entry.second) + "-copy"));
    QVERIFY(project::AlarmRulePackageCodec::decode(encoded, project::ProjectPackageImportMode::Clone, rewrites, &restored));
    QCOMPARE(restored.rule.projectId, QStringLiteral("project-1-copy")); QCOMPARE(restored.rule.configRevision, QStringLiteral("published-1-copy"));
    QCOMPARE(restored.rule.pointId, QStringLiteral("point-1-copy")); QCOMPARE(restored.rule.bindingId, QStringLiteral("binding-1-copy"));
    QCOMPARE(restored.rule.channelId, QStringLiteral("channel-1-copy")); QCOMPARE(restored.rule.ruleId, QStringLiteral("high-1-copy"));
    QCOMPARE(restored.rule.nodeId, QStringLiteral("unassigned")); QVERIFY(!restored.enabled);
    QCOMPARE(restored.rowVersion, quint64(1)); QCOMPARE(restored.rule.threshold, source.rule.threshold);
    auto bad = QJsonDocument::fromJson(encoded).object(); bad["rowVersion"] = "07";
    QVERIFY(!project::AlarmRulePackageCodec::decode(bytes(bad), project::ProjectPackageImportMode::BackupRestore, {}, &restored));
    bad = QJsonDocument::fromJson(encoded).object(); bad["enabled"] = 1;
    QVERIFY(!project::AlarmRulePackageCodec::decode(bytes(bad), project::ProjectPackageImportMode::BackupRestore, {}, &restored));
}
void AlarmRuleRecordTest::importsRequireEngineeringReassignmentAndTemplatesAreRejected()
{
    const auto source = record(); alarm::AlarmRuleRecord restored;
    const auto full = project::AlarmRulePackageCodec::encode(source);
    QVERIFY(project::AlarmRulePackageCodec::decode(full, project::ProjectPackageImportMode::ProjectImport, {}, &restored));
    QVERIFY(!restored.enabled); QCOMPARE(restored.rule.nodeId, QStringLiteral("unassigned"));
    QCOMPARE(restored.rule.configRevision, source.rule.configRevision); QCOMPARE(restored.rule.bindingId, source.rule.bindingId);
    const auto sanitized = project::AlarmRulePackageCodec::encode(source, project::PackageCoverage::SanitizedTemplate);
    QVERIFY(sanitized.isEmpty());
    QVERIFY(!project::AlarmRulePackageCodec::descriptor().coverage.contains(project::PackageCoverage::SanitizedTemplate));
}
void AlarmRuleRecordTest::participantCoversAllEngineeringPackageModes()
{
    project::PackageParticipantRegistry registry;
    QVERIFY(registry.add(project::ProjectPackageCodec::descriptor()));
    QVERIFY(registry.add(project::ProjectRevisionPackageCodec::descriptor()));
    QVERIFY(registry.add(project::ChannelPackageCodec::descriptor()));
    QVERIFY(registry.add(project::LogicalPointPackageCodec::descriptor()));
    QVERIFY(registry.add(project::AlarmRulePackageCodec::descriptor()));
    for (auto coverage : {project::PackageCoverage::FullProject, project::PackageCoverage::FullBackup}) {
        QVector<project::PackageParticipantDescriptor> ordered;
        QVERIFY(registry.resolveOrder(coverage, &ordered)); QCOMPARE(ordered.last().participantId, QStringLiteral("alarm.rules"));
    }
}
QTEST_GUILESS_MAIN(AlarmRuleRecordTest)
#include "test_alarm_rule_record.moc"
