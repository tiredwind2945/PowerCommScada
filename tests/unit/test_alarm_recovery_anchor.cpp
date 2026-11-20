#include "powercommscada/alarm/AlarmRecoveryAnchorRecord.h"
#include "powercommscada/integration/forward/AlarmRecoveryAnchor.h"
#include "powercommscada/integration/forward/ForwardSessionGuard.h"
#include "powercommscada/integration/forward/PointSnapshotTransfer.h"
#include "powercommscada/project/AlarmRecoveryAnchorPackageCodec.h"
#include "powercommscada/realtime/PointPartitionCheckpointCodec.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QTest>
#include <QtEndian>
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
    void coverageArchiveRequiresItsOwnVersionAndRetainsMissingCatalog() {
        auto original=record();
        QVector<PowerComm::ForwardWire::PointCoverageBinding> bindings;
        for(const auto &p:original.snapshot.points)bindings.append({p.pointId,p.bindingId,p.channelId,"iec104","singlePoint",1});
        original.snapshot.coverage=realtime::PointCoverageSnapshot{};
        auto &coverage=*original.snapshot.coverage;
        coverage.catalogDigest=PowerComm::ForwardWire::pointCoverageCatalogDigest(u"project-1",u"revision-original",u"node-1",bindings);
        for(const auto &b:bindings)coverage.entries.insert(b.pointId,{b,b.pointId==u"point-1"?realtime::PointAvailability::Current:realtime::PointAvailability::MissingFirstValue,0});
        original.snapshot.points.remove("point-2");original.snapshot.sourceGenerations.remove("binding-2");
        original.anchor.catalogDigest=coverage.catalogDigest;
        const auto wire=fw::AlarmRecoveryAnchorCodec::json(original.anchor);QCOMPARE(wire["schemaVersion"],QJsonValue(3));
        fw::AlarmRecoveryAnchor decoded;QVERIFY(fw::AlarmRecoveryAnchorCodec::decode(bytes(wire),&decoded));QCOMPARE(decoded.catalogDigest,coverage.catalogDigest);
        QVERIFY(fw::AlarmRecoveryAnchorCodec::matchesSnapshot(decoded,original.snapshot,original.anchor.chunksSha256));
        auto wrong=original.anchor;wrong.catalogDigest.clear();QVERIFY(!fw::AlarmRecoveryAnchorCodec::matchesSnapshot(wrong,original.snapshot,wrong.chunksSha256));
        const auto encoded=alarm::encodeAlarmRecoveryAnchorRecord(original);QVERIFY(!encoded.isEmpty());
        auto object=QJsonDocument::fromJson(encoded).object();QCOMPARE(object["schemaVersion"],QJsonValue(3));
        alarm::AlarmRecoveryAnchorRecord restored;QVERIFY(alarm::decodeAlarmRecoveryAnchorRecord(encoded,&restored));
        QVERIFY(restored.snapshot.coverage);QCOMPARE(restored.snapshot.coverage->entries.size(),2);QCOMPARE(restored.snapshot.points.size(),1);
        QVERIFY(!restored.snapshot.points.contains("point-2"));QVERIFY(!restored.snapshot.sourceGenerations.contains("binding-2"));
        QCOMPARE(restored.snapshot.availability,realtime::PartitionAvailability::Stale);QCOMPARE(restored.rules.size(),2);
        QCOMPARE(alarm::encodeAlarmRecoveryAnchorRecord(restored),encoded);
        object["schemaVersion"]=1;QVERIFY(!alarm::decodeAlarmRecoveryAnchorRecord(bytes(object),&restored));
        object=QJsonDocument::fromJson(encoded).object();auto header=object["anchor"].toObject();header["catalogSha256"]=QString(64,'f');object["anchor"]=header;
        QVERIFY(!alarm::decodeAlarmRecoveryAnchorRecord(bytes(object),&restored));
        original.rules[1].bindingId="forged";QVERIFY(!alarm::validateAlarmRecoveryAnchorRecord(original));original.rules[1].bindingId="binding-2";
        std::optional<alarm::AlarmRecoveryAnchorRecord> packaged;
        QVERIFY(project::AlarmRecoveryAnchorPackageCodec::decode(project::AlarmRecoveryAnchorPackageCodec::encode(original),project::ProjectPackageImportMode::BackupRestore,&packaged));
        QVERIFY(packaged&&packaged->snapshot.coverage);QCOMPARE(packaged->snapshot.availability,realtime::PartitionAvailability::Stale);
        QByteArray pointBytes=alarm::encodeAlarmAnchorPoint(original.anchor,original.snapshot.points["point-1"]);realtime::PointState recoveredPoint;
        QVERIFY(alarm::decodeAlarmAnchorPoint(original.anchor,pointBytes,&recoveredPoint));QCOMPARE(recoveredPoint.pointId,QString("point-1"));
    }
    void capacityRoundTrip() {
        auto value=record();value.rules.clear();
        for(int i=0;i<alarm::MaximumConfiguredAlarmRules;++i)value.rules.append(rule(QStringLiteral("rule-%1").arg(i)));
        const auto bytes=alarm::encodeAlarmRecoveryAnchorRecord(value);QVERIFY(!bytes.isEmpty());
        alarm::AlarmRecoveryAnchorRecord restored;QVERIFY(alarm::decodeAlarmRecoveryAnchorRecord(bytes,&restored));
        QCOMPARE(restored.rules.size(),alarm::MaximumConfiguredAlarmRules);
        value.rules.append(rule("overflow"));QVERIFY(alarm::encodeAlarmRecoveryAnchorRecord(value).isEmpty());
    }
    void wireRoundTripPreservesSeparateSnapshotAndEventCursors();
    void wireRejectsAmbiguousVersionsIdsDigestsAndUnboundedRanges();
    void matchesOnlyTheCurrentUnadvancedVerifiedSnapshot();
    void verifiedSnapshotWireDigestMatchesTheAnchorDigestBytes();
    void acknowledgementHasOnlyThePersistedBoundaryIdentity();
    void capabilityRequiresBothTheExtensionAndNegotiation();
    void archiveAndPackageRoundTripStayStaleAndEngineeringImportsDropThem();
    void rejectsCorruptSnapshotSourceOrOriginalRuleEvidence();
    void scopedViewKeepsOnlyTargetPointAndDistinctDurableProgress();
    void largeSnapshotsUseBoundedLosslessArchiveAndStayStale();
};

