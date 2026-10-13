#include "powercommscada/alarm/AlarmRecoveryAnchorRecord.h"
#include "powercommscada/integration/forward/AlarmRecoveryAnchor.h"
#include "powercommscada/project/AlarmRecoveryAnchorPackageCodec.h"
#include "powercommscada/realtime/PointPartitionCheckpointCodec.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QTest>
#include <limits>

using namespace powercommscada;
namespace fw = integration::forward_;
namespace {
QByteArray bytes(const QJsonObject &object)
{ return QJsonDocument(object).toJson(QJsonDocument::Compact); }
fw::AlarmRecoveryAnchor anchor()
{
    fw::AlarmRecoveryAnchor result;
    result.anchorId = "anchor-1";
    result.identity = {"project-1", "node-1", "instance-1", "revision-original", "point-stream-1"};
    result.sessionEpoch = 7; result.snapshotId = "snapshot-1"; result.pointNextSequence = 5;
    result.chunksSha256 = QByteArray(32, 'a'); result.eventStreamId = "event-stream-1";
    result.eventReplayFrom = 2; result.eventNextSequence = 4; result.captureId = "capture-1";
    return result;
}
realtime::PointState point(QString id = "point-1", QString binding = "binding-1")
{
    realtime::PointState result;
    result.pointId = std::move(id); result.bindingId = std::move(binding); result.channelId = "channel-1";
    result.sourceGeneration = 3; result.value = true;
    result.quality = {realtime::Validity::Good, realtime::Freshness::Fresh, false, false,
        realtime::RawQuality{"IEC104", std::numeric_limits<quint64>::max()}};
    result.sourceTime = realtime::SourceInstant{{100, 123000000}, realtime::TimePrecision::Millisecond, false};
    result.receivedTime = {101, 0}; return result;
}
alarm::AlarmRule rule(QString id = "rule-1", QString pointId = "point-1", QString binding = "binding-1")
{
    return {"project-1", "node-1", std::move(id), "v1", "revision-original", std::move(pointId),
        std::move(binding), "channel-1"};
}
alarm::AlarmRecoveryAnchorRecord record()
{
    alarm::AlarmRecoveryAnchorRecord result; result.ordinal = 11; result.anchor = anchor();
    auto &snapshot = result.snapshot;
    snapshot.identity = {"project-1", "node-1", "instance-1", "revision-original", "point-stream-1"};
    snapshot.snapshotId = "snapshot-1"; snapshot.sessionEpoch = 7; snapshot.nextSequence = 5;
    snapshot.availability = realtime::PartitionAvailability::Current;
    for (const auto &p : {point(), point("point-2", "binding-2")}) {
        snapshot.points.insert(p.pointId, p); snapshot.sourceGenerations.insert(p.bindingId, p.sourceGeneration);
    }
    result.rules = {rule(), rule("rule-other", "point-2", "binding-2")}; return result;
}
alarm::AlarmRecoveryAnchorView view()
{
    return {11, anchor(), point(), {rule()}, 4, 2, alarm::AlarmAnchorInputStatus::Covered};
}
} // namespace

class AlarmRecoveryAnchorTest final : public QObject
{
    Q_OBJECT
private slots:
    void archiveAndPackageRoundTripStayStaleAndEngineeringImportsDropThem();
    void rejectsCorruptSnapshotSourceOrOriginalRuleEvidence();
    void scopedViewKeepsOnlyTargetPointAndDistinctDurableProgress();
};

