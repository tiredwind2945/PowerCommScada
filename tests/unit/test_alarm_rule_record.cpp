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
    void compoundVersionAndPackageRoundTrip();
    void heartbeatVersionAndPackageRoundTrip();
    void codecPreservesExactRuleFingerprint();
    void integerVersionAndPackageRoundTrip();
    void presentationVersionAndValidation();
    void rejectsUnknownMalformedAndAmbiguousFields();
    void packageBackupPreservesDefinitionAndCloneRewritesAllReferences();
    void importsRequireEngineeringReassignmentAndTemplatesAreRejected();
    void participantCoversAllEngineeringPackageModes();
};
void AlarmRuleRecordTest::compoundVersionAndPackageRoundTrip()
{
    auto source=record();auto &r=source.rule;r.kind=alarm::AlarmConditionKind::Compound;r.severity="warning";r.threshold=0;r.hysteresis=0;
    r.combination=alarm::AlarmCombination::Any;r.conditions={{alarm::AlarmConditionKind::AnalogLow,10,1},{alarm::AlarmConditionKind::AnalogHigh,30,1}};
    const auto encoded=alarm::encodeAlarmRule(r);alarm::AlarmRule decoded;QVERIFY(alarm::decodeAlarmRule(encoded,&decoded));
    QCOMPARE(QJsonDocument::fromJson(encoded).object()["schemaVersion"].toInt(),5);
    QCOMPARE(alarm::alarmRuleFingerprint(decoded),alarm::alarmRuleFingerprint(r));
    auto changed=r;changed.conditions[0].threshold=9;QVERIFY(alarm::alarmRuleFingerprint(changed)!=alarm::alarmRuleFingerprint(r));
    changed=r;changed.combination=alarm::AlarmCombination::All;QVERIFY(alarm::alarmRuleFingerprint(changed)!=alarm::alarmRuleFingerprint(r));
    auto object=QJsonDocument::fromJson(encoded).object();object["schemaVersion"]=3;QVERIFY(!alarm::decodeAlarmRule(bytes(object),&decoded));
    for(int count:{0,1,9}){changed=r;changed.conditions.resize(count);QVERIFY(!alarm::validateAlarmRule(changed));}
    alarm::AlarmRuleRecord restored;const auto package=project::AlarmRulePackageCodec::encode(source,project::PackageCoverage::FullBackup);
    QVERIFY(project::AlarmRulePackageCodec::decode(package,project::ProjectPackageImportMode::BackupRestore,{},&restored));
    QCOMPARE(alarm::alarmRuleFingerprint(restored.rule),alarm::alarmRuleFingerprint(r));
    project::ReferenceRewriteMap rewrites;
    for(const auto &entry:{std::pair{u"project",u"project-1"},std::pair{u"projectRevision",u"published-1"},std::pair{u"logicalPoint",u"point-1"},std::pair{u"sourceBinding",u"binding-1"},std::pair{u"channel",u"channel-1"},std::pair{u"alarmRule",u"high-1"}})QVERIFY(rewrites.add(entry.first,entry.second,QString::fromUtf16(entry.second)+"-copy"));
    QVERIFY(project::AlarmRulePackageCodec::decode(package,project::ProjectPackageImportMode::Clone,rewrites,&restored));QVERIFY(!restored.enabled);
    QCOMPARE(restored.rule.pointId,QStringLiteral("point-1-copy"));QCOMPARE(restored.rule.conditions.size(),2);
}