void AlarmRecoveryAnchorTest::largeSnapshotsUseBoundedLosslessArchiveAndStayStale()
{
    auto original=record();original.snapshot.points.clear();original.snapshot.sourceGenerations.clear();original.rules.clear();
    for(int i=0;i<20000;++i){
        auto p=point(QString("point-%1").arg(i,58,10,QChar('0')),QString("binding-%1").arg(i,56,10,QChar('0')));
        p.channelId=QString(64,'c');original.snapshot.points.insert(p.pointId,p);original.snapshot.sourceGenerations.insert(p.bindingId,p.sourceGeneration);
    }
    QByteArray raw;QVERIFY(realtime::PointPartitionCheckpointCodec::encode(original.snapshot,&raw));
    QVERIFY(raw.size()>alarm::MaximumAlarmAnchorSnapshotBytes);
    const auto encoded=alarm::encodeAlarmRecoveryAnchorRecord(original);QVERIFY(!encoded.isEmpty());
    const auto object=QJsonDocument::fromJson(encoded).object();QCOMPARE(object["schemaVersion"],QJsonValue(2));
    const auto compressed=QByteArray::fromBase64(object["snapshot"].toString().toLatin1());
    QVERIFY(compressed.size()<alarm::MaximumAlarmAnchorSnapshotBytes);
    alarm::AlarmRecoveryAnchorRecord restored;QVERIFY(alarm::decodeAlarmRecoveryAnchorRecord(encoded,&restored));
    QCOMPARE(restored.snapshot.points.size(),20000);QCOMPARE(restored.snapshot.availability,realtime::PartitionAvailability::Stale);
    auto archival=original.snapshot;archival.availability=realtime::PartitionAvailability::Stale;
    QByteArray expected,actual;QVERIFY(realtime::PointPartitionCheckpointCodec::encode(archival,&expected));
    QVERIFY(realtime::PointPartitionCheckpointCodec::encode(restored.snapshot,&actual));QCOMPARE(actual,expected);
    const auto packaged=project::AlarmRecoveryAnchorPackageCodec::encode(original);std::optional<alarm::AlarmRecoveryAnchorRecord> imported;
    QVERIFY(project::AlarmRecoveryAnchorPackageCodec::decode(packaged,project::ProjectPackageImportMode::BackupRestore,&imported));
    QVERIFY(imported);QCOMPARE(imported->snapshot.availability,realtime::PartitionAvailability::Stale);
    QVERIFY(project::AlarmRecoveryAnchorPackageCodec::decode(packaged,project::ProjectPackageImportMode::ProjectImport,&imported));QVERIFY(!imported);
    const auto rejected=[&](QByteArray candidate){auto bad=object;bad["snapshot"]=QString::fromLatin1(candidate.toBase64());return !alarm::decodeAlarmRecoveryAnchorRecord(bytes(bad),&restored);};
    auto bad=compressed;qToBigEndian<quint32>(quint32(alarm::MaximumAlarmAnchorDecodedSnapshotBytes+1),bad.data());QVERIFY(rejected(bad));
    bad=compressed;qToBigEndian<quint32>(1,bad.data());QVERIFY(rejected(bad));
    bad=compressed;qToBigEndian<quint32>(quint32(expected.size()+1),bad.data());QVERIFY(rejected(bad));
    bad=compressed;bad.chop(1);QVERIFY(rejected(bad));
    bad=compressed;bad.append('x');QVERIFY(rejected(bad));
    bad=expected;bad[bad.size()-1]^=1;QVERIFY(rejected(qCompress(bad,3)));
    auto unknown=object;unknown["schemaVersion"]=3;QVERIFY(!alarm::decodeAlarmRecoveryAnchorRecord(bytes(unknown),&restored));
    auto small=QJsonDocument::fromJson(alarm::encodeAlarmRecoveryAnchorRecord(record())).object();QCOMPARE(small["schemaVersion"],QJsonValue(1));
}