void AlarmRecoveryAnchorTest::archiveAndPackageRoundTripStayStaleAndEngineeringImportsDropThem()
{
    const auto original = record(); QVERIFY(alarm::validateAlarmRecoveryAnchorRecord(original));
    alarm::AlarmRecoveryAnchorRecord restored;
    QVERIFY(alarm::decodeAlarmRecoveryAnchorRecord(alarm::encodeAlarmRecoveryAnchorRecord(original), &restored));
    QCOMPARE(restored.ordinal, original.ordinal); QCOMPARE(restored.snapshot.availability, realtime::PartitionAvailability::Stale);
    QCOMPARE(restored.snapshot.points.size(), 2); QCOMPARE(restored.rules.size(), 2);
    QCOMPARE(std::get<bool>(restored.snapshot.points.value("point-1").value), true);
    const auto &p = restored.snapshot.points.value("point-1"); QVERIFY(p.sourceTime);
    QVERIFY(!p.sourceTime->trusted); QCOMPARE(p.sourceTime->instant.nanos, quint32(123000000));
    QCOMPARE(p.receivedTime.seconds, qint64(101)); QCOMPARE(p.quality.raw->bits, std::numeric_limits<quint64>::max());
    QCOMPARE(alarm::alarmRuleFingerprint(restored.rules.first()), alarm::alarmRuleFingerprint(original.rules.first()));
    // Even a checkpoint encoded from a Current value cannot restore availability.
    QByteArray current; QVERIFY(realtime::PointPartitionCheckpointCodec::encode(original.snapshot, &current));
    auto archive = QJsonDocument::fromJson(alarm::encodeAlarmRecoveryAnchorRecord(original)).object();
    archive["snapshot"] = QString::fromLatin1(current.toBase64());
    QVERIFY(alarm::decodeAlarmRecoveryAnchorRecord(bytes(archive), &restored));
    QCOMPARE(restored.snapshot.availability, realtime::PartitionAvailability::Stale);
    const auto packaged = project::AlarmRecoveryAnchorPackageCodec::encode(original);
    std::optional<alarm::AlarmRecoveryAnchorRecord> result;
    QVERIFY(project::AlarmRecoveryAnchorPackageCodec::decode(packaged, project::ProjectPackageImportMode::BackupRestore, &result));
    QVERIFY(result); QCOMPARE(result->snapshot.availability, realtime::PartitionAvailability::Stale);
    for (auto mode : {project::ProjectPackageImportMode::ProjectImport, project::ProjectPackageImportMode::Clone}) {
        result = original; QVERIFY(project::AlarmRecoveryAnchorPackageCodec::decode(packaged, mode, &result)); QVERIFY(!result);
    }
    const auto descriptor = project::AlarmRecoveryAnchorPackageCodec::descriptor();
    QCOMPARE(descriptor.participantId, QStringLiteral("alarm.recoveryAnchors"));
    QCOMPARE(descriptor.coverage.size(), qsizetype(1)); QVERIFY(descriptor.coverage.contains(project::PackageCoverage::FullBackup));
    QVERIFY(descriptor.dependencies.contains("alarm.rules")); QVERIFY(descriptor.dependencies.contains("project.logicalPoints"));
    auto unsaved = original; unsaved.ordinal = 0; QVERIFY(project::AlarmRecoveryAnchorPackageCodec::encode(unsaved).isEmpty());
}