void AlarmRuleRecordTest::heartbeatVersionAndPackageRoundTrip()
{
    auto source=record();auto &r=source.rule;r.kind=alarm::AlarmConditionKind::HeartbeatTimeout;
    r.severity="warning";r.threshold=0;r.hysteresis=0;r.activationDelayMillis=1000;r.recoveryDelayMillis=0;
    auto object=QJsonDocument::fromJson(alarm::encodeAlarmRule(r)).object();QCOMPARE(object["schemaVersion"].toInt(),4);
    alarm::AlarmRule decoded;QVERIFY(alarm::decodeAlarmRule(bytes(object),&decoded));
    QCOMPARE(alarm::alarmRuleFingerprint(decoded),alarm::alarmRuleFingerprint(r));
    for(auto version:{1,2,3}){auto wrong=object;wrong["schemaVersion"]=version;QVERIFY(!alarm::decodeAlarmRule(bytes(wrong),&decoded));}
    for(const auto &entry:{std::pair{"activationDelayMillis",QJsonValue(99)},std::pair{"recoveryDelayMillis",QJsonValue(1)},std::pair{"severity",QJsonValue("")}}){auto wrong=object;wrong[entry.first]=entry.second;QVERIFY(!alarm::decodeAlarmRule(bytes(wrong),&decoded));}
    alarm::AlarmRuleRecord restored;
    const auto encoded=project::AlarmRulePackageCodec::encode(source,project::PackageCoverage::FullBackup);
    QVERIFY(project::AlarmRulePackageCodec::decode(encoded,project::ProjectPackageImportMode::BackupRestore,{},&restored));
    QCOMPARE(alarm::alarmRuleFingerprint(restored.rule),alarm::alarmRuleFingerprint(r));
    QVERIFY(project::AlarmRulePackageCodec::decode(encoded,project::ProjectPackageImportMode::ProjectImport,{},&restored));QVERIFY(!restored.enabled);
    project::ReferenceRewriteMap rewrites;
    for(const auto &entry:{std::pair{u"project",u"project-1"},std::pair{u"projectRevision",u"published-1"},std::pair{u"logicalPoint",u"point-1"},std::pair{u"sourceBinding",u"binding-1"},std::pair{u"channel",u"channel-1"},std::pair{u"alarmRule",u"high-1"}})
        QVERIFY(rewrites.add(entry.first,entry.second,QString::fromUtf16(entry.second)+"-copy"));
    QVERIFY(project::AlarmRulePackageCodec::decode(encoded,project::ProjectPackageImportMode::Clone,rewrites,&restored));
    QCOMPARE(restored.rule.pointId,QStringLiteral("point-1-copy"));QCOMPARE(restored.rule.kind,alarm::AlarmConditionKind::HeartbeatTimeout);QVERIFY(!restored.enabled);

}

void AlarmRuleRecordTest::integerVersionAndPackageRoundTrip()
{
    auto source = record(); source.rule.kind = alarm::AlarmConditionKind::IntegerHigh;
    auto object = QJsonDocument::fromJson(alarm::encodeAlarmRule(source.rule)).object();
    QCOMPARE(object["schemaVersion"].toInt(), 2);
    alarm::AlarmRule decoded;
    QVERIFY(alarm::decodeAlarmRule(bytes(object), &decoded));
    QCOMPARE(alarm::alarmRuleFingerprint(decoded), alarm::alarmRuleFingerprint(source.rule));
    QVERIFY(alarm::alarmRuleFingerprint(decoded) != alarm::alarmRuleFingerprint(record().rule));
    object["schemaVersion"] = 1; QVERIFY(!alarm::decodeAlarmRule(bytes(object), &decoded));
    alarm::AlarmRuleRecord restored;
    const auto encoded = project::AlarmRulePackageCodec::encode(source, project::PackageCoverage::FullBackup);
    QVERIFY(project::AlarmRulePackageCodec::decode(encoded, project::ProjectPackageImportMode::BackupRestore, {}, &restored));
    QCOMPARE(alarm::alarmRuleFingerprint(restored.rule), alarm::alarmRuleFingerprint(source.rule));
    QVERIFY(project::AlarmRulePackageCodec::decode(encoded, project::ProjectPackageImportMode::ProjectImport, {}, &restored));
    QVERIFY(!restored.enabled); QCOMPARE(restored.rule.nodeId, QStringLiteral("unassigned"));
    project::ReferenceRewriteMap rewrites;
    for (const auto &entry : {std::pair{u"project", u"project-1"}, std::pair{u"projectRevision", u"published-1"},
            std::pair{u"logicalPoint", u"point-1"}, std::pair{u"sourceBinding", u"binding-1"},
            std::pair{u"channel", u"channel-1"}, std::pair{u"alarmRule", u"high-1"}})
        QVERIFY(rewrites.add(entry.first, entry.second, QString::fromUtf16(entry.second) + "-copy"));
    QVERIFY(project::AlarmRulePackageCodec::decode(encoded, project::ProjectPackageImportMode::Clone, rewrites, &restored));
    QCOMPARE(restored.rule.kind, alarm::AlarmConditionKind::IntegerHigh);
    QCOMPARE(restored.rule.pointId, QStringLiteral("point-1-copy")); QVERIFY(!restored.enabled);

}