void AlarmRecoveryAnchorTest::wireRoundTripPreservesSeparateSnapshotAndEventCursors()
{
    const auto input = anchor(); const auto object = fw::AlarmRecoveryAnchorCodec::json(input);
    QCOMPARE(object.size(), 18); QCOMPARE(object.value("coverage").toString(), QStringLiteral("soeOnly"));
    fw::AlarmRecoveryAnchor restored; QString error;
    QVERIFY2(fw::AlarmRecoveryAnchorCodec::decode(bytes(object), &restored, &error), qPrintable(error));
    QCOMPARE(fw::AlarmRecoveryAnchorCodec::json(restored), object);
    QCOMPARE(restored.pointNextSequence, quint64(5)); QCOMPARE(restored.eventReplayFrom, quint64(2));
    QCOMPARE(restored.eventNextSequence, quint64(4)); QCOMPARE(restored.chunksSha256, input.chunksSha256);
    auto empty = input; empty.eventReplayFrom = empty.eventNextSequence = 9;
    QVERIFY(fw::AlarmRecoveryAnchorCodec::validate(empty));
    auto bounded = input; bounded.eventReplayFrom = 1; bounded.eventNextSequence = 10001;
    QVERIFY(fw::AlarmRecoveryAnchorCodec::validate(bounded));
    bounded.eventNextSequence = 10002; QVERIFY(!fw::AlarmRecoveryAnchorCodec::validate(bounded));
}