void AlarmRecoveryAnchorTest::rejectsCorruptSnapshotSourceOrOriginalRuleEvidence()
{
    const auto original = record(); alarm::AlarmRecoveryAnchorRecord output;
    auto bad = original; bad.snapshot.sourceGenerations["binding-1"] = 0;
    QVERIFY(!alarm::validateAlarmRecoveryAnchorRecord(bad));
    bad = original; bad.snapshot.points["point-1"].sourceGeneration = 4;
    QVERIFY(!alarm::validateAlarmRecoveryAnchorRecord(bad));
    bad = original; bad.rules.first().bindingId = "binding-other";
    QVERIFY(!alarm::validateAlarmRecoveryAnchorRecord(bad));
    bad = original; bad.rules.first().nodeId = "node-other";
    QVERIFY(!alarm::validateAlarmRecoveryAnchorRecord(bad));
    bad = original; bad.rules.append(bad.rules.first()); QVERIFY(!alarm::validateAlarmRecoveryAnchorRecord(bad));
    auto object = QJsonDocument::fromJson(alarm::encodeAlarmRecoveryAnchorRecord(original)).object();
    object["snapshot"] = QStringLiteral("%%%bad"); QVERIFY(!alarm::decodeAlarmRecoveryAnchorRecord(bytes(object), &output));
    object = QJsonDocument::fromJson(alarm::encodeAlarmRecoveryAnchorRecord(original)).object();
    auto checkpoint = QByteArray::fromBase64(object.value("snapshot").toString().toLatin1());
    checkpoint[checkpoint.size() - 1] = char(checkpoint.at(checkpoint.size() - 1) ^ 1);
    object["snapshot"] = QString::fromLatin1(checkpoint.toBase64());
    QVERIFY(!alarm::decodeAlarmRecoveryAnchorRecord(bytes(object), &output));
    auto packaged = QJsonDocument::fromJson(project::AlarmRecoveryAnchorPackageCodec::encode(original)).object();
    packaged["schemaVersion"] = 2; std::optional<alarm::AlarmRecoveryAnchorRecord> restored;
    QVERIFY(!project::AlarmRecoveryAnchorPackageCodec::decode(bytes(packaged), project::ProjectPackageImportMode::ProjectImport, &restored));
    packaged = QJsonDocument::fromJson(project::AlarmRecoveryAnchorPackageCodec::encode(original)).object();
    auto inner = packaged.value("record").toObject(); inner["snapshot"] = "broken"; packaged["record"] = inner;
    QVERIFY(!project::AlarmRecoveryAnchorPackageCodec::decode(bytes(packaged), project::ProjectPackageImportMode::Clone, &restored));
}

void AlarmRecoveryAnchorTest::scopedViewKeepsOnlyTargetPointAndDistinctDurableProgress()
{
    auto input = view(); QVERIFY(alarm::validateAlarmRecoveryAnchorView(input));
    const auto object = alarm::encodeAlarmRecoveryAnchorViewJson(input); QCOMPARE(object.size(), 7);
    QCOMPARE(object.value("inputStatus").toString(), QStringLiteral("covered"));
    QCOMPARE(object.value("receivedNextSequence").toString(), QStringLiteral("4"));
    QCOMPARE(object.value("consumerNextSequence").toString(), QStringLiteral("2"));
    QCOMPARE(object.value("point").toObject().value("pointId").toString(), QStringLiteral("point-1"));
    QCOMPARE(object.value("ruleFingerprints").toArray().size(), 1);
    QVERIFY(!bytes(object).contains("point-2")); QVERIFY(!bytes(object).contains("rule-other"));
    QVERIFY(!object.contains("points")); QVERIFY(!object.contains("pointCount")); QVERIFY(!object.contains("complete"));
    input.receivedNextSequence = 3; input.inputStatus = alarm::AlarmAnchorInputStatus::Pending;
    QVERIFY(alarm::validateAlarmRecoveryAnchorView(input));
    input.receivedNextSequence = 1; input.consumerNextSequence = 1; input.inputStatus = alarm::AlarmAnchorInputStatus::Gap;
    QVERIFY(alarm::validateAlarmRecoveryAnchorView(input));
    input.consumerNextSequence = 2; QVERIFY(!alarm::validateAlarmRecoveryAnchorView(input));
    input = view(); input.inputStatus = alarm::AlarmAnchorInputStatus::Pending; QVERIFY(!alarm::validateAlarmRecoveryAnchorView(input));
    input = view(); input.pointRules.append(rule("rule-other", "point-2", "binding-2"));
    QVERIFY(!alarm::validateAlarmRecoveryAnchorView(input)); QVERIFY(alarm::encodeAlarmRecoveryAnchorViewJson(input).isEmpty());
}

QTEST_GUILESS_MAIN(AlarmRecoveryAnchorTest)
#include "test_alarm_recovery_anchor.moc"