void AlarmRuleRecordTest::presentationVersionAndValidation()
{
    const auto legacy = record();
    const auto legacyBytes = alarm::encodeAlarmRule(legacy.rule);
    auto source = legacy;
    source.rule.severity = "critical";
    source.rule.guidance = QStringLiteral("核对现场\n<img src=x>\t联系值班人员");
    auto object = QJsonDocument::fromJson(alarm::encodeAlarmRule(source.rule)).object();
    QCOMPARE(object["schemaVersion"].toInt(), 3);
    alarm::AlarmRule decoded;
    QVERIFY(alarm::decodeAlarmRule(bytes(object), &decoded));
    QCOMPARE(decoded.guidance, source.rule.guidance);
    QCOMPARE(decoded.severity, source.rule.severity);
    QVERIFY(alarm::alarmRuleFingerprint(decoded) != alarm::alarmRuleFingerprint(legacy.rule));
    auto changed = source.rule; changed.guidance += "!";
    QVERIFY(alarm::alarmRuleFingerprint(changed) != alarm::alarmRuleFingerprint(source.rule));
    for (const auto &entry : {std::pair{"severity", QJsonValue("unknown")}, std::pair{"severity", QJsonValue("")},
            std::pair{"guidance", QJsonValue(QString(1025, 'x'))}, std::pair{"guidance", QJsonValue(QString(QChar(1)))},
            std::pair{"schemaVersion", QJsonValue(1)}}) {
        auto invalid = object; invalid[entry.first] = entry.second;
        QVERIFY(!alarm::decodeAlarmRule(bytes(invalid), &decoded));
    }
    auto invalid = object; invalid.remove("guidance");
    QVERIFY(!alarm::decodeAlarmRule(bytes(invalid), &decoded));
    source.rule.kind = alarm::AlarmConditionKind::IntegerHigh;
    QVERIFY(alarm::decodeAlarmRule(alarm::encodeAlarmRule(source.rule), &decoded));
    QCOMPARE(decoded.kind, alarm::AlarmConditionKind::IntegerHigh);
    alarm::AlarmRuleRecord restored;
    QVERIFY(project::AlarmRulePackageCodec::decode(project::AlarmRulePackageCodec::encode(source, project::PackageCoverage::FullBackup),
        project::ProjectPackageImportMode::BackupRestore, {}, &restored));
    QCOMPARE(alarm::alarmRuleFingerprint(restored.rule), alarm::alarmRuleFingerprint(source.rule));
    QVERIFY(alarm::decodeAlarmRule(legacyBytes, &decoded));
    QVERIFY(decoded.severity.isEmpty()); QVERIFY(decoded.guidance.isEmpty());
    QCOMPARE(alarm::encodeAlarmRule(decoded), legacyBytes);
}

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
    auto source = record(); source.rule.severity = "major"; source.rule.guidance = QStringLiteral("核验后处置");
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
    QCOMPARE(restored.rule.severity, source.rule.severity); QCOMPARE(restored.rule.guidance, source.rule.guidance);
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