void AlarmRecoveryAnchorTest::wireRejectsAmbiguousVersionsIdsDigestsAndUnboundedRanges()
{
    const auto original = fw::AlarmRecoveryAnchorCodec::json(anchor()); fw::AlarmRecoveryAnchor output;
    const QVector<QPair<QString, QJsonValue>> changes{
        {"schemaVersion", 2}, {"protocolVersion", "2"}, {"messageType", "PointResume"},
        {"coverage", "all"}, {"anchorId", "bad/id"}, {"sessionEpoch", "0"},
        {"pointNextSequence", "05"}, {"eventReplayFrom", 2}, {"eventNextSequence", "1"},
        {"eventNextSequence", "18446744073709551615"}, {"eventReplayFrom", "18446744073709551616"},
        {"snapshotChunksSha256", QString(64, 'A')}, {"snapshotChunksSha256", QString(62, 'a')},
        {"snapshotChunksSha256", QString(64, 'z')}, {"installed", true}};
    for (const auto &change : changes) {
        auto invalid = original; invalid.insert(change.first, change.second);
        QVERIFY2(!fw::AlarmRecoveryAnchorCodec::decode(bytes(invalid), &output), qPrintable(change.first));
    }
    auto missing = original; missing.remove("captureId");
    QVERIFY(!fw::AlarmRecoveryAnchorCodec::decode(bytes(missing), &output));
    QVERIFY(!fw::AlarmRecoveryAnchorCodec::decode(bytes(original), nullptr));
    QVERIFY(!fw::AlarmRecoveryAnchorCodec::decode(QByteArray(fw::AlarmRecoveryAnchorCodec::MaximumPayloadBytes + 1, ' '), &output));
    auto bad = anchor(); bad.chunksSha256.resize(31); QVERIFY(!fw::AlarmRecoveryAnchorCodec::validate(bad));
}

void AlarmRecoveryAnchorTest::matchesOnlyTheCurrentUnadvancedVerifiedSnapshot()
{
    const auto input = record();
    QVERIFY(fw::AlarmRecoveryAnchorCodec::matchesSnapshot(input.anchor, input.snapshot, input.anchor.chunksSha256));
    QVector<realtime::PointPartitionSnapshot> mismatches;
    auto snapshot = input.snapshot; snapshot.sessionEpoch++; mismatches.append(snapshot);
    snapshot = input.snapshot; snapshot.identity.configRevision = "other-revision"; mismatches.append(snapshot);
    snapshot = input.snapshot; snapshot.identity.streamId = "other-stream"; mismatches.append(snapshot);
    snapshot = input.snapshot; snapshot.identity.instanceId = "other-instance"; mismatches.append(snapshot);
    snapshot = input.snapshot; snapshot.snapshotId = "other-snapshot"; mismatches.append(snapshot);
    snapshot = input.snapshot; snapshot.nextSequence++; mismatches.append(snapshot);
    snapshot = input.snapshot; snapshot.sequenceExhausted = true; mismatches.append(snapshot);
    snapshot = input.snapshot; snapshot.availability = realtime::PartitionAvailability::Stale; mismatches.append(snapshot);
    for (const auto &invalid : mismatches)
        QVERIFY(!fw::AlarmRecoveryAnchorCodec::matchesSnapshot(input.anchor, invalid, input.anchor.chunksSha256));
    QVERIFY(!fw::AlarmRecoveryAnchorCodec::matchesSnapshot(input.anchor, input.snapshot, QByteArray(32, 'b')));
}

void AlarmRecoveryAnchorTest::verifiedSnapshotWireDigestMatchesTheAnchorDigestBytes()
{
    const auto a = anchor();
    const auto image = record().snapshot;
    const QJsonObject end{{"protocolVersion","1"},{"schemaVersion",1},{"messageType","EndPointSnapshot"},
        {"projectId",a.identity.projectId},{"nodeId",a.identity.nodeId},{"instanceId",a.identity.instanceId},
        {"configRevision",a.identity.configRevision},{"streamId",a.identity.streamId},{"snapshotId",a.snapshotId},
        {"pointCount",image.points.size()},{"chunkCount",1},{"nextSequence",QString::number(a.pointNextSequence)},
        {"chunksSha256",QString::fromLatin1(a.chunksSha256.toHex())}};
    integration::forward_::PointSnapshotEnd decoded;
    QVERIFY(integration::forward_::PointSnapshotTransferCodec::decodeEnd(QJsonDocument(end).toJson(),&decoded));
    QCOMPARE(decoded.chunksSha256,a.chunksSha256.toHex());
    QVERIFY(integration::forward_::AlarmRecoveryAnchorCodec::matchesSnapshot(a,image,QByteArray::fromHex(decoded.chunksSha256)));
}

void AlarmRecoveryAnchorTest::acknowledgementHasOnlyThePersistedBoundaryIdentity()
{
    const auto input = anchor(); const auto object = QJsonDocument::fromJson(fw::AlarmRecoveryAnchorCodec::acknowledgement(input)).object();
    const QSet<QString> expected{"protocolVersion", "schemaVersion", "messageType", "anchorId", "projectId",
        "nodeId", "instanceId", "configRevision", "sessionEpoch", "status"};
    QCOMPARE(object.size(), expected.size()); for (const auto &key : object.keys()) QVERIFY(expected.contains(key));
    QCOMPARE(object.value("status").toString(), QStringLiteral("locallyPersisted"));
    QCOMPARE(object.value("messageType").toString(), QStringLiteral("AlarmRecoveryAnchorAck"));
    QCOMPARE(object.value("anchorId").toString(), input.anchorId);
    QCOMPARE(object.value("sessionEpoch").toString(), QStringLiteral("7"));
    QVERIFY(!object.contains("targetCommitted")); QVERIFY(!object.contains("complete"));
    auto invalid = input; invalid.sessionEpoch = 0; QVERIFY(fw::AlarmRecoveryAnchorCodec::acknowledgement(invalid).isEmpty());
}

void AlarmRecoveryAnchorTest::capabilityRequiresBothTheExtensionAndNegotiation()
{
    fw::ForwardHello declaration;
    declaration.nodeId = "node-1"; declaration.instanceId = "instance-1"; declaration.machineIdentityId = "machine-1";
    declaration.mode = fw::ForwardMode::Managed; declaration.appliedConfigRevision = "revision-original";
    declaration.capabilities = {"pointUpdateBatch", "pointSnapshotCursor", "eventBatch"}; declaration.maxBatchBytes = 4096;
    declaration.supportedValueKinds = {"singlePoint"}; declaration.sourceProtocols = {"modbusTcp"};
    const fw::RegisteredForwardNode registered{"node-1", "machine-1", true, true, {"project-1"}};
    fw::ForwardSessionGuard guard;
    const auto open = [&] { return guard.open(declaration, u"machine-1", registered, {"pointUpdateBatch"},
        {"singlePoint"}, {"modbusTcp"}, {{"project-1", "revision-original"}}, 7,
        {"alarmRecoveryAnchorV1"}); };
    QVERIFY(open()); QVERIFY(!guard.welcome()->negotiatedCapabilities.contains("alarmRecoveryAnchorV1"));
    declaration.capabilities.insert("alarmRecoveryAnchorV1");
    QVERIFY(open()); QVERIFY(!guard.welcome()->negotiatedCapabilities.contains("alarmRecoveryAnchorV1"));
    declaration.capabilities.remove("alarmRecoveryAnchorV1"); declaration.capabilities.insert("capabilityNegotiationV1");
    QVERIFY(open()); QVERIFY(!guard.welcome()->negotiatedCapabilities.contains("alarmRecoveryAnchorV1"));
    declaration.capabilities.insert("alarmRecoveryAnchorV1");
    QVERIFY(open()); QVERIFY(guard.welcome()->negotiatedCapabilities.contains("alarmRecoveryAnchorV1"));
    QVERIFY(guard.welcome()->negotiatedCapabilities.contains("capabilityNegotiationV1"));
    guard.clear(); QVERIFY(!guard.welcome());
}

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
